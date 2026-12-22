'use strict';
// Translates the plain integer Ember a console cart uses into JavaScript, so the balance simulator can play thousands of
// runs. Only what Ridge Run needs: i64/bool/u8 values (all below 2^53), fixed arrays, flat structs, for/while/if, `as`.
// sim.cjs --parity plays the same runs in the console module and here and compares every event.
function lex(src) {
  const re = /\s+|\/\/[^\n]*|r"""[\s\S]*?"""|"(?:[^"\\]|\\.)*"|\d+|[A-Za-z_]\w*|@\w+|->|\.\.|<<=|>>=|<<|>>|&&|\|\||[=!<>+\-*/%|&^]=|[-+*/%<>=!&|^~?:;,.(){}\[\]]/y;
  const out = [];
  re.lastIndex = 0;
  while (re.lastIndex < src.length) {
    const at = re.lastIndex, m = re.exec(src);
    if (!m) throw new Error('lex: ' + JSON.stringify(src.slice(at, at + 40)));
    if (/^\s|^\/\//.test(m[0])) continue;
    out.push(m[0].startsWith('r"') ? '""' : m[0]);   // a tune's text does not matter here
  }
  return out;
}
const BIN = [['||'], ['&&'], ['|'], ['^'], ['&'], ['==', '!='], ['<', '>', '<=', '>='], ['<<', '>>'], ['+', '-'], ['*', '/', '%']];
function toJs(src) {
  const t = lex(src);
  let p = 0;
  const structs = new Set(t.filter((x, i) => t[i - 1] === 'struct'));
  const eat = (x) => { if (t[p] !== x) throw new Error('expected ' + x + ', got ' + t.slice(p, p + 8).join(' ')); p++; };
  const type = () => { p++; if (t[p] === '[') { while (t[p] !== ']') p++; p++; } };
  const args = (close) => { const a = []; while (t[p] !== close) { a.push(expr()); if (t[p] === ',') p++; } eat(close); return a; };
  function prim() {
    const x = t[p++];
    if (x === '(') { const e = expr(); eat(')'); return '(' + e + ')'; }
    if (x === '[') return '[' + args(']').join(',') + ']';
    if (x === '-' || x === '!') return '(' + x + unary() + ')';
    if (structs.has(x) && t[p] === '{') {
      p++; const f = [];
      while (t[p] !== '}') { const k = t[p++]; eat(':'); f.push(k + ':' + expr()); if (t[p] === ',') p++; }
      p++; return '{' + f.join(',') + '}';
    }
    return x;
  }
  function post() {
    let e = prim();
    for (;;) {
      if (t[p] === '(') { p++; e += '(' + args(')').join(',') + ')'; }
      else if (t[p] === '[') { p++; if (t[p] === '..') { p++; eat(']'); } else { e += '[' + expr() + ']'; eat(']'); } }
      else if (t[p] === '.') { p++; e += '.' + t[p++]; }
      else if (t[p] === 'as') { p++; type(); }
      else return e;
    }
  }
  const unary = () => post();
  function bin(l) {
    if (l === BIN.length) return unary();
    let a = bin(l + 1);
    while (BIN[l].includes(t[p])) {
      const op = t[p++], b = bin(l + 1);
      a = op === '/' ? 'Math.trunc(' + a + '/' + b + ')' : '(' + a + (op === '==' ? '===' : op === '!=' ? '!==' : op) + b + ')';
    }
    return a;
  }
  function expr() {
    const c = bin(0);
    if (t[p] !== '?') return c;
    p++; const a = expr(); eat(':'); const b = expr();
    return '(' + c + '?' + a + ':' + b + ')';
  }
  function decl() {   // after let / const / global
    if (t[p] === 'mut') p++;
    const n = t[p++]; eat(':'); type(); eat('=');
    return 'let ' + n + '=' + expr();
  }
  function simple() {
    if (t[p] === 'let' || t[p] === 'const' || t[p] === 'global') { p++; return decl(); }
    const l = post(), op = t[p];
    if (op === '/=') { p++; return l + '=Math.trunc(' + l + '/' + expr() + ')'; }
    if (/^[-+*%|&^]?=$|^(<<|>>)=$/.test(op)) { p++; return l + op + expr(); }
    return l;
  }
  function block() { eat('{'); let s = '{'; while (t[p] !== '}') s += stmt(); p++; return s + '}\n'; }
  function stmt() {
    const x = t[p];
    if (x === '{') return block();
    if (x === 'if') { p++; eat('('); const c = expr(); eat(')'); let s = 'if(' + c + ')' + stmt(); if (t[p] === 'else') { p++; s += 'else ' + stmt(); } return s; }
    if (x === 'while') { p++; eat('('); const c = expr(); eat(')'); return 'while(' + c + ')' + stmt(); }
    if (x === 'for') { p++; eat('('); const a = simple(); eat(';'); const c = expr(); eat(';'); const b = simple(); eat(')'); return 'for(' + a + ';' + c + ';' + b + ')' + stmt(); }
    if (x === 'return') { p++; const e = t[p] === ';' ? '' : expr(); eat(';'); return 'return ' + e + ';'; }
    if (x === 'break' || x === 'continue') { p++; eat(';'); return x + ';'; }
    const s = simple(); eat(';'); return s + ';';
  }
  let out = '';
  while (p < t.length) {
    const x = t[p];
    if (x[0] === '@') { p++; continue; }
    if (x === 'struct') { while (t[p] !== '}') p++; p++; continue; }
    if (x === 'fn') {
      p++; const n = t[p++]; eat('('); const a = [];
      while (t[p] !== ')') { a.push(t[p++]); eat(':'); type(); if (t[p] === ',') p++; }
      p++; if (t[p] === '->') { p++; type(); }
      out += 'function ' + n + '(' + a.join(',') + ')' + block();
    } else out += stmt() + '\n';
  }
  return out;
}

// host natives that matter to the rules; everything else (drawing, sound, scoreboard) is a no-op returning 0
function build(src) {
  const js = toJs(src);
  const defined = new Set([...js.matchAll(/function (\w+)/g)].map((m) => m[1]));
  const called = new Set([...js.matchAll(/\b([A-Za-z_]\w*)\(/g)].map((m) => m[1]));
  const own = new Set(['if', 'for', 'while', 'function', 'return', 'trunc', 'rnd', 'seed', 'load', 'save', 'tracen', 'abs_i64', 'min_i64', 'max_i64', 'clamp_i64']);
  for (const n of called) if (/_i64$/.test(n) && !defined.has(n) && !own.has(n)) throw new Error('ember2js: no model of ' + n);
  const stubs = [...called].filter((n) => !defined.has(n) && !own.has(n)).map((n) => 'const ' + n + '=()=>0;').join('');
  return new Function(`'use strict';
    const SV = new Int32Array(64); let RNG = 1; let OUT = [];
    const load = (i) => SV[i]; const save = (i, v) => { SV[i] = v; }; const tracen = (v) => { OUT.push(v); };
    const abs_i64 = Math.abs, min_i64 = Math.min, max_i64 = Math.max, clamp_i64 = (v, a, b) => (v < a ? a : v > b ? b : v);
    const seed = (v) => { RNG = (v >>> 0) || 0x12345678; };
    const rnd = (n) => { if (n <= 0) return 0; let x = RNG; x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; RNG = x >>> 0; return RNG % n; };
    ${stubs}\n${js}
    return { saves: SV, boot, tick() { OUT = []; tick(); return OUT; } };`)();
}
module.exports = { toJs, build };
