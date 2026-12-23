'use strict';
// ember_js.cjs - a small Ember -> JavaScript translator, enough to run ember_pinball.ember without the web module.
//
// Why it exists: the web module interprets a pinball tick in 1 to 3 ms, so loop, score and launch statistics over thousands of
// balls would take hours. The translated cart is 30 to 150 times faster and bit-exact with the module: checks.cjs `parity`
// plays the same seed and button masks on both and compares every dumped field of every tick. Never trust a number from this
// file without that check.
//
// Scope: i64 arithmetic whose values stay below 2^53 (truncating / and %), bool, u8 casts, arrays, structs in global
// arrays, functions, const, global, let, if, while, for, break, continue, return, ternaries and strings. Anything else
// throws. Natives are supplied by the caller. ASCII only.

const KW = new Set(['fn', 'let', 'mut', 'const', 'global', 'struct', 'if', 'else', 'while', 'for', 'return', 'break', 'continue', 'import', 'true', 'false', 'as']);
const OPS = ['<<=', '>>=', '...', '&&', '||', '==', '!=', '<=', '>=', '+=', '-=', '*=', '/=', '%=', '&=', '|=', '^=', '<<', '>>', '->', '..',
  '+', '-', '*', '/', '%', '=', '<', '>', '!', '&', '|', '^', '~', '?', ':', ';', ',', '.', '(', ')', '[', ']', '{', '}', '@'];

function lex(src) {
  const out = [];
  let i = 0, line = 1;
  while (i < src.length) {
    const c = src[i];
    if (c === '\n') { line++; i++; continue; }
    if (c === ' ' || c === '\t' || c === '\r') { i++; continue; }
    if (c === '/' && src[i + 1] === '/') { while (i < src.length && src[i] !== '\n') i++; continue; }
    if (c === '/' && src[i + 1] === '*') { i += 2; while (!(src[i] === '*' && src[i + 1] === '/')) { if (src[i] === '\n') line++; i++; } i += 2; continue; }
    if (c === 'r' && src.startsWith('"""', i + 1)) i++;
    else if (/[A-Za-z_]/.test(c)) { let j = i; while (/[A-Za-z0-9_]/.test(src[j] || '')) j++; const s = src.slice(i, j); out.push({ k: KW.has(s) ? 'kw' : 'id', s, line }); i = j; continue; }
    if (/[0-9]/.test(c)) { let j = i; while (/[0-9A-Fa-fxX_]/.test(src[j] || '')) j++; out.push({ k: 'num', s: src.slice(i, j).replace(/_/g, ''), line }); i = j; continue; }
    if (src.startsWith('"""', i)) {   // a raw multi-line string (sprites, tunes)
      const j = src.indexOf('"""', i + 3), raw = src.slice(i + 3, j);
      out.push({ k: 'str', s: JSON.stringify(raw), line }); line += raw.split('\n').length - 1; i = j + 3; continue;
    }
    if (c === '"') {
      let j = i + 1;
      while (src[j] !== '"') { if (src[j] === '\\') j++; if (src[j] === '\n') line++; j++; }
      out.push({ k: 'str', s: src.slice(i, j + 1), line }); i = j + 1; continue;
    }
    const op = OPS.find((o) => src.startsWith(o, i));
    if (!op) throw new Error('line ' + line + ': unexpected character ' + JSON.stringify(c));
    out.push({ k: 'op', s: op, line }); i += op.length;
  }
  out.push({ k: 'eof', s: '', line });
  return out;
}

