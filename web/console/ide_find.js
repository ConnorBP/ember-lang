/* EP.Find: the find / replace engine (F7), our own so it can work on ext.version-keyed results and make one edit
 * for replace-all (spec 2.13.2, 4.E.9). The engine is pure (regex jobs may run in a Blob Web Worker, see jobAuto). A user regex is only ever built with new RegExp, per line. */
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

  // nestedRepeatBase(q): true when a group with an unbounded quantifier (*, +, {n,}) after it contains an unbounded
  // quantifier itself, e.g. (a+)+$  (\w+\s?)+$  (.*)*x  ((a+)b)*. Those backtrack exponentially: measured through
  // EP.Find.job on one line, (a+)+$ over 26 a's 1.0 s, 28 -> 3.7 s, 32 -> more than 30 s; (\w+\s?)+$ took 8.1 s on line 1
  // of last_ember.ember. Also refused: a group with an unbounded quantifier whose branches can start with the same character
  // ((.|\s)*x 8 s+ on last_ember line 337, doubling per space; (\d|\w)+x; (a|a)+$) and three or more unbounded quantifiers on
  // overlapping atoms with no required literal between them (.*.*.*x: 1.6 s on one 324-char HOMEFIRE line). (foo|bar)+ is allowed.
  // The page refuses them with 'pattern too slow (nested repeats)'. nestedRepeat(q) = nestedRepeatBase(q) || groupRepeat(q) is the
  // widened guard used only on the no-Worker fallback (below).
  // atomRe(q, j): { re, end } for the single-character atom at q[j] (".", an escape class, a [...] class, a literal), or null
  var SAMPLE = []; (function () { for (var c = 0; c < 256; c++) SAMPLE.push(String.fromCharCode(c)); })();
  function atomRe(q, j) {
    var c = q.charAt(j), src, end;
    if (c === '\\') { if (j + 1 >= q.length || /[xucbBkpP0-9]/.test(q.charAt(j + 1))) return null; src = q.slice(j, j + 2); end = j + 2; }
    else if (c === '[') {
      end = j + 1; if (q.charAt(end) === '^') end++; if (q.charAt(end) === ']') end++;
      while (end < q.length && q.charAt(end) !== ']') { if (q.charAt(end) === '\\') end++; end++; }
      if (end >= q.length) return null;
      end++; src = q.slice(j, end);
    }
    else if (c === '.') { src = '.'; end = j + 1; }
    else if ('^$()|*+?{}'.indexOf(c) >= 0 || !c) return null;
    else { src = c.replace(/[\\\/\-\]]/g, '\\$&'); end = j + 1; }
    try { return { re: new RegExp('^(?:' + src + ')$', 'i'), end: end, broad: c === '.' || c === '[' || (c === '\\' && /[sSwWdD]/.test(q.charAt(j + 1))) }; } catch (e) { return null; }
  }
  function overlap(a, b) {
    for (var i = 0; i < 256; i++) if (a.re.test(SAMPLE[i]) && b.re.test(SAMPLE[i])) return true;
    return false;
  }
  // altAmbiguous(body): true when two top-level branches of a group body can start with the same character,
  // e.g. (.|\s) (\d|\w) (a|ab) (.|.). (foo|bar) is fine. Branches that start with a group or an unknown escape are skipped.
  function altAmbiguous(body) {
    var parts = [], depth = 0, inCls = false, st = 0, i, c;
    if (body.indexOf('?:') === 0) body = body.slice(2);
    for (i = 0; i < body.length; i++) {
      c = body.charAt(i);
      if (c === '\\') { i++; continue; }
      if (inCls) { if (c === ']') inCls = false; continue; }
      if (c === '[') inCls = true;
      else if (c === '(') depth++;
      else if (c === ')') depth--;
      else if (c === '|' && depth === 0) { parts.push(body.slice(st, i)); st = i + 1; }
    }
    if (!parts.length) return false;
    parts.push(body.slice(st));
    var toks = [];
    for (i = 0; i < parts.length; i++) { var a = parts[i] ? atomRe(parts[i], 0) : null; if (a) toks.push(a); }
    for (i = 0; i < toks.length; i++) for (var k = i + 1; k < toks.length; k++) if (overlap(toks[i], toks[k])) return true;
    return false;
  }
  // broadRun(q): true when three or more unbounded quantifiers on overlapping atoms (.*.*.*x, \s*.*\w*) have no required
  // literal between them; that is polynomial (n^3) and takes seconds on a long line.
  function broadRun(q) {
    var run = [], j = 0, c;
    while (j < q.length) {
      c = q.charAt(j);
      if (c === '|') { run = []; j++; continue; }
      if (c === '(' || c === ')' || c === '^' || c === '$') { j++; continue; }
      var a = atomRe(q, j);
      if (!a) { j++; continue; }
      var e = a.end, qc = q.charAt(e), unb = qc === '*' || qc === '+' || (qc === '{' && /^\{\d+,\}/.test(q.slice(e)));
      if (unb) {
        if (run.length && !overlap(run[run.length - 1], a)) run = [];
        run.push(a);
        if (run.length >= 3) return true;
      } else if (qc !== '?' && qc !== '{') run = [];
      else if (qc === '{') run = [];
      j = e;
    }
    return false;
  }
  function nestedRepeatBase(q) {
    if (broadRun(q)) return true;
    var stack = [], starts = [], inCls = false, i, c;
    function unb(j) {                              // an unbounded quantifier starts at q[j]
      c = q.charAt(j);
      if (c === '*' || c === '+') return true;
      if (c === '{') { var mm = /^\{\d+,\}/.exec(q.slice(j)); return !!mm; }
      return false;
    }
    for (i = 0; i < q.length; i++) {
      c = q.charAt(i);
      if (c === '\\') { i++; continue; }
      if (inCls) { if (c === ']') inCls = false; continue; }
      if (c === '[') { inCls = true; continue; }
      if (c === '(') { stack.push(false); starts.push(i); continue; }
      if (c === ')') {
        var inner = stack.length ? stack.pop() : false, st0 = starts.pop();
        if (inner && unb(i + 1)) return true;
        if (st0 !== undefined && unb(i + 1) && altAmbiguous(q.slice(st0 + 1, i))) return true;
        if (stack.length && (inner || unb(i + 1))) stack[stack.length - 1] = true;
        continue;
      }
      if (unb(i) && stack.length) stack[stack.length - 1] = true;
    }
    return false;
  }

  // quantMax(q, j): the largest repeat count of the quantifier at q[j] (Infinity for * + {n,}; 1 for ? or none)
  function quantMax(q, j) {
    var c = q.charAt(j);
    if (c === '*' || c === '+') return Infinity;
    if (c === '{') {
      var mm = /^\{(\d+)(,(\d*))?\}/.exec(q.slice(j, j + 24));
      if (mm) return mm[2] === undefined ? +mm[1] : mm[3] === '' ? Infinity : +mm[3];
    }
    return 1;
  }
  // WIDENED guard (spec R3), the only protection when no Web Worker exists (the regex then runs on the page thread):
  // everything nestedRepeatBase refuses, plus a group that holds a big run (max >= 100, bounded or not) and is itself repeated
  // more than once ((.*?,){5}P (.+){2,4}zq (\w+\s?){2,20}$ (.*0){12}zq (?:.{0,999},){4}), plus a COST bound: every repeated
  // atom or group (max >= 2) that can match what follows it contributes (min(max, 500) + 1) to a product, and a product over
  // 1e7 is refused ([^;]*,[^;]*,[^;]*zq .{0,99},.{0,99},.{0,99},.{0,99}zq; two unbounded runs are 251k and pass). An atom the
  // guard cannot read (\x2c, \b, a quantifier after a group) is treated as overlapping, so a spelling cannot slip through.
  var BIG = 100, CAP = 500, COST_MAX = 1e7;
  // nextAtom(q, j): the first consuming atom at or after q[j], looking through zero-width and group syntax;
  // null = nothing can follow here (end, '|'), 0 = something follows that cannot be read
  function nextAtom(q, j) {
    for (var n = 0; n < 64 && j < q.length; n++) {
      var c = q.charAt(j);
      if (c === '|') return null;
      if (c === '^' || c === '$' || c === ')') { j++; continue; }
      if (c === '(') { var m = /^\(\?(?::|=|!|<=|<!)?/.exec(q.slice(j, j + 4)); j += m ? m[0].length : 1; continue; }
      if (c === '\\' && /[bB]/.test(q.charAt(j + 1))) { j += 2; continue; }
      return atomRe(q, j) || 0;
    }
    return j >= q.length ? null : 0;
  }
  function groupRepeat(q) {
    var stack = [], inCls = false, i, c, atom = -1, prev, clsAt = -1, cost = 1;
    function count(pa, qe, mx) {                  // a repeated atom (pa = its atomRe or null) whose quantifier ends at qe
      if (mx < 2) return false;
      while (q.charAt(qe) === '?' || q.charAt(qe) === '+') qe++;
      var na = nextAtom(q, qe);
      if (na === null) return false;
      if (!pa || na === 0 || /[*+?{]/.test(q.charAt(qe)) || overlap(pa, na)) cost *= Math.min(mx, CAP) + 1;
      return cost > COST_MAX;
    }
    for (i = 0; i < q.length; i++) {
      c = q.charAt(i); prev = atom; atom = -1;
      if (c === '\\') { atom = i; i++; continue; }
      if (inCls) { if (c === ']') { inCls = false; atom = clsAt; } continue; }
      if (c === '[') { inCls = true; clsAt = i; continue; }
      if (c === '.') { atom = i; continue; }
      if (c === '|' && !stack.length) { cost = 1; continue; }
      if (c === '(') {
        var pm = /^\(\?(?::|=|!|<=|<!)?/.exec(q.slice(i, i + 4));
        stack.push({ big: false, at: i + (pm ? pm[0].length : 1) });
        continue;
      }
      if (c === ')') {
        var g = stack.length ? stack.pop() : { big: false, at: -1 }, mx = quantMax(q, i + 1);
        if (g.big && mx >= 2) return true;
        if (stack.length && (g.big || mx >= BIG)) stack[stack.length - 1].big = true;
        var ga = g.at >= 0 ? atomRe(q, g.at) : null;
        if (mx >= 2 && count(ga, i + 1 + (q.charAt(i + 1) === '{' ? (/^\{[^}]*\}/.exec(q.slice(i + 1)) || ['{'])[0].length : 1), mx)) return true;
        continue;
      }
      if (c === '*' || c === '+' || c === '{') {
        var mq = quantMax(q, i);
        if (mq >= BIG && stack.length) stack[stack.length - 1].big = true;
        if (prev >= 0 && mq >= 2) {
          var qe = c === '{' ? i + (/^\{[^}]*\}/.exec(q.slice(i)) || ['{'])[0].length : i + 1;
          var pa = atomRe(q, prev);
          if (q.charAt(prev) === '.') { cost *= Math.min(mq, CAP) + 1; if (cost > COST_MAX) return true; }
          else if (count(pa, qe, mq)) return true;
        }
      }
    }
    return false;
  }
  function nestedRepeat(q) { return nestedRepeatBase(q) || groupRepeat(q); }

  // scanLines(rx, text, from, word, m, limit, stop): the one per-line regex loop, shared by job() (page thread, sliced) and the
  // worker (whole file). Pushes [s, e] pairs onto m; stop() is asked before every line but the first of a call; returns
  // { start (where to resume), truncated, done }. No outside names but isWord / wordOk: the worker source is built from
  // this function's own text (Function.prototype.toString), so both paths run identical code.
  function scanLines(rx, text, from, word, m, limit, stop) {
    var start = from, lines = 0;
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
        } else if (rx.lastIndex > mt.index + 1) rx.lastIndex = mt.index + 1;
        if (rx.lastIndex > line.length) break;
      }
      start = end + 1;
    }
    return { start: start, truncated: false, done: true };
  }

  // job(text, q, { cs, word, re }) -> { res: { matches, error, truncated }, done, run(budgetMs) -> done }
  // Literal: indexOf, always finished in the first run(). Regex: run per line (no multi-line matches, so backtracking is
  // bounded to one line), zero-length matches advance by one; run(budgetMs) checks the clock after every line and returns
  // false once the budget is spent (it may overshoot by the one line in flight); the next call resumes (the page calls it once
  // per frame so a big file never blocks a frame). A single line cannot be interrupted: see the note in the UI part.
  // longLine(text): some line is over NOLINE_MAX chars. Page-thread regex only: two overlapping runs are quadratic or cubic in the
  // line length (.*.*zq took 3.9 s at 2,000 chars, over 20 s at 4,000); the longest cart line is 324 chars.
  var NOLINE_MAX = 500;
  function longLine(text) {
    for (var s = 0; s < text.length;) { var e = text.indexOf('\n', s); if (e < 0) e = text.length; if (e - s > NOLINE_MAX) return true; s = e + 1; }
    return false;
  }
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
    var rx;
    if ((o.narrow ? nestedRepeatBase : nestedRepeat)(q)) { res.error = 'pattern too slow (nested repeats' + (o.noWorker ? '; no Web Worker here' : '') + ')'; return jb; }
    try { rx = new RegExp(q, 'g' + (cs ? '' : 'i')); } catch (e) { res.error = 'invalid pattern'; return jb; }
    if (o.noWorker && /[*+{]/.test(q) && longLine(text)) { res.error = 'line too long for regex without a Web Worker'; return jb; }
    var start = 0, spent = 0;
    jb.done = false;
    jb.run = function (budgetMs) {
      if (jb.done) return true;
      var ts = Date.now(), t0 = budgetMs === undefined || budgetMs === Infinity ? 0 : ts;
      var r = scanLines(rx, text, start, word, m, LIMIT, t0 ? function () { return Date.now() - t0 >= budgetMs; } : null);
      start = r.start;
      spent += Date.now() - ts;
      if (o.noWorker && spent > DEADLINE_MS) {          // the same cumulative budget as the worker path: same verdict on both
        m.length = 0; res.truncated = false; res.error = 'regex too slow: simplify it'; jb.done = true; return true;
      }
      if (r.truncated) res.truncated = true;
      if (r.done) jb.done = true;
      return r.done;
    };
    return jb;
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
  // sandbox refusing the blob URL, no 'start' within START_MS) the job runs on the page thread behind the WIDENED guard and
  // its refusal text says 'no Web Worker here'. Matches, counts and replace output are identical on both paths and the too-slow verdict is about the same (timing permitting): both run
  // scanLines, and the page-thread job charges its summed run time against the same DEADLINE_MS.
  var DEADLINE_MS = 250, START_MS = 2000;
  var W = { w: null, bad: false, url: '', cur: null, seq: 0, sf: 0 };
  function workerSource() {
    return 'var LIMIT = ' + LIMIT + ';\n' + isWord.toString() + '\n' + wordOk.toString() + '\n' + scanLines.toString() + '\n' +
      'onmessage = function (e) {\n var d = e.data; postMessage({ t: "start", id: d.id });\n' +
      ' var out = { t: "done", id: d.id, error: "", truncated: false, flat: null };\n' +
      ' try {\n  var rx = new RegExp(d.q, "g" + (d.cs ? "" : "i")), m = [];\n' +
      '  var r = scanLines(rx, d.text, 0, d.word, m, LIMIT, null);\n  out.truncated = r.truncated;\n' +
      '  var flat = new Int32Array(m.length * 2);\n  for (var i = 0; i < m.length; i++) { flat[2 * i] = m[i][0]; flat[2 * i + 1] = m[i][1]; }\n' +
      '  out.flat = flat;\n } catch (err) { out.error = "invalid pattern"; }\n' +
      ' postMessage(out, out.flat ? [out.flat.buffer] : []);\n};\n';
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
        for (var i = 0; i < f.length; i += 2) mm.push([f[i], f[i + 1]]);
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
    if (nestedRepeatBase(q)) { res.error = 'pattern too slow (nested repeats)'; return { res: res, done: true, run: function () { return true; }, cancel: function () {} }; }
    try { new RegExp(q, 'g'); } catch (e) { res.error = 'invalid pattern'; return { res: res, done: true, run: function () { return true; }, cancel: function () {} }; }
    var w = getWorker();
    if (!w) return job(text, q, { cs: o.cs, word: o.word, re: true, noWorker: true });
    var jb = { res: res, done: false, async: true, id: ++W.seq, text: text, t1: 0, t2: 0, notify: notify || function () {}, fb: null };
    jb.run = function (b) {
      if (jb.fb) { var d = jb.fb.run(b); if (d) jb.done = true; return d; }
      return jb.done;
    };
    jb.cancel = function () { cancelJob(jb); };
    jb.fallback = function () {
      jb.fb = job(jb.text, q, { cs: o.cs, word: o.word, re: true, noWorker: true });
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
  // false once the page found it cannot use a worker: regex search then runs on the page thread behind the widened guard
  function mainOnly() { return W.bad || typeof Worker === 'undefined'; }

  // standard replacement patterns: $$ $& $` $' $n $nn $<name>
  function expandRep(rep, m, line) {
    return rep.replace(/\$(\$|&|`|'|\d{1,2}|<[^>]*>)/g, function (all, g) {
      if (g === '$') return '$';
      if (g === '&') return m[0];
      if (g === '`') return line.slice(0, m.index);
      if (g === "'") return line.slice(m.index + m[0].length);
      if (g.charAt(0) === '<') return m.groups && m.groups[g.slice(1, -1)] !== undefined ? m.groups[g.slice(1, -1)] : '';
      var n = parseInt(g, 10);
      if (g.length === 2 && n > m.length - 1) { n = parseInt(g.charAt(0), 10); if (n >= 1 && n < m.length) return (m[n] || '') + g.charAt(1); return all; }
      if (n >= 1 && n < m.length) return m[n] || '';
      return all;
    });
  }

  // the replacement text for ONE match: literal text, or (regex) the pattern re-run at the match position on its own
  // line so lookbehind, ^ and \b keep their context, with $1 groups expanded
  function replacement(text, match, q, rep, o, rx) {
    o = o || {};
    if (!o.re) return rep;
    if (!rx) {
      try { rx = new RegExp(q, 'y' + (o.cs ? '' : 'i')); } catch (e) { return text.slice(match[0], match[1]); }
    }
    var ls = text.lastIndexOf('\n', match[0] - 1) + 1, le = text.indexOf('\n', match[0]);
    if (le < 0) le = text.length;
    var line = text.slice(ls, le);
    rx.lastIndex = match[0] - ls;
    var mt = rx.exec(line);
    if (!mt || mt.index !== match[0] - ls || mt[0].length !== match[1] - match[0]) return text.slice(match[0], match[1]);
    return expandRep(rep, mt, line);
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

  EP.Find = { nestedRepeat: nestedRepeat, nestedRepeatBase: nestedRepeatBase, search: search, job: job, jobAuto: jobAuto, mainOnly: mainOnly, resetWorker: resetWorker, DEADLINE_MS: DEADLINE_MS, replaceAllText: replaceAllText, replacement: replacement, nearest: nearest, LIMIT: LIMIT };

  // ---- UI part: the find bar, match boxes and keys (F7, step EE) ---------------------------------------------------
  // Regex search runs in a Web Worker (EP.Find.jobAuto): the page thread only receives the finished result, so a pattern that
  // backtracks cannot freeze the tab; a job past DEADLINE_MS (250 ms of worker time) is terminated and the bar says
  // 'regex too slow: simplify it'. The Enter / F3 / Replace paths cannot wait for a worker: they set a want ('searching') that
  // runs when the job ends, and drop it when the query, flags or text changed meanwhile. Without a Worker the search runs
  // through EP.Find.job in slices of FRAME_MS per animation frame, checked after every line, behind the WIDENED guard
  // (nestedRepeat): nested unbounded repeats, ambiguous unbounded alternations, runs of 3+ overlapping unbounded atoms, a repeated
  // group holding an unbounded quantifier, and a product of repeat counts over 1e7 is refused (cost bound). Measured in node 20 on one 324-char
  // HOMEFIRE line: .*,.*,.*zq 286-339 ms per line (the 99 commas make it cubic); (a+)+$ over 32 a's took more than 30 s and (\w+\s?)+$ took
  // 8.1 s on one line of last_ember. One line cannot be interrupted on the page thread, so a pattern the widened guard misses can still stall the tab
  // for as long as one exec takes; with a Worker that residual risk does not exist. Plain patterns measure well under 1 ms per
  // typical line (the test prints whole-file times); plain-text search stays on the page thread: indexOf cannot backtrack.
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
      tRep.addEventListener('click', function () { showRep(!st.rep); });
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
      var tip = st.re && EP.Find.mainOnly() ? 'No Web Worker here: the regex runs on the page, so patterns that can backtrack heavily are refused' : '';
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
