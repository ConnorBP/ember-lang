'use strict';
// docs_insert_judge.cjs: a judge for Docs Insert plans that shares no code with ide_docs_ui.js. It reads a cart with its own small mask and
// block model and says where a plan is wrong. Used by docs_insert_fuzz_test.cjs. Lambda and do bodies count as statement blocks.
// An independent structural model of a cart: masked text, brace and paren pairs, block kinds, statements per block.
function mask(code) {
  const out = code.split('');
  let i = 0;
  const blank = (a, b) => { for (let k = a; k < b; k++) if (out[k] !== '\n') out[k] = ' '; };
  const spans = [];
  while (i < code.length) {
    const c = code[i], d = code[i + 1];
    if (c === '/' && d === '/') { let e = code.indexOf('\n', i); if (e < 0) e = code.length; spans.push([i, e]); blank(i, e); i = e; continue; }
    if (c === '/' && d === '*') { let e = code.indexOf('*/', i + 2); e = e < 0 ? code.length : e + 2; spans.push([i, e]); blank(i, e); i = e; continue; }
    if ((c === 'r' && code.startsWith('"""', i + 1) && !/[A-Za-z0-9_]/.test(code[i - 1] || '')) || code.startsWith('"""', i)) {
      const s = c === 'r' ? i + 1 : i; let e = code.indexOf('"""', s + 3); e = e < 0 ? code.length : e + 3; spans.push([i, e]); blank(i, e); i = e; continue;
    }
    if (c === '"' || c === "'") {
      let e = i + 1; while (e < code.length && code[e] !== c && code[e] !== '\n') { if (code[e] === '\\') e++; e++; }
      e = Math.min(e + 1, code.length); spans.push([i, e]); blank(i, e); i = e; continue;
    }
    i++;
  }
  return { masked: out.join(''), spans };
}
function model(code) {
  const { masked, spans } = mask(code);
  const pairs = [], parens = new Map(), stack = [], pstack = [], pairAt = new Map();
  for (let i = 0; i < masked.length; i++) {
    const c = masked[i];
    if (c === '(' || c === '[') pstack.push(i);
    else if (c === ')' || c === ']') { const o = pstack.pop(); if (o !== undefined) { parens.set(o, i); parens.set(i, o); } }
    else if (c === '{') stack.push({ open: i, parent: stack.length ? stack[stack.length - 1] : null });
    else if (c === '}') { const p = stack.pop(); if (p) { p.close = i; pairs.push(p); pairAt.set(p.open, p); } }
  }
  pairs.sort((a, b) => a.open - b.open);
  for (const p of pairs) {
    let j = p.open - 1;
    while (j >= 0) {
      const c = masked[j];
      if (c === ')' || c === ']') { j = parens.has(j) ? parens.get(j) - 1 : j - 1; continue; }
      if (c === ';' || c === '{' || c === '}') break;
      j--;
    }
    p.header = masked.slice(j + 1, p.open).trim().replace(/^,\s*/, '');
    const h = p.header;
    p.kind = /\bfn\s+[A-Za-z_]\w*\s*\(/.test(h) ? 'fn'
      : /\bfn\s*\(/.test(h) ? 'lambda'
      : /^(?:else\s+)?if\b|^else$|^while\b|^for\b|^do$|^loop$|^try$|^catch\b/.test(h) ? 'ctl'
      : /=>$/.test(h) ? 'arm'
      : /^(?:case\b[^]*|default\s*):$/.test(h) ? 'case'
      : /\bmatch\b/.test(h) ? 'match'
      : /^switch\b/.test(h) ? 'switch'
      : /^(?:@\w+\s+)*(?:struct|enum)\b/.test(h) ? 'decl'
      : h === '' ? 'block' : 'expr';
    p.stmt = ['fn', 'lambda', 'ctl', 'arm', 'case', 'block'].includes(p.kind);
  }
  // statements of each statement block
  const nextWord = (i) => { while (i < masked.length && /\s/.test(masked[i])) i++; return /^[A-Za-z_]\w*/.exec(masked.slice(i, i + 20)); };
  for (const p of pairs) {
    if (!p.stmt) continue;
    const st = []; let cur = null, i = p.open + 1;
    while (i < p.close) {
      const c = masked[i];
      if (/\s/.test(c)) { i++; continue; }
      if (!cur) cur = { start: i };
      if (c === '(' || c === '[') { i = (parens.get(i) || i) + 1; continue; }
      if (c === '{') {
        const child = pairAt.get(i); if (!child) { i++; continue; }
        i = child.close + 1;
        const head = masked.slice(cur.start, child.open).trim();
        const compound = /^(?:if|else|while|for|loop|match|switch|try)\b/.test(head) || head === '' || /^(?:case\b[^]*|default\s*):$/.test(head);
        if (compound) { const w = nextWord(i); if (!(w && (w[0] === 'else' || w[0] === 'catch'))) { cur.end = i; st.push(cur); cur = null; } }
        continue;
      }
      if (c === ';') { cur.end = i + 1; st.push(cur); cur = null; i++; continue; }
      i++;
    }
    if (cur) { cur.end = p.close; cur.open = true; st.push(cur); }
    st.forEach((s) => { s.text = masked.slice(s.start, s.end).trim(); s.jump = /^(?:return|break|continue)\b/.test(s.text); });
    p.stmts = st;
  }
  const lineOf = (x) => { let n = 0; for (let i = 0; i < x; i++) if (code.charCodeAt(i) === 10) n++; return n; };
  const lineStarts = [0]; for (let i = 0; i < code.length; i++) if (code.charCodeAt(i) === 10) lineStarts.push(i + 1);
  const lineAt = (x) => { let lo = 0, hi = lineStarts.length - 1; while (lo < hi) { const m = (lo + hi + 1) >> 1; if (lineStarts[m] <= x) lo = m; else hi = m - 1; } return lo; };
  const inside = (p, x) => p.open < x && x <= p.close;
  const innermost = (x, pred) => { let best = null; for (const p of pairs) if (inside(p, x) && (!pred || pred(p)) && (!best || p.open > best.open)) best = p; return best; };
  const fnOf = (x) => innermost(x, (p) => p.kind === 'fn');
  const spanEnd = (x) => { for (const [a, b] of spans) if (a < x && x < b) return b; return x; };
  const tick = pairs.find((p) => p.kind === 'fn' && /@on_tick\b/.test(p.header));
  const hasDelim = (a, b) => { for (let i = a; i < b; i++) { const c = masked[i]; if ((c === '(' || c === '[') && parens.has(i) && parens.get(i) < b) { i = parens.get(i); continue; } if (c === ';' || c === '{' || c === '}') return true; } return false; };
  return { code, masked, pairs, innermost, fnOf, lineAt, spanEnd, tick, inside, lineStarts, hasDelim };
}
const isAncestor = (a, b) => { for (let p = b.parent; p; p = p.parent) if (p === a) return true; return false; };

// judge(model, caret, plan) -> null when the place is right, else a short reason. plan: { from, to, text }; statements only.
function judgeStatement(m, caret, plan) {
  const p = m.spanEnd(caret), q = plan.from;
  const Fp = m.fnOf(p), Fq = m.fnOf(q);
  if (!Fq) return 'not in a function';
  const anyQ = m.innermost(q), Bq = m.innermost(q, (x) => x.stmt);
  if (anyQ && !anyQ.stmt) return 'inside ' + anyQ.kind + ' braces';
  if (!Fp) {
    const header = m.pairs.find((x) => x.kind === 'fn' && x.open >= p && !m.hasDelim(p, x.open));
    if (header && Fq === header && header === m.tick) return null;
    if (header && Fq === header) return header.stmts.some((s) => s.end <= q) ? 'below the top of the function whose header holds the caret' : null;
    const closed = m.pairs.find((x) => x.kind === 'fn' && x.close < p && m.lineAt(x.close) === m.lineAt(p));
    if (closed && Fq === closed) return closed.stmts.some((s) => s.start >= q && !s.jump && !closed.stmts.some((j) => j.jump && m.lineAt(j.start) === m.lineAt(s.start))) ? 'not at the end of the function closed on the caret line' : null;
    if (Fq !== m.tick) return 'caret outside functions, not in tick';
    const later = m.tick.stmts.filter((s) => s.start >= q && !s.jump);
    return later.length ? 'not at the end of tick' : null;
  }
  if (Fp !== Fq) return 'other function (caret in ' + /fn\s+(\w+)/.exec(Fp.header)[1] + ', placed in ' + /fn\s+(\w+)/.exec(Fq.header)[1] + ')';
  const Bp = m.innermost(p, (x) => x.stmt);
  const pl = m.lineAt(p);
  const st = Bq.stmts;
  const within = st.find((s) => s.start < q && q < s.end && m.masked.slice(s.start, q).trim() && m.masked.slice(q, s.end).trim());
  if (within) return 'inside a statement';
  const prevSt = st.filter((s) => s.end <= q).pop(), nextSt = st.find((s) => s.start >= q);
  if (prevSt && prevSt.jump) return 'after a jump';
  if (Bq === Bp || isAncestor(Bq, Bp)) {
    for (let X = Bp; X && X !== Bq; X = X.parent) if (m.lineAt(X.close) !== pl) return 'left the caret block (' + X.kind + ' ' + X.header.slice(0, 30).replace(/\s+/g, ' ') + ')';
    if (q >= p || m.lineAt(q) >= pl) {
      const skipped = st.filter((s) => s.start > p && s.start < q && m.lineAt(s.start) !== pl);
      if (skipped.length) return 'skips ' + skipped.length + ' statement(s) (' + skipped[0].text.slice(0, 30).replace(/\s+/g, ' ') + ')';
      return null;
    }
    const jumpOnLine = nextSt && st.find((s) => s.jump && s.start >= nextSt.start && m.lineAt(s.start) === m.lineAt(nextSt.start));
    if (!jumpOnLine) return 'above the caret, not above a jump';
    const between = st.filter((s) => s.start > nextSt.start && s.start < p && m.lineAt(s.start) !== m.lineAt(nextSt.start));
    if (between.length) return 'above an earlier jump';
    return null;
  }
  if (isAncestor(Bp, Bq) || (Bp && Bq.parent && isAncestor(Bp, Bq.parent)) || Bq.parent === Bp || true) {
    const before = st.filter((s) => s.end <= q);
    if (p <= Bq.open && !m.hasDelim(p, Bq.open) && !before.length) return null;
    if (m.lineAt(Bq.open) === pl && !before.length && !/[{}]/.test(m.masked.slice(p, Bq.open))) return null;
    if (m.lineAt(Bq.open) === pl && !before.length) return 'AMBIG caret before a } on a line that opens the next branch';
    return 'different block (' + Bq.kind + ' ' + Bq.header.slice(0, 30).replace(/\s+/g, ' ') + ')';
  }
}
function judgeDeclaration(m, caret, plan) {
  const q = plan.from;
  if (m.innermost(q)) return 'declaration inside braces';
  const before = m.masked.slice(0, q).replace(/\s+$/, '');
  if (/@\w+(?:\([^)]*\))?$/.test(before)) return 'between an annotation and its declaration';
  return null;
}
module.exports = { mask, model, judgeStatement, judgeDeclaration };