// Returns { js, fns, globals, consts, tick, entry, reload }. js is a function body that takes the natives object N.
function translate(src) {
  const t = lex(src);
  let p = 0;
  const structs = new Set(), fns = [], globals = [], consts = [];
  const hooks = {};
  const peek = (n) => t[p + (n || 0)];
  const is = (s) => t[p].s === s && t[p].k !== 'str';
  const eat = (s) => { if (is(s)) { p++; return true; } return false; };
  const need = (s) => { if (!eat(s)) throw new Error('line ' + t[p].line + ': expected ' + s + ', found ' + JSON.stringify(t[p].s)); };
  const ident = () => { if (t[p].k !== 'id') throw new Error('line ' + t[p].line + ': expected a name, found ' + JSON.stringify(t[p].s)); return t[p++].s; };
  const V = (s) => '$' + s;       // no clash with JavaScript names

  function type() { const base = ident(); let arr = null; while (eat('[')) { arr = is(']') ? 'slice' : t[p++].s; need(']'); } return { base, arr }; }

  const PREC = { '||': 1, '&&': 2, '|': 3, '^': 4, '&': 5, '==': 6, '!=': 6, '<': 7, '>': 7, '<=': 7, '>=': 7, '<<': 8, '>>': 8, '+': 9, '-': 9, '*': 10, '/': 10, '%': 10 };
  function primary() {
    const k = t[p];
    if (k.k === 'num') { p++; return String(Number(k.s)); }
    if (k.k === 'str') { p++; return k.s; }
    if (eat('true')) return 'true';
    if (eat('false')) return 'false';
    if (eat('(')) { const e = expr(); need(')'); return '(' + e + ')'; }
    if (eat('[')) { const items = []; while (!is(']')) { items.push(expr()); if (!eat(',')) break; } need(']'); return '[' + items.join(', ') + ']'; }
    const name = ident();
    if (structs.has(name) && is('{')) {
      need('{'); const fs = [];
      while (!is('}')) { const f = ident(); need(':'); fs.push(f + ': ' + expr()); if (!eat(',')) break; }
      need('}'); return '({' + fs.join(', ') + '})';
    }
    return V(name);
  }
  function postfix() {
    let e = primary();
    for (;;) {
      if (eat('(')) { const a = []; while (!is(')')) { a.push(expr()); if (!eat(',')) break; } need(')'); e = e + '(' + a.join(', ') + ')'; }
      else if (eat('[')) { if (eat('..')) { need(']'); continue; } const x = expr(); need(']'); e = e + '[' + x + ']'; }
      else if (is('.') && peek(1).k === 'id') { p++; e = e + '.' + ident(); }
      else if (eat('as')) { const ty = type(); e = ty.base === 'u8' ? '((' + e + ') & 255)' : '(' + e + ')'; }
      else return e;
    }
  }
  function unary() {
    if (eat('-')) return '(-' + unary() + ')';
    if (eat('!')) return '(!' + unary() + ')';
    if (eat('~')) throw new Error('~ is not supported');
    return postfix();
  }
  function binary(min) {
    let l = unary();
    for (;;) {
      const op = t[p].k === 'op' ? t[p].s : '';
      const pr = PREC[op];
      if (!pr || pr < min) return l;
      p++;
      const r = binary(pr + 1);
      l = join(op, l, r);
    }
  }
  function join(op, l, r) {
    if (op === '/') return 'Math.trunc(' + l + ' / ' + r + ')';
    if (op === '==') return '(' + l + ' === ' + r + ')';
    if (op === '!=') return '(' + l + ' !== ' + r + ')';
    if (op === '<<') return '(' + l + ' * 2 ** ' + r + ')';
    if (op === '>>') return 'Math.floor(' + l + ' / 2 ** ' + r + ')';
    if (op === '&' || op === '|' || op === '^') return 'B' + (op === '&' ? 'and' : op === '|' ? 'or' : 'xor') + '(' + l + ', ' + r + ')';
    return '(' + l + ' ' + op + ' ' + r + ')';
  }
  function expr() {
    const c = binary(1);
    if (eat('?')) { const a = expr(); need(':'); const b = expr(); return '(' + c + ' ? ' + a + ' : ' + b + ')'; }
    return c;
  }
  function simple() {   // let, assignment or call, without the ;
    if (eat('let')) {
      eat('mut'); const n = ident(); let arr = null;
      if (eat(':')) arr = type().arr;
      need('='); const e = expr();
      return 'let ' + V(n) + ' = ' + (arr ? '(' + e + ').slice()' : e);
    }
    const l = postfix();
    for (const op of ['=', '+=', '-=', '*=', '/=', '%=', '&=', '|=']) {
      if (eat(op)) { const r = expr(); return op === '=' ? l + ' = ' + r : l + ' = ' + join(op[0], l, r); }
    }
    return l;
  }
  function block() { need('{'); let s = '{\n'; while (!is('}')) s += stmt(); need('}'); return s + '}\n'; }
  function stmt() {
    if (is('{')) return block();
    if (eat('if')) { need('('); const c = expr(); need(')'); let s = 'if (' + c + ') ' + block(); if (eat('else')) s += 'else ' + (is('if') ? stmt() : block()); return s; }
    if (eat('while')) { need('('); const c = expr(); need(')'); return 'while (' + c + ') ' + block(); }
    if (eat('for')) { need('('); const a = simple(); need(';'); const c = expr(); need(';'); const b = simple(); need(')'); return 'for (' + a + '; ' + c + '; ' + b + ') ' + block(); }
    if (eat('return')) { if (eat(';')) return 'return;\n'; const e = expr(); need(';'); return 'return ' + e + ';\n'; }
    if (eat('break')) { need(';'); return 'break;\n'; }
    if (eat('continue')) { need(';'); return 'continue;\n'; }
    const s = simple(); need(';'); return s + ';\n';
  }

  let body = '';
  while (t[p].k !== 'eof') {
    if (eat('import')) { p++; need(';'); continue; }
    if (eat('@')) { hooks[ident()] = true; if (is('(')) throw new Error('annotation arguments are not supported'); const names = Object.keys(hooks); hooks.pending = names[names.length - 1]; continue; }
    if (eat('struct')) { structs.add(ident()); need('{'); while (!is('}')) { ident(); need(':'); type(); if (!eat(';')) eat(','); } need('}'); continue; }
    if (is('const') || is('global')) {
      const kind = t[p++].s, n = ident(); need(':'); type(); need('='); const e = expr(); need(';');
      (kind === 'const' ? consts : globals).push(n);
      body += (kind === 'const' ? 'const ' : 'let ') + V(n) + ' = ' + e + ';\n'; continue;
    }
    if (eat('fn')) {
      const n = ident(); need('('); const a = [];
      while (!is(')')) { eat('mut'); const an = ident(); need(':'); type(); a.push(V(an)); if (!eat(',')) break; }
      need(')'); if (eat('->')) type();
      fns.push(n);
      if (hooks.pending) { hooks[hooks.pending] = n; delete hooks.pending; }
      body += 'function ' + V(n) + '(' + a.join(', ') + ') ' + block(); continue;
    }
    throw new Error('line ' + t[p].line + ': unexpected ' + JSON.stringify(t[p].s));
  }
  return { body, fns, globals, consts, hooks };
}

