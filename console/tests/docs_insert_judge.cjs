'use strict';
// docs_insert_judge.cjs: a judge for Docs Insert plans that shares no code with ide_docs_ui.js. Used by docs_insert_fuzz_test.cjs.
// It has two models of a cart. The token model reads the cart as src/lexer.cpp does and classifies every brace from the tokens (src/parser.cpp);
// it says whether the inserted text is live code, at a statement boundary, and in the caret's own function. A lambda body is a function; a named
// function owns its header, from its annotations to its '{', and a plan for a caret there must go to the top of its body (the guard refuses
// such a caret, so it never plans one). The block model reads
// masked text and says where in the block the statement went (after the caret's statement, above a jump, not past the next statement); it
// judges only carts the lexer reads without error.
const KW = new Set(['fn', 'if', 'else', 'while', 'for', 'do', 'try', 'catch', 'switch', 'match', 'case', 'default', 'struct', 'enum', 'namespace',
  'return', 'break', 'continue', 'throw', 'let', 'global', 'const', 'priv', 'constexpr', 'static_assert', 'in', 'yield']);
const isAlpha = (c) => (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
const isDig = (c) => c >= '0' && c <= '9';
const isHex = (c) => isDig(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
const isAlnum_ = (c) => isAlpha(c) || isDig(c) || c === '_';

// kind: 0 code or blank, 1 comment, 2 string of any sort. opts.chars: read 'x' as a C char literal (the user's intent in a C-like cart).
function lex(code, opts) {
  const n = code.length, kind = new Uint8Array(n), toks = [], spans = [];
  let i = 0, firstErr = null, unclosed = null;
  const mark = (a, b, k) => { kind.fill(k, a, b); spans.push([a, b]); };
  const err = (at, what, toEnd) => { if (!firstErr) firstErr = { at, what }; if (toEnd && !unclosed) unclosed = { at, what }; };
  const tok = (s, e, ty) => toks.push({ s, e, ty, v: code.slice(s, e) });
  while (i < n) {
    const c = code[i], d = code[i + 1];
    if (c === ' ' || c === '\t' || c === '\r' || c === '\n') { i++; continue; }
    if (c === '/' && d === '/') { let e = i; while (e < n && code[e] !== '\n') e++; mark(i, e, 1); i = e; continue; }
    if (c === '/' && d === '*') {
      let e = i + 2;
      while (e + 1 < n && !(code[e] === '*' && code[e + 1] === '/')) e++;
      if (e + 1 < n) { mark(i, e + 2, 1); i = e + 2; } else { mark(i, n, 1); err(i, 'comment', true); i = n; }
      continue;
    }
    if (c === '@') { tok(i, i + 1, 'p'); i++; continue; }
    if (c === 'f' && d === '"') {
      let j = i + 2, depth = 0, closed = false;
      while (j < n) {
        const ch = code[j];
        if (depth === 0) {
          if (ch === '"') { closed = true; break; }
          if ((ch === '{' || ch === '}') && code[j + 1] === ch) { j += 2; continue; }
          if (ch === '{') depth = 1;
          j++; continue;
        }
        if (ch === '"') {
          j++;
          while (j < n && code[j] !== '"') j += (code[j] === '\\' && j + 1 < n) ? 2 : 1;
          if (j >= n) break;
          j++; continue;
        }
        if (ch === '{') depth++; else if (ch === '}') depth--;
        j++;
      }
      if (!closed) { mark(i, n, 2); err(i, 'f-string', true); tok(i, n, 's'); i = n; continue; }
      mark(i, j + 1, 2); tok(i, j + 1, 's'); i = j + 1; continue;
    }
    if (c === 'r' && i + 3 < n && d === '"' && code[i + 2] === '"' && code[i + 3] === '"') {
      let j = i + 4;
      while (j < n && !(code[j] === '"' && j + 2 < n && code[j + 1] === '"' && code[j + 2] === '"')) j++;
      if (j + 2 >= n || code[j] !== '"') { mark(i, n, 2); err(i, 'raw string', true); tok(i, n, 's'); i = n; continue; }
      mark(i, j + 3, 2); tok(i, j + 3, 's'); i = j + 3; continue;
    }
    if (isAlpha(c) || c === '_') { let j = i + 1; while (j < n && isAlnum_(code[j])) j++; tok(i, j, KW.has(code.slice(i, j)) ? 'kw' : 'id'); i = j; continue; }
    if (isDig(c)) {
      let j = i, flt = false;
      if (c === '0' && (d === 'x' || d === 'X')) {
        j += 2; const s = j; while (j < n && isHex(code[j])) j++;
        if (j === s) err(i, 'number');
        if (j < n && isAlnum_(code[j])) { err(i, 'number'); while (j < n && isAlnum_(code[j])) j++; }
        tok(i, j, 'num'); i = j; continue;
      }
      while (j < n && isDig(code[j])) j++;
      if (code[j] === '.' && code[j + 1] !== '.') { flt = true; j++; while (j < n && isDig(code[j])) j++; }
      if (!flt && (code[j] === 'e' || code[j] === 'E')) {
        let k = j + 1; if (code[k] === '+' || code[k] === '-') k++;
        if (isDig(code[k] || '')) { flt = true; j = k; while (j < n && isDig(code[j])) j++; }
      }
      if (!flt && (code[j] === 'u' || code[j] === 'i')) { err(j, 'number'); while (j < n && isAlnum_(code[j])) j++; tok(i, j, 'num'); i = j; continue; }
      if (code[j] === 'f' || code[j] === 'F') j++;
      tok(i, j, 'num'); i = j; continue;
    }
    if (c === '"') {
      let j = i + 1, broke = false;
      while (j < n && code[j] !== '"') {
        if (code[j] === '\n') { broke = true; break; }
        if (code[j] === '\\') { j += 2; continue; }
        j++;
      }
      if (broke) { err(i, 'string'); mark(i, j, 2); tok(i, j, 's'); i = j; continue; }
      if (j >= n) { mark(i, n, 2); err(i, 'string', true); tok(i, n, 's'); i = n; continue; }
      mark(i, j + 1, 2); tok(i, j + 1, 's'); i = j + 1; continue;
    }
    if (opts && opts.chars && c === "'") {
      let j = i + 1; if (code[j] === '\\') j++; j++;
      if (code[j] === "'") { mark(i, j + 1, 2); tok(i, j + 1, 's'); i = j + 1; continue; }
    }
    const two = code.slice(i, i + 2);
    if (two === '=>' || two === '->' || two === '::' || two === '..') { tok(i, i + 2, 'p'); i += 2; continue; }
    if ('(){}[],;:?~.-+*/%=!<>&|^'.indexOf(c) >= 0) { tok(i, i + 1, 'p'); i++; continue; }
    err(i, 'character'); tok(i, i + 1, 'err'); i++;
  }
  return { kind, toks, spans, firstErr, unclosed };
}

const STMT = new Set(['fn', 'lambda', 'ctl', 'arm', 'block']);
function structure(code, opts) {
  const L = lex(code, opts), t = L.toks, N = t.length;
  const isP = (k, v) => k < N && t[k].ty === 'p' && t[k].v === v;
  const isK = (k, v) => k < N && t[k].ty === 'kw' && t[k].v === v;
  // bracket pairs: braces on their own stack (a stray '}' is ignored, an open '{' closes at the end), ( and [ on another
  const mate = new Int32Array(N).fill(-1), braceStack = [], parStack = [];
  const braces = [], braceAtTok = new Map();
  for (let k = 0; k < N; k++) {
    const v = t[k].ty === 'p' ? t[k].v : '';
    if (v === '{') { const b = { openTok: k, closeTok: -1, open: t[k].s, close: code.length, parent: braceStack.length ? braceStack[braceStack.length - 1] : null, kind: null }; braces.push(b); braceAtTok.set(k, b); braceStack.push(b); }
    else if (v === '}') { const b = braceStack.pop(); if (b) { b.closeTok = k; b.close = t[k].s; mate[b.openTok] = k; mate[k] = b.openTok; } }
    else if (v === '(' || v === '[') parStack.push(k);
    else if (v === ')' || v === ']') { const o = parStack.pop(); if (o !== undefined) { mate[o] = k; mate[k] = o; } }
  }
  const after = (k) => (mate[k] >= 0 ? mate[k] + 1 : N);
  function skipType(k) {
    if (isK(k, 'fn')) { k++; if (isP(k, '(')) k = after(k); if (isP(k, '->')) return skipType(k + 1); return k; }
    if (isP(k, '(')) return after(k);
    if (k < N && (t[k].ty === 'id' || t[k].ty === 'kw')) { k++; while (isP(k, '::') && k + 1 < N) k += 2; while (isP(k, '[')) k = after(k); return k; }
    return k;
  }
  const want = new Map();
  for (let k = 0; k < N; k++) {
    const x = t[k];
    if (x.ty === 'kw') {
      if (x.v === 'fn') {
        let j = k + 1, named = false, name = '';
        if (j < N && t[j].ty === 'id' && isP(j + 1, '(')) { named = true; name = t[j].v; j++; }
        if (!named && isP(j, '[')) j = after(j);
        if (!isP(j, '(')) continue;
        j = after(j);
        if (isP(j, '->')) j = skipType(j + 1);
        if (isP(j, '{')) {
          let h = k;
          if (named) {               // modifiers and annotations above belong to the header
            for (;;) {
              if (h > 0 && t[h - 1].ty === 'kw' && (t[h - 1].v === 'priv' || t[h - 1].v === 'constexpr')) { h--; continue; }
              if (h > 1 && t[h - 1].ty === 'id' && isP(h - 2, '@')) { h -= 2; continue; }
              if (h > 0 && isP(h - 1, ')') && mate[h - 1] > 1 && t[mate[h - 1] - 1].ty === 'id' && isP(mate[h - 1] - 2, '@')) { h = mate[h - 1] - 2; continue; }
              break;
            }
          }
          want.set(j, { kind: named ? 'fn' : 'lambda', head: t[h].s, fnTok: k, name: named ? name : 'lambda@' + x.s });
        }
      } else if (x.v === 'if' || x.v === 'while' || x.v === 'for' || x.v === 'catch' || x.v === 'switch' || x.v === 'match') {
        if (!isP(k + 1, '(')) continue;
        const j = after(k + 1);
        if (isP(j, '{')) want.set(j, { kind: x.v === 'switch' ? 'switch' : x.v === 'match' ? 'match' : 'ctl', head: x.s, word: x.v });
      } else if (x.v === 'else' || x.v === 'do' || x.v === 'try') {
        if (isP(k + 1, '{')) want.set(k + 1, { kind: 'ctl', head: x.s, word: x.v });
      } else if (x.v === 'struct' || x.v === 'enum' || x.v === 'namespace') {
        let j = k + 2;
        if (x.v === 'enum' && isP(j, ':')) j = skipType(j + 1);
        if (isP(j, '{')) want.set(j, { kind: 'decl', head: x.s, word: x.v });
      }
    } else if (x.ty === 'p' && x.v === '=>' && isP(k + 1, '{')) want.set(k + 1, { kind: 'arm', head: x.s });
  }
  for (const b of braces) {
    const w = want.get(b.openTok);
    if (w) { Object.assign(b, w); continue; }
    const pk = b.openTok - 1, P = b.parent;
    const prevV = pk >= 0 ? t[pk].v : '';
    const inStmtCtx = P && (STMT.has(P.kind) || (P.kind === 'switch'));
    let prevEndsStmt = pk < 0 ? false : prevV === ';' || (P && pk === P.openTok) || (prevV === ':' && P && P.kind === 'switch');
    if (prevV === '}' && t[pk].ty === 'p') { const C = braceAtTok.get(mate[pk]); prevEndsStmt = !!C && (C.kind === 'ctl' || C.kind === 'block' || C.kind === 'switch' || C.kind === 'match'); }
    b.kind = inStmtCtx && prevEndsStmt ? 'block' : 'expr';
    b.head = t[b.openTok].s;
  }
  const fns = braces.filter((b) => b.kind === 'fn' || b.kind === 'lambda');
  const firstTokAtOrAfter = (x) => { let lo = 0, hi = N; while (lo < hi) { const m = (lo + hi) >> 1; if (t[m].s < x) lo = m + 1; else hi = m; } return lo; };
  const lastTokEndingBy = (x) => { let lo = 0, hi = N; while (lo < hi) { const m = (lo + hi) >> 1; if (t[m].e <= x) lo = m + 1; else hi = m; } return lo - 1; };
  const innermost = (x, pred) => {
    let lo = 0, hi = braces.length;
    while (lo < hi) { const m = (lo + hi) >> 1; if (braces[m].open < x) lo = m + 1; else hi = m; }
    for (let b = lo > 0 ? braces[lo - 1] : null; b; b = b.parent) if (x <= b.close && (!pred || pred(b))) return b;
    return null;
  };
  const bodyFn = (x) => innermost(x, (b) => b.kind === 'fn' || b.kind === 'lambda');
  // a named function owns its header (annotations to '{'); a lambda only its body, its header being part of the enclosing statement
  const caretFn = (x) => { let best = null, bs = -1; for (const b of fns) { const s = b.kind === 'lambda' ? b.open + 1 : b.head; if (s <= x && x <= b.close && s > bs) { best = b; bs = s; } } return best; };
  const lineStarts = [0]; for (let i = 0; i < code.length; i++) if (code.charCodeAt(i) === 10) lineStarts.push(i + 1);
  const lineAt = (x) => { let lo = 0, hi = lineStarts.length - 1; while (lo < hi) { const m = (lo + hi + 1) >> 1; if (lineStarts[m] <= x) lo = m; else hi = m - 1; } return lo; };
  return { code, L, t, N, mate, braces, braceAtTok, fns, innermost, bodyFn, caretFn, firstTokAtOrAfter, lastTokEndingBy, lineAt, isP, isK };
}

const JUMPS = new Set(['return', 'break', 'continue', 'throw']);
// the first token of the statement that ends with token `end` inside brace B (scanning back at B's depth)
function stmtStartTok(S, B, end) {
  const { t, mate, braceAtTok } = S;
  let k = end - 1;
  while (k > B.openTok) {
    const v = t[k].ty === 'p' ? t[k].v : '';
    if (v === ')' || v === ']') { k = mate[k] >= 0 ? mate[k] - 1 : k - 1; continue; }
    if (v === '}') {
      const C = braceAtTok.get(mate[k]);
      if (C && (C.kind === 'ctl' || C.kind === 'block' || C.kind === 'switch' || C.kind === 'match')) {
        const nx = t[k + 1];
        if (!(nx && nx.ty === 'kw' && (nx.v === 'else' || nx.v === 'catch' || (nx.v === 'while' && C.word === 'do')))) return k + 1;
      }
      k = mate[k] >= 0 ? mate[k] - 1 : k - 1; continue;
    }
    if (v === ';' || v === '{') return k + 1;
    if (v === ':' && B.kind === 'switch') return k + 1;
    k--;
  }
  return B.openTok + 1;
}

// lexical: the result reads as the cart before from, the text alone, and the cart after to
function lexical(S, plan, textLex, opts) {
  const code = S.code, out = code.slice(0, plan.from) + plan.text + code.slice(plan.to), L2 = lex(out, opts), K = S.L.kind, k2 = L2.kind, tl = textLex.kind;
  for (let i = 0; i < plan.from; i++) if (k2[i] !== K[i]) return 'LEX: the code before the insert reads differently';
  for (let i = 0; i < plan.text.length; i++) if (k2[plan.from + i] !== tl[i]) return 'LEX: the inserted text is not code (in a ' + (k2[plan.from + i] === 1 ? 'comment' : 'string') + ')';
  const d = plan.from + plan.text.length - plan.to;
  for (let i = plan.to; i < code.length; i++) if (k2[i + d] !== K[i]) return 'LEX: the code after the insert reads differently';
  const before = plan.from > 0 ? code[plan.from - 1] : ' ', first = plan.text[0] || ' ', last = plan.text[plan.text.length - 1] || ' ', next = plan.to < code.length ? code[plan.to] : ' ';
  if (!K[plan.from - 1] && isAlnum_(before) && isAlnum_(first)) return 'JOIN: joins the token before';
  if (isAlnum_(last) && isAlnum_(next) && !K[plan.to]) return 'JOIN: joins the token after';
  return null;
}

// '' or why the plan is wrong
function judgeTokens(S, caret, plan) {
  const q = plan.from, t = S.t;
  const F = S.bodyFn(q);
  if (!F) return 'OUTSIDE: not in a function body';
  const B = S.innermost(q);
  if (!B) return 'OUTSIDE: no brace';
  if (!(STMT.has(B.kind) || B.kind === 'switch')) return 'NOTSTMT: inside ' + B.kind + ' braces';
  const pk = S.lastTokEndingBy(q), nk = S.firstTokAtOrAfter(plan.to);
  // paren depth at q inside B
  let depth = 0;
  for (let k = B.openTok + 1; k <= pk; k++) { const v = t[k].ty === 'p' ? t[k].v : ''; if (v === '(' || v === '[') depth++; else if (v === ')' || v === ']') depth--; }
  if (depth > 0) return 'INSIDE: inside parentheses';
  const pv = pk >= 0 && t[pk].ty === 'p' ? t[pk].v : (pk >= 0 ? t[pk].v : '');
  const nv = nk < S.N ? t[nk].v : '';
  let ok = pk === B.openTok || pv === ';';
  if (B.kind === 'switch') {
    if (pk === B.openTok) return 'NOTSTMT: before the first case label';
    if (pv === ':') ok = true;
  }
  if (pv === '}' && t[pk].ty === 'p') {
    const C = S.braceAtTok.get(S.mate[pk]);
    if (C && (C.kind === 'ctl' || C.kind === 'block' || C.kind === 'switch' || C.kind === 'match')) {
      if (C.word === 'do') return 'INSIDE: between a do body and its while';
      ok = true;
    } else return 'INSIDE: after the } of ' + (C ? C.kind : '?') + ' braces';
  }
  if (!ok) return 'INSIDE: after "' + pv + '"';
  if (nv === 'else' || nv === 'catch') return 'INSIDE: before ' + nv;
  const CF = S.caretFn(caret);
  if (CF && CF !== F) return 'OTHERFN: caret in ' + CF.name + (CF.kind === 'fn' && caret <= CF.open ? ' (header)' : '') + ', placed in ' + F.name;
  if (CF && CF.kind === 'fn' && caret <= CF.open && pk !== CF.openTok) return 'HEADER: not at the top of the function whose header holds the caret';
  if (pv === ';') {
    const st = stmtStartTok(S, B, pk);
    if (st < S.N && t[st].ty === 'kw' && JUMPS.has(t[st].v)) return 'DEAD: after ' + t[st].v;
  }
  return '';
}
function judgeDeclarationTokens(S, caret, plan) {
  const q = plan.from, t = S.t;
  const B = S.innermost(q);
  if (B) return 'DECL: inside ' + B.kind + ' braces';
  const pk = S.lastTokEndingBy(q), nk = S.firstTokAtOrAfter(plan.to);
  if (pk >= 0 && !(t[pk].v === ';' || t[pk].v === '}')) return 'DECL: after "' + t[pk].v + '" inside a top-level item';
  if (pk >= 0 && t[pk].v === '}' ) { const nx = t[nk]; if (nx && nx.ty === 'p' && nx.v !== '@') return 'DECL: before "' + nx.v + '"'; }
  if (nk < S.N && !(t[nk].ty === 'kw' || t[nk].ty === 'id' || t[nk].v === '@' || t[nk].v === ';')) return 'DECL: before "' + t[nk].v + '"';
  return '';
}

// The block model: masked text (comments and strings as the lexer reads them), brace and paren pairs, block kinds, statements per block.
function mask(code, spans) {
  const out = code.split('');
  for (const [a, b] of spans) for (let k = a; k < b; k++) if (out[k] !== '\n') out[k] = ' ';
  return { masked: out.join(''), spans };
}
function hollow(text) {                  // text with the inside of every balanced () and [] dropped
  const out = [], opens = [];
  for (const c of text) {
    if (c === '(' || c === '[') opens.push(out.length);
    else if ((c === ')' || c === ']') && opens.length) out.length = opens.pop() + 1;
    out.push(c);
  }
  return out.join('');
}
function blockModel(code, spans) {
  const { masked } = mask(code, spans);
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
    const h = hollow(p.header);          // a lambda inside a condition or an argument list does not make the block around it a lambda
    p.kind = /\bfn\s+[A-Za-z_]\w*\s*\(/.test(h) ? 'fn'
      : /\bfn\s*(?:\[[^\]]*\]\s*)?\(/.test(h) ? 'lambda'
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
  const fnOf = (x) => innermost(x, (p) => p.kind === 'fn' || p.kind === 'lambda');
  const spanEnd = (x) => { for (const [a, b] of spans) if (a < x && x < b) return b; return x; };
  const tick = pairs.find((p) => p.kind === 'fn' && /@on_tick\b/.test(p.header));
  const hasDelim = (a, b) => { for (let i = a; i < b; i++) { const c = masked[i]; if ((c === '(' || c === '[') && parens.has(i) && parens.get(i) < b) { i = parens.get(i); continue; } if (c === ';' || c === '{' || c === '}') return true; } return false; };
  return { code, masked, pairs, innermost, fnOf, lineAt, spanEnd, tick, inside, lineStarts, hasDelim };
}
const nameOf = (p) => (/\bfn\s+(\w+)/.exec(p.header) || [0, 'a lambda'])[1];
const isAncestor = (a, b) => { for (let p = b.parent; p; p = p.parent) if (p === a) return true; return false; };

// judge(model, caret, plan) -> null when the place is right, else a short reason. plan: { from, to, text }; statements only.
function judgeBlocks(m, caret, plan) {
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
  if (Fp !== Fq) return 'other function (caret in ' + nameOf(Fp) + ', placed in ' + nameOf(Fq) + ')';
  const Bp = m.innermost(p, (x) => x.stmt);
  const pl = m.lineAt(p);
  const st = Bq.stmts;
  const within = st.find((s) => s.start < q && q < s.end && m.masked.slice(s.start, q).trim() && m.masked.slice(q, s.end).trim());
  if (within) return 'inside a statement';
  const prevSt = st.filter((s) => s.end <= q).pop(), nextSt = st.find((s) => s.start >= q);
  if (prevSt && prevSt.jump) return 'after a jump';
  if (Bq === Bp || isAncestor(Bq, Bp)) {
    for (let X = Bp; X && X !== Bq; X = X.parent) if (m.lineAt(X.close) !== pl) return 'left the caret block (' + X.kind + ' ' + X.header.slice(0, 30).replace(/\s+/g, ' ') + ')';
    if (q >= p || m.lineAt(q + (plan.text[0] === '\n' ? 1 : 0)) >= pl) {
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
function judgeDeclarationBlocks(m, caret, plan) {
  const q = plan.from;
  if (m.innermost(q)) return 'declaration inside braces';
  // trimEnd and a bounded tail: a regex anchored at the end of the whole text (/\s+$/, /@\w+(?:\([^)]*\))?$/) rescans the text before the caret for every
  // caret, which made the fuzz quadratic in the size of the cart; an annotation never runs to 2,000 characters
  const before = m.masked.slice(0, q).trimEnd();
  if (/@\w+(?:\([^)]*\))?$/.test(before.slice(-2000))) return 'between an annotation and its declaration';
  return null;
}

// whether the text of a plan reads as live code in the cart; the answer is the same for every caret that gets the plan
function liveText(m, plan) {
  const key = plan.from + '|' + plan.to + '|' + plan.text;
  if (!m.live.has(key)) {
    if (!m.textLex.has(plan.text)) m.textLex.set(plan.text, lex(plan.text, m.opts));
    m.live.set(key, lexical(m.tokens, plan, m.textLex.get(plan.text), m.opts));
  }
  return m.live.get(key);
}
// the reason a plan is wrong, else null. plan: { from, to, text }
function judgeStatement(m, caret, plan) {
  return liveText(m, plan) || judgeTokens(m.tokens, caret, plan) || (m.blocks ? judgeBlocks(m.blocks, caret, plan) : null);
}
function judgeDeclaration(m, caret, plan) {
  return liveText(m, plan) || judgeDeclarationTokens(m.tokens, caret, plan) || (m.blocks ? judgeDeclarationBlocks(m.blocks, caret, plan) : null);
}
// opts.chars reads 'x' as a character literal, as a C programmer typing a cart means it
function model(code, opts) {
  const tokens = structure(code, opts);
  return { code, opts, tokens, blocks: tokens.L.firstErr ? null : blockModel(code, tokens.L.spans), lineAt: tokens.lineAt, live: new Map(), textLex: new Map() };
}
module.exports = { lex, model, judgeStatement, judgeDeclaration };