// Compile a cart once; makeCart instantiates it (fresh globals) as often as needed.
const cache = new Map();
function compile(src, nReads) {
  const T = translate(src);
  const known = new Set(T.fns.concat(T.globals, T.consts));
  const natives = new Set();
  for (const m of T.body.matchAll(/\$([A-Za-z0-9_]+)\(/g)) if (!known.has(m[1])) natives.add(m[1]);
  let pre = '"use strict";\nfunction Band(a, b) { return typeof a === "boolean" ? a && b : Number(BigInt(a) & BigInt(b)); }\n'
    + 'function Bor(a, b) { return typeof a === "boolean" ? a || b : Number(BigInt(a) | BigInt(b)); }\n'
    + 'function Bxor(a, b) { return Number(BigInt(a) ^ BigInt(b)); }\n';
  for (const n of natives) { pre += 'const $' + n + ' = N.' + n + ';\n'; }
  const ret = '\nreturn { get: (n) => eval("$" + n), set: (n, v) => { eval("$" + n + " = " + JSON.stringify(v)); }, call: (n, ...a) => eval("$" + n)(...a), has: (n) => eval("typeof $" + n) !== "undefined", '
    + 'tick: $' + T.hooks.on_tick + ', entry: $' + T.hooks.entry + ', reads: [' + Array.from({ length: nReads }, (_, i) => '$ejs_read' + i).join(', ') + '] };';
  return { make: new Function('N', pre + T.body + ret), natives: [...natives].sort() };
}

// Translate `src` and return a runnable cart: { tick(mask), saves, get(name), call(name, ...), rng }.
// `reads` maps a field name to an Ember expression (compiled in the cart's scope): cart.read() returns them as an array.
function makeCart(src, opts) {
  const o = Object.assign({ seed: 42, reads: [], patches: [], natives: {} }, opts);
  for (const [a, b] of o.patches) { if (!src.includes(a)) throw new Error('patch anchor missing: ' + a.slice(0, 80)); src = src.replace(a, () => b); }
  const readFns = o.reads.map((r, i) => 'fn ejs_read' + i + '() -> i64 { return ' + r + '; }').join('\n');
  const whole = src + '\n' + readFns;
  if (!cache.has(whole)) { if (cache.size > 8) cache.clear(); cache.set(whole, compile(whole, o.reads.length)); }
  const { make, natives } = cache.get(whole);
  const st = { rng: (o.seed >>> 0) || 0x12345678, now: 0, prev: 0, frame: 0, saves: new Int32Array(64) };
  const xs = () => { let x = st.rng; x ^= x << 13; x ^= x >>> 17; x ^= x << 5; st.rng = x >>> 0; return st.rng; };
  const zero = () => 0;
  const N = Object.assign({
    rnd: (n) => (n <= 0 ? 0 : xs() % n),
    seed: (s) => { st.rng = (s >>> 0) || 0x12345678; },
    frame: () => st.frame,
    btn: (b) => (st.now >> b & 1) === 1,
    btnp: (b) => (st.now >> b & 1) === 1 && (st.prev >> b & 1) === 0,
    save: (i, v) => { if (i >= 0 && i < 64) st.saves[i] = Math.max(-2147483648, Math.min(2147483647, v)); },
    load: (i) => (i >= 0 && i < 64 ? st.saves[i] : 0),
  }, o.natives);
  for (const n of natives) if (!N[n]) N[n] = zero;
  const C = make(N);
  C.entry();
  return {
    st, natives, get: C.get, set: C.set, call: C.call, has: C.has,
    tick(mask) { st.prev = st.now; st.now = mask & 255; st.frame++; C.tick(); },
    read() { const v = new Array(C.reads.length); for (let i = 0; i < v.length; i++) { const x = C.reads[i](); v[i] = x === true ? 1 : x === false ? 0 : x + 0; } return v; },
  };
}

module.exports = { lex, translate, makeCart };
