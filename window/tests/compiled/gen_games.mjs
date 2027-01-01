// gen_games.mjs - random games for Ember Window, with everything that tools/fuzz/gen.py does not write: lists, maps, texts, bounded lists, enums with values, function
// values, defer, structures by value, views, the natives, @entry, @on_step and @on_draw with an input of its own for every step. The same seed gives the same game.
// randomGame(seed) -> { source, params, records }. A game may trap: that too must come out the same. What it cannot hold (try, throw, lambdas) only the interpreter has.
const INTS = { i8: [8, 1], i16: [16, 1], i32: [32, 1], i64: [64, 1], u8: [8, 0], u16: [16, 0], u32: [32, 0], u64: [64, 0] };
const INT = Object.keys(INTS), UNS = ['u8', 'u16', 'u32', 'u64'], FLT = ['f32', 'f64'], SCALAR = ['bool', ...INT, ...FLT];
const low = (t) => (INTS[t][1] ? -(1n << BigInt(INTS[t][0] - 1)) : 0n), high = (t) => (1n << BigInt(INTS[t][0] - INTS[t][1])) - 1n;
const KEYS = ['KEY_A', 'KEY_SPACE', 'KEY_LEFT', 'KEY_ESCAPE', 'KEY_W'], KEY_CODES = [4, 44, 80, 41, 26];

export function randomGame(seed, how = {}) {
  let s = (seed * 2654435761 + 12345) >>> 0;
  const bits = () => { s = (s + 0x6D2B79F5) >>> 0; let t = s; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return (t ^ (t >>> 14)) >>> 0; };
  const rnd = (n) => bits() % n, chance = (p) => bits() < p * 4294967296, pick = (l) => l[rnd(l.length)], many = (a, b) => a + rnd(b - a + 1);
  // what param(i) gives; most games have all eight that their indices reach
  const given = Array.from({ length: chance(0.85) ? 8 : rnd(8) }, () => (chance(0.3) ? pick([0n, -1n, 9223372036854775807n, -9223372036854775808n, 9007199254740993n, 4294967296n]) : BigInt(rnd(2000) - 1000)));
  let uid = 0; const fresh = (p) => p + (++uid), out = [];
  let lines = out, indent = 0, loops = 0, drawing = false, only = '', needs = '';      // only: the function being written; needs: a native in it that wants @on_step
  const emit = (t) => lines.push('  '.repeat(indent) + t);

  // ---- types: 'i64' ..., { k: 'struct' | 'enum' | 'cases', name, ... }, { k: 'arr' | 'few', of, n }, { k: 'view', of }
  const structs = [], enums = [], cases = [], funcs = [], roots = [];           // roots: the globals { path, t, mut }
  const T = (t) => (typeof t === 'string' ? t : t.k === 'arr' ? `${T(t.of)}[${t.n}]` : t.k === 'few' ? `${T(t.of)}[..${t.n}]` : t.k === 'view' ? `${T(t.of)}[]` : t.k === 'list' ? `${T(t.of)}[..]` : t.k === 'map' ? `map[${T(t.key)}]${T(t.val)}` : t.k === 'text' ? 'u8[]!' : t.k === 'fn' ? `fn(${t.params.map(T).join(', ')}) -> ${T(t.ret)}` : t.name);
  const same = (a, b) => T(a) === T(b), isInt = (t) => typeof t === 'string' && INTS[t] !== undefined, isFlt = (t) => t === 'f32' || t === 'f64', isScalar = (t) => typeof t === 'string';
  const hasText = (t) => typeof t !== 'string' && (t.k === 'view' || (t.k === 'struct' && t.fields.some((f) => hasText(f.t))) || ((t.k === 'arr' || t.k === 'few') && hasText(t.of)) || (t.k === 'cases' && t.vars.some((v) => v.fields.some((f) => hasText(f.t)))));
  const plain = (t) => typeof t === 'string' || t.k === 'enum';                 // may be a key, may be compared
  function anyType(d, texts = false) {
    const k = rnd(20);
    if (d <= 0 || k < 11) return pick(SCALAR);
    if (k < 13 && structs.length) { const t = pick(structs); return hasText(t) && !texts ? 'i64' : t; }
    if (k < 14 && enums.length) return pick(enums);
    if (k < 16) { const of = anyType(d - 1); return { k: 'arr', of, n: many(1, 6) }; }
    if (k < 18) { const of = anyType(d - 1); return { k: 'few', of, n: many(1, 7) }; }
    if (k < 19 && cases.length) { const t = pick(cases); return hasText(t) && !texts ? 'u8' : t; }
    return pick(SCALAR);
  }

  // ---- numbers written down
  function lit(t) {
    if (t === 'bool') return pick(['true', 'false']);
    if (isInt(t)) {
      const a = low(t), b = high(t), k = rnd(10); let v = BigInt(many(-20, 100));
      if (k < 3) v = pick([a, b, a + 1n, b - 1n, 0n, -1n]); else if (k < 4) v = (BigInt(bits()) << 32n | BigInt(bits())) & b; else if (k < 6) v = pick([0n, 1n, 2n, 3n, 7n, 10n, 64n]);
      if (v < a) v = -v > b ? 0n : -v; if (v > b) v = b;
      if (t === 'u64' && v > 9223372036854775807n) return `(0x${v.toString(16)} as u64)`;
      if (v === -9223372036854775808n) return '(-9223372036854775807 - 1)';
      return t === 'i64' ? (v < 0n ? `(${v})` : `${v}`) : `(${v} as ${t})`;
    }
    const f = t === 'f32' ? 'f' : '';
    const v = pick(['0.0', '1.0', '0.5', '-0.0', '-0.5', '2.5', '3.14159', '1.0e10', '-1.0e10', '255.9', '-128.9', '65536.5', '0.1', '1.5', '-1.5', `${(rnd(20000) / 100 - 100).toFixed(2)}`, ...(f ? ['1.0e30', '1.0e-30', '1.0e-40'] : ['1.0e300', '1.0e-300', '5.0e-324', '9.3e18', '1.9e19'])]) + f;
    if (chance(0.1)) return pick([`(0.0${f} / 0.0${f})`, `(-(0.0${f} / 0.0${f}))`, `(1.0${f} / 0.0${f})`, `(-1.0${f} / 0.0${f})`]);
    return v.startsWith('-') ? `(${v})` : v;
  }
  const TEXTS = ['""', '"a"', '"LANTERN"', '"ROPE"', '"a text longer than sixteen letters, to be sure"', '"tab\\t\\x00\\xff"', '"ROPE2"'];

  // ---- places: every path of type t that can be read here. env: [{ path, t, mut }]
  let env = [];
  const zero = (t) => (t === 'bool' ? 'false' : isInt(t) ? `(0 as ${t})` : t === 'f32' ? '0.0f' : '0.0');
  function index(n, d) {                                                        // mostly inside
    const k = rnd(20);
    if (k < 9) return `${rnd(n)}`;
    if (k < 19) { const u = pick(UNS); return `(${expr(u, d - 1)} % (${n} as ${u}))`; }
    return `((sum ^ ${rnd(99)}) & ${chance(0.5) ? 1 : 7})`;
  }
  function paths(want, writing, d) {
    const found = [];
    const walk = (p, t, mut, depth, own) => {
      if ((!writing || mut) && want(t)) found.push({ path: p, t, own });
      if (depth > 3 || typeof t === 'string') return;
      if (t.k === 'struct') for (const f of t.fields) walk(`${p}.${f.name}`, f.t, mut, depth + 1, own);
      if (t.k === 'arr') walk(`${p}[${index(t.n, d)}]`, t.of, mut, depth + 1, own);
      if (t.k === 'view') walk(`${p}[${index(t.least || 3, d)}]`, t.of, true, depth + 1, own);          // (a view of a variable that does not change may be written through)
    };
    for (const v of roots) walk(v.path, v.t, v.mut, 0, false);
    for (const v of env) walk(v.path, v.t, v.mut, 0, true);
    return found;
  }

  // ---- expressions
  let deep = 0, quiet = 0;                                                       // quiet: no call of a function here
  const still = (make) => { quiet++; try { return make(); } finally { quiet--; } };
  function expr(t, d) {
    if (++deep > 200) d = 0;
    try { return typeof t === 'string' ? scalar(t, d) : whole(t, d); } finally { deep--; }
  }
  function leaf(t, d) {
    const p = d > -2 && chance(0.75) ? paths((x) => same(x, t), false, d - 1) : [];
    return p.length ? pick(p).path : lit(t);
  }
  function scalar(t, d) {
    if (d <= 0 || chance(0.15)) return leaf(t, d);
    const k = rnd(100), e = (x = t) => expr(x, d - 1);
    if (k < 8) return `(${e('bool')} ? ${e()} : ${e()})`;
    if (k < 18) { const c = call((f) => same(f.ret, t), d); if (c) return c; }
    if (k < 24) { const g = guarded(t, d); if (g) return g; }
    if (t === 'bool') {
      if (k < 60) { const c = pick([...INT, ...FLT, ...FLT]); return `(${e(c)} ${pick(['==', '!=', '<', '<=', '>', '>='])} ${e(c)})`; }
      if (k < 66 && enums.length) { const c = pick(enums); return `(${e(c)} ${pick(['==', '!='])} ${e(c)})`; }
      if (k < 72) return `(${textValue(d)} ${pick(['==', '!='])} ${textValue(d)})`;
      if (k < 78) { const m = pickRoot('map'); if (m) return `has(${m.path}, ${keyOf(m, d)})`; }
      if (k < 90) return `(${e()} ${pick(['&&', '||'])} ${e()})`;
      return `(!${e()})`;
    }
    if (isInt(t)) {
      if (k < 44) return `(${e()} ${pick(['+', '-', '*', '+', '-'])} ${e()})`;
      if (k < 52) return `(${e()} ${pick(['&', '|', '^'])} ${e()})`;
      if (k < 60) return `(${e()} ${pick(['/', '%'])} ${chance(0.93) ? `(${e()} | ${t === 'i64' ? '1' : `(1 as ${t})`})` : e()})`;
      if (k < 68) { const u = pick(UNS); return `((${e()} as ${t}) ${pick(['<<', '>>'])} ${chance(0.5) ? `(${rnd(INTS[t][0])} as ${u})` : e(u)})`; }
      if (k < 73) return `(${pick(['-', '~'])}(${e()}))`;
      if (k < 88) return `(${e(pick([...INT, ...FLT]))} as ${t})`;
      if (t === 'i64') return whatever(d);
      if (t === 'u64') return chance(0.5) ? `f64_bits(${e('f64')})` : `f32_bits(${e('f32')})`;
      return e();
    }
    if (k < 50) return `(${e()} ${pick(['+', '-', '*', '/', '%'])} ${e()})`;
    if (k < 55) return `(-(${e()}))`;
    if (k < 70) return `(${e(pick([...INT, 'f32', 'f64']))} as ${t})`;
    if (t === 'f64') {
      const n = pick(['sqrt_f64', 'sin_f64', 'cos_f64', 'tan_f64', 'asin_f64', 'acos_f64', 'atan_f64', 'exp_f64', 'log_f64', 'log2_f64', 'log10_f64', 'floor_f64', 'ceil_f64', 'round_f64', 'trunc_f64', 'abs_f64', 'atan2_f64/2', 'pow_f64/2', 'hypot_f64/2', 'fmod_f64/2', 'min_f64/2', 'max_f64/2', 'clamp_f64/3', 'lerp_f64/3', 'f64_from_bits/u']);
      return native(n, t, d);
    }
    return native(pick(['sqrt', 'sin', 'cos', 'tan', 'atan', 'exp', 'log', 'floor', 'ceil', 'abs', 'round', 'atan2/2', 'pow/2', 'fmod/2', 'min_f32/2', 'max_f32/2', 'clamp_f32/3', 'lerp_f32/3', 'f32_from_bits/u']), t, d);
  }
  function native(n, t, d) {
    const [name, args] = n.split('/');
    return args === 'u' ? `${name}(${expr('u64', d - 1)})` : `${name}(${Array.from({ length: Number(args || 1) }, () => expr(t, d - 1)).join(', ')})`;
  }
  // a whole number out of the engine
  function whatever(d) {
    const k = rnd(drawing || (only === '@' && chance(0.97)) ? 13 : 24), l = pickRoot('list'), m = pickRoot('map'), f = paths((t) => t.k === 'few', false, d - 1);
    if (k < 3) return native(pick(['abs_i64', 'sign_i64', 'min_i64/2', 'max_i64/2', 'clamp_i64/3']), 'i64', d);
    if (k < 5) return chance(0.2) ? 'params()' : `param(${chance(0.04) ? expr('i64', d - 1) : `(${expr('i64', d - 1)}) & 7`})`;
    if (k < 6) return `rnd(${expr('i64', d - 1)})`;
    if (k < 7) return 'step()';
    if (k < 9 && l) return `len(${l.path})`;
    if (k < 10 && m) return `len(${m.path})`;
    if (k < 11 && f.length) return `len(${pick(f).path})`;
    if (k < 13) return `len(${textValue(d)})`;
    needs = 'step';
    if (k < 15) return `${pick(['mouse_x', 'mouse_y', 'wheel'])}()`;
    if (k < 17) return `(${pick(['key', 'keyp', 'keyr'])}(${pick(KEYS)}) ? 1 : 0)`;
    if (k < 19) return `(${pick(['mouse', 'mousep', 'mouser'])}(${rnd(6)}) ? 1 : ${rnd(9)})`;
    if (k < 20) return `(${pick(['mouse_in', 'focused'])}() ? 1 : 0)`;
    return expr('i64', d - 1);
  }
  // an element of a list or map, or a number when it is not there; now and then without asking first
  function guarded(t, d) {
    const l = roots.filter((r) => r.t.k === 'list' && same(r.t.of, t)), m = roots.filter((r) => r.t.k === 'map' && same(r.t.val, t));
    if (m.length && chance(0.5)) { const x = pick(m), k = fresh('k'); ahead.push(`let ${k}: ${x.t.key === 'string' ? 'u8[]' : T(x.t.key)} = ${still(() => keyOf(x, d))};`); return chance(0.05) ? `${x.path}[${k}]` : `get(${x.path}, ${k}, ${expr(t, d - 1)})`; }
    if (l.length) { const x = pick(l); return chance(0.05) ? `${x.path}[${still(() => expr('u8', 0))}]` : `(len(${x.path}) > 0 ? ${x.path}[abs_i64(${still(() => expr('i32', Math.min(d - 1, 1)))} as i64) % len(${x.path})] : ${lit(t)})`; }
    return null;
  }
  const pickRoot = (k, want = () => true) => { const l = roots.filter((r) => r.t.k === k && want(r.t)); return l.length ? pick(l) : null; };
  const keyOf = (m, d) => (m.t.key === 'string' ? textValue(d) : expr(m.t.key, Math.min(d - 1, 1)));
  // a text: a literal, a word out of the bytes, a list of letters, the text of a map
  function textValue(d) {
    const k = rnd(12), own = env.filter((v) => v.t.k === 'view' && v.t.of === 'u8');
    if (k < 4) return pick(TEXTS);
    if (k < 6) return `word(${expr('i64', d - 1)})`;
    if (k < 8 && own.length) return pick(own).path;
    if (k < 9) return 'buf[..]';
    if (k < 11) { const m = pickRoot('map', (t) => t.val === 'string'); if (m) return `get(${m.path}, ${m.t.key === 'string' ? pick(TEXTS) : isScalar(m.t.key) ? lit(m.t.key) : zeroKey(m.t.key)}, ${pick(TEXTS)})`; }
    return pick(TEXTS);
  }
  // a structure, an array, an enum
  function whole(t, d) {
    const p = chance(d <= 0 ? 0.8 : 0.45) ? paths((x) => same(x, t), false, 0) : [];
    if (p.length) return pick(p).path;
    if (d > 0 && chance(0.25)) { const c = call((f) => same(f.ret, t), d); if (c) return c; }
    if (t.k === 'enum') return chance(0.9) ? `${t.name}::${pick(t.vars).name}` : `((${expr('u8', d - 1)} % (${t.vars.length} as u8)) as i64 as ${t.name})`;
    if (t.k === 'struct') return `${t.name} { ${t.fields.map((f) => `${f.name}: ${expr(f.t, d - 1)}`).join(', ')} }`;
    if (t.k === 'cases') { const v = pick(t.vars); return v.fields.length ? `${t.name}::${v.name} { ${v.fields.map((f) => `${f.name}: ${expr(f.t, d - 1)}`).join(', ')} }` : `${t.name}::${v.name}`; }
    if (t.k === 'view') return t.of === 'u8' ? pick(TEXTS.slice(1)) : view(t.of) || `none_${t.of}[..]`;
    // an array or bounded list is written out before the statement, as a variable of its own
    if (t.k === 'arr' && chance(0.3)) { const c = call((f) => same(f.ret, t), 1, true); if (c) { const w = fresh('w'); ahead.push(`let mut ${w}: ${T(t)} = ${c};`); return w; } }
    const n = fresh('w'), l = Array.from({ length: t.k === 'arr' ? t.n : many(0, t.n) }, () => expr(t.of, Math.min(d - 1, 1)));
    ahead.push(`let mut ${n}: ${T(t)} = [${l.join(', ')}];`);
    return n;
  }
  let ahead = [];
  const say = (t) => { const a = ahead; ahead = []; for (const x of a) emit(x); emit(t); };
  /** Text made by `make`, with what must stand before it. */
  const stmt = (make) => { ahead = []; const t = make(); say(t); };

  function view(of) {                                                          // a view of numbers of this kind: all of an array or a part
    const l = paths((t) => (t.k === 'arr' || t.k === 'few') && same(t.of, of), false, 0).filter((x) => !/\[.*\]\[/.test(x.path)), g = pickRoot('list', (t) => same(t.of, of));
    if (g && chance(0.3)) return `${g.path}[..]`;
    if (!l.length) return null;
    const x = pick(l), n = x.t.n;
    if (x.t.k === 'few' || chance(0.4)) return `${x.path}[..]`;
    if (chance(0.06)) return `${x.path}[${expr('u8', 0)}..${expr('u8', 0)}]`;
    const a = rnd(n), b = many(a, n); return pick([`${x.path}[${a}..${b}]`, `${x.path}[${a}..]`, `${x.path}[..${b}]`]);
  }
  function call(want, d, arrays = false) {
    const l = funcs.filter((f) => want(f) && (only !== '@' || !f.step || chance(0.02)) && (arrays || f.ret.k !== 'arr') && !(drawing && f.shut));
    if (!l.length || loops > 1 || quiet) return null;
    const f = pick(l), args = f.params.map((p) => argument(p.t, d));
    if (args.includes(null)) return null;
    if (f.step) needs = 'step';
    if (f.recursive) args[0] = chance(0.04) ? expr('i64', 0) : `${rnd(chance(0.1) ? 600 : 30)}`;
    if (f.handle && chance(0.5) && !f.params.some((p) => hasText(p.t))) { const n = fresh('hn'); ahead.push(`let ${n} = ${f.handle};`); return `${n}(${args.join(', ')})`; }
    return `${f.name}(${args.join(', ')})`;
  }
  function argument(t, d) {
    if (t.k === 'view') return t.of === 'u8' && chance(0.6) ? textValue(d) : view(t.of);
    if (t.k === 'list' || t.k === 'map') { const r = roots.filter((x) => same(x.t, t)); return r.length ? pick(r).path : null; }
    if (t.k === 'fn') { const f = funcs.filter((x) => same(sig(x), t)); return f.length ? `&${pick(f).name}` : null; }
    return expr(t, Math.min(d - 1, 2));
  }
  const sig = (f) => ({ k: 'fn', params: f.params.map((p) => p.t), ret: f.ret });

  // ---- statements
  let ended = false;
  const block = (n, ret) => { const before = env; env = [...env]; indent++; ended = false; for (let i = 0; i < n && !ended; i++) statement(ret); ended = false; indent--; env = before; };
  function statement(ret) {
    const k = rnd(100), nest = indent < 6;
    if (k < 14) {                                                              // a variable
      const t = anyType(2, true), n = fresh('v'), mut = chance(0.7);
      if (t.k === 'arr' && chance(0.3)) { emit(`let mut ${n}: ${T(t)};`); env.push({ path: n, t, mut: true }); return; }
      stmt(() => (typeof t !== 'string' && (t.k === 'arr') && chance(0.5) && plain(t.of) ? `let ${mut ? 'mut ' : ''}${n}: ${T(t)} = [${expr(t.of, 1)}; ${t.n}];` : `let ${mut ? 'mut ' : ''}${n}: ${T(t)} = ${expr(t, 2)};`));
      env.push({ path: n, t, mut });
      return;
    }
    if (k < 40) return assign();
    if (k < 50 && nest) {
      stmt(() => `if (${expr('bool', 2)}) {`); block(many(1, 3), ret);
      if (chance(0.5)) { emit('} else {'); block(many(1, 2), ret); }
      return emit('}');
    }
    if (k < 60 && nest && loops < 2) return loop(ret);
    if (k < 66 && nest) return choose(ret);
    if (k < 76) return lists();
    if (k < 84) return maps();
    if (k < 88) return views(ret);
    if (k < 90) return stmt(() => { const c = call((f) => typeof f.ret === 'string', 2); return c ? `${c};` : 'sum += 1;'; });
    if (k < 91 && chance(how.defer || 0.02)) return stmt(() => `defer note(${expr('i64', 1)});`);
    if (k < 92 && ret !== undefined && indent > 1) { if (chance(0.7)) return emit('sum += 1;'); stmt(() => (ret === 'void' ? 'return;' : `return ${expr(ret, 1)};`)); ended = true; return; }
    if (k < 93) return stmt(() => (chance(0.1) ? `assert(${expr('bool', 2)}, "a number of ${uid}");` : 'assert(sum == sum);'));
    return stmt(() => effect());
  }
  function effect() {
    if (drawing) return pick([() => `num(${expr('i64', 1)});`, () => `text(${textValue(1)});`, () => `rect(${expr('i64', 1)}, ${expr('i64', 1)}, ${expr('i16', 1)} as i64, 9);`, () => `color(${rnd(1 << 30)});`, () => `spr(1, ${expr('i64', 1)}, alpha(), view_w() & 3);`, () => `circ(${expr('i32', 1)} as i64, 3, 4);`, () => `cls(${rnd(1 << 30)});`])();
    if (only !== '@' && chance(0.4)) needs = 'step'; else if (chance(0.97)) return pick([() => `trace(${textValue(2)});`, () => `tracen(${expr('i64', 2)});`])();
    return pick([() => `result(${rnd(16)}, ${expr('i64', 2)} % 1000000007);`, () => `trace(${textValue(2)});`, () => `tracen(${expr('i64', 2)});`, () => `beep(200 + (${expr('u8', 1)} as i64), 10);`, () => `voice(${rnd(5)}, ${rnd(16)});`,
      () => `if (${expr('bool', 2)} && step() > 9) { finish(${expr('u16', 1)} as i64); }`, () => (chance(0.05) ? `result(${expr('i64', 1)}, 1);` : 'sum += 2;'), () => `music_volume(${rnd(16)});`])();
  }
  function assign() {
    const l = paths(() => true, true, 1).filter((x) => x.t.k !== 'view' && x.t.k !== 'list' && x.t.k !== 'map' && x.t.k !== 'fn'); if (!l.length) return emit('sum += 3;');
    const x = pick(l), t = x.t;
    if (!x.own && hasText(t)) return emit('sum += 4;');
    if (isInt(t) && chance(0.35)) return stmt(() => (chance(0.3) ? pick([`${x.path}++;`, `${x.path}--;`, `++${x.path};`]) : chance(0.3) ? `${x.path} ${pick(['/=', '%='])} (${expr(t, 1)} | ${t === 'i64' ? 1 : `(1 as ${t})`});` : `${x.path} ${pick(['+=', '-=', '*='])} ${expr(t, 2)};`));
    if (isFlt(t) && chance(0.35)) return stmt(() => `${x.path} ${pick(['+=', '-=', '*=', '/='])} ${expr(t, 2)};`);
    if (t.k === 'few' && chance(0.7)) return few(x);
    stmt(() => `${x.path} = ${expr(t, 3)};`);
  }
  function few(x) {
    const p = x.path, t = x.t;
    if (/\(/.test(p)) return emit('sum += 5;');                                // (its place is worked out more than once)
    stmt(() => pick([() => `if (len(${p}) < cap(${p})) { push(${p}, ${expr(t.of, 1)}); }`, () => `if (len(${p}) < cap(${p})) { push(${p}, ${expr(t.of, 1)}); }`, () => `if (len(${p}) > 0) { remove(${p}, 0); }`, () => `if (len(${p}) > 1) { remove_swap(${p}, 1); }`, () => `resize(${p}, ${rnd(t.n + 1)});`,
      () => `clear(${p});`, () => `if (len(${p}) > 0) { let z = pop(${p}); sum += len(${p}); }`, () => `if (len(${p}) > 0) { ${p}[len(${p}) - 1] = ${expr(t.of, 1)}; }`, () => (chance(0.1) ? `push(${p}, ${expr(t.of, 1)});` : 'sum ^= 1;')])());
  }
  function loop(ret) {
    loops++;
    const v = fresh('ix'), k = rnd(7), n = many(1, 7), before = env; env = [...env];
    const more = () => { if (chance(0.25)) { indent++; stmt(() => `if (${expr('bool', 1)}) { ${pick(['break;', 'continue;'])} }`); indent--; } };
    if (k < 2) { const t = pick(['i64', 'i32', 'u8', 'u64', 'i16']); emit(`for (let mut ${v}: ${t} = ${lit0(t, 0)}; ${v} < ${lit0(t, n)}; ${v} += ${lit0(t, many(1, 2))}) {`); env.push({ path: v, t, mut: false }); more(); block(many(1, 3), ret); emit('}'); }
    else if (k < 3) { stmt(() => `for (${v} in ${rnd(4)}..${n}) {`); env.push({ path: v, t: 'i64', mut: false }); more(); block(many(1, 3), ret); emit('}'); }
    else if (k < 4) { emit(`let mut ${v}: i64 = 0;`); stmt(() => `while (${v} < ${n} && ${expr('bool', 1)}) {`); emit(`  ${v} += 1;`); block(many(1, 2), ret); emit('}'); }
    else if (k < 5) { emit(`let mut ${v}: i64 = 0;`); emit('do {'); emit(`  ${v} += 1;`); block(many(1, 2), ret); emit(`} while (${v} < ${n});`); }
    else {
      const l = [...roots, ...env].filter((x) => ['arr', 'few', 'view', 'list', 'map'].includes(x.t.k));
      if (!l.length) emit('sum += 1;');
      else {
        const x = pick(l), i = fresh('ix'), two = x.t.k === 'map' ? chance(0.6) : x.t.k !== 'view' && chance(0.4), kt = x.t.k === 'map' ? x.t.key : 'i64', of = x.t.k === 'map' ? x.t.val : x.t.of, txt = { k: 'view', of: 'u8', least: 1 };
        emit(x.t.k === 'map' ? (two ? `for (${i}, ${v} in ${x.path}) {` : `for (${i} in ${x.path}) {`) : two ? `for (${i}, ${v} in ${x.path}) {` : `for (${v} in ${x.path}) {`);
        if (two || x.t.k === 'map') env.push(kt === 'string' ? { path: i, t: { ...txt, k: 'text' }, mut: false } : { path: i, t: kt, mut: false });
        if (two || x.t.k !== 'map') env.push(of === 'string' ? { path: v, t: { ...txt, k: 'text' }, mut: false } : { path: v, t: of, mut: false });
        if (kt === 'string' && x.t.k === 'map') emit(`  h = mix(h, ${i});`);
        if (of === 'string' && two) emit(`  h = mix(h, ${v});`);
        more(); block(many(1, 3), ret); emit('}');
      }
    }
    env = before; loops--;
  }
  const lit0 = (t, v) => (t === 'i64' ? `${v}` : `(${v} as ${t})`);
  function choose(ret) {
    const k = rnd(4);
    if (k === 0) {
      const t = pick(['i64', 'u8', 'i32']); stmt(() => `match (${expr(t, 2)}) {`); indent++;
      emit(`${rnd(3)} | ${many(4, 6)} => {`); block(many(1, 2), ret); emit('},'); emit(`${many(10, 20)}..=${many(30, 90)} if sum > ${rnd(99)} => {`); block(1, ret); emit('},'); emit('_ => {'); block(1, ret); emit('}'); indent--; return emit('}');
    }
    if (k === 1) {
      const t = pick(['i64', 'i16', 'u32']); stmt(() => `switch (${expr(t, 1)} % ${lit0(t, 9)}) {`); indent++;
      for (const c of ['0', '1 | 3', '5..=7']) { emit(`case ${c}: {`); block(1, undefined); emit('  break;'); emit('}'); } emit('default: {'); block(1, undefined); emit('  break;'); emit('}'); indent--; return emit('}');
    }
    if (k === 2 && enums.length) { const t = pick(enums); stmt(() => `match (${expr(t, 1)}) {`); indent++; for (const v of t.vars) { emit(`${t.name}::${v.name} => {`); block(1, ret); emit('},'); } indent--; return emit('}'); }
    if (!cases.length) return emit('sum += 1;');
    const t = pick(cases), n = fresh('c'); stmt(() => `let ${n}: ${t.name} = ${expr(t, 2)};`); emit(`match (${n}) {`); indent++;
    for (const v of t.vars) { const before = env; env = [...env, ...v.fields.map((f) => ({ path: f.name, t: f.t, mut: false }))]; emit(v.fields.length ? `${t.name}::${v.name} { ${v.fields.map((f) => f.name).join(', ')} } => {` : `${t.name}::${v.name} => {`); block(many(1, 2), ret); emit('},'); env = before; }
    indent--; emit('}');
  }
  function lists() {
    const x = pickRoot('list'); if (!x) return emit('sum += 1;');
    const p = x.path, t = x.t.of, at = () => `abs_i64(${still(() => expr('i32', 1))} as i64) % len(${p})`;
    if (drawing && chance(0.97)) return stmt(() => { const v = fresh('v'); return `if (len(${p}) > 0) { let ${v}: ${T(t)} = ${expr(t, 1)}; ${p}[${at()}] = ${v}; }`; });
    stmt(() => pick([() => `if (len(${p}) < 60) { push(${p}, ${expr(t, 2)}); }`, () => `if (len(${p}) < 60) { push(${p}, ${expr(t, 2)}); }`, () => `if (len(${p}) < 60) { insert(${p}, abs_i64(${expr('i32', 1)} as i64) % (len(${p}) + 1), ${expr(t, 1)}); }`,
      () => `if (len(${p}) > 0) { remove(${p}, ${at()}); }`, () => `if (len(${p}) > 0) { remove_swap(${p}, ${at()}); }`, () => { const v = fresh('v'); return `if (len(${p}) > 0) { let ${v}: ${T(t)} = ${expr(t, 1)}; ${p}[${at()}] = ${v}; }`; },
      () => { const v = fresh('v'); return `if (len(${p}) > 0) { let ${v} = pop(${p}); ${same(t, 'i64') ? `sum += ${v};` : 'sum += 1;'} }`; }, () => `resize(${p}, ${rnd(40)});`, () => `reserve(${p}, ${rnd(300)});`, () => (chance(0.3) ? `clear(${p});` : 'sum += 7;'),
      () => { const y = pickRoot('list', (q) => same(q, x.t)); return `${p} = ${y.path};`; }, () => { const m = pickRoot('map', (q) => same(q.val, t) || same(q.key, t)); return m ? `${p} = ${same(m.t.val, t) ? 'values' : 'keys'}(${m.path});` : 'sum += 8;'; },
      () => (chance(0.1) ? pick([`let ${fresh('v')} = pop(${p});`, `remove(${p}, ${rnd(9)});`, `insert(${p}, ${rnd(20)}, ${expr(t, 1)});`]) : 'sum += 9;'), () => (isInt(t) ? `if (len(${p}) > 2) { ${p}[${rnd(3)}] += ${lit(t)}; }` : 'sum += 6;')])());
  }
  function maps() {
    const x = pickRoot('map'); if (!x) return emit('sum += 1;');
    const p = x.path, t = x.t.val, value = () => (t === 'string' ? textValue(1) : expr(t, 1));
    if (drawing && chance(0.97)) { if (x.t.key === 'string' || t === 'string') return emit('sum += 1;'); const k = fresh('k'); return stmt(() => { const v = fresh('v'); return `let ${k}: ${T(x.t.key)} = ${keyOf(x, 1)}; if (has(${p}, ${k})) { let ${v}: ${T(t)} = ${value()}; ${p}[${k}] = ${v}; }`; }); }
    stmt(() => pick([() => `if (len(${p}) < 50) { ${p}[${keyOf(x, 2)}] = ${value()}; }`, () => `if (len(${p}) < 50) { ${p}[${keyOf(x, 2)}] = ${value()}; }`, () => `${p}[${keyOf(x, 0)}] = ${value()};`, () => `remove(${p}, ${keyOf(x, 1)});`,
      () => (chance(0.2) ? `clear(${p});` : 'sum += 7;'), () => { const y = pickRoot('map', (q) => same(q.key, x.t.key) && same(q.val, t)); return `${p} = ${y.path};`; }, () => (isInt(t) && plain(x.t.key) && x.t.key !== 'string' ? `if (has(${p}, ${zeroKey(x.t.key)})) { ${p}[${zeroKey(x.t.key)}] += ${lit(t)}; }` : 'sum += 5;')])());
  }
  const zeroKey = (t) => (typeof t === 'string' ? zero(t) : `${t.name}::${t.vars[0].name}`);
  function views(ret) {
    const of = pick(SCALAR), n = fresh('s'), v = view(of);
    if (v === null) { const t = `s${uid}`; stmt(() => `let ${t}: u8[] = ${pick(TEXTS.slice(1))};`); env.push({ path: t, t: { k: 'view', of: 'u8', least: 1 }, mut: true }); return; }
    stmt(() => `let ${n}: ${of}[] = ${v};`); env.push({ path: n, t: { k: 'view', of, least: 1 }, mut: true });
    if (chance(0.5)) stmt(() => `if (len(${n}) > 0) { ${n}[${expr('u8', 1)} as i64 % len(${n})] = ${expr(of, 2)}; }`);
  }

  const noFew = (t) => (typeof t !== 'string' && t.k === 'few' ? 'i32' : t);

  // ---- the game
  for (let i = 0, n = many(1, 2); i < n; i++) { const base = pick(['u8', 'i8', 'i32', 'u16', 'i64']), name = `E${i}`, vars = Array.from({ length: many(2, 5) }, (_, j) => ({ name: `V${j}` })); enums.push({ k: 'enum', name, vars }); out.push(`enum ${name} : ${base} { ${vars.map((v, j) => `${v.name} = ${j}`).join(', ')} }`); }
  for (let i = 0, n = many(2, 4); i < n; i++) { const fields = Array.from({ length: many(1, 6) }, (_, j) => ({ name: `f${j}`, t: i === 1 && j === 0 ? { k: 'view', of: 'u8', least: 1 } : anyType(2, chance(0.3)) })); const t = { k: 'struct', name: `S${i}`, fields }; out.push(`struct S${i} { ${fields.map((f) => `${f.name}: ${T(f.t)};`).join(' ')} }`); structs.push(t); }
  for (let i = 0, n = many(1, 2); i < n; i++) { const vars = Array.from({ length: many(2, 4) }, (_, j) => ({ name: `C${j}`, fields: Array.from({ length: rnd(4) }, (_, q) => ({ name: `p${i}${j}${q}`, t: chance(0.15) ? { k: 'view', of: 'u8', least: 1 } : anyType(1, true) })) })); vars[0].fields = vars[0].fields.filter((f) => !hasText(f.t)); vars[1].fields.push({ name: `q${i}`, t: pick(SCALAR) }); cases.push({ k: 'cases', name: `M${i}`, vars }); out.push(`enum M${i} { ${vars.map((v) => (v.fields.length ? `${v.name} { ${v.fields.map((f) => `${f.name}: ${T(f.t)}`).join(', ')} }` : v.name)).join(', ')} }`); }
  out.push('global sum: i64 = 1;', 'global h: u64 = 0xcbf29ce484222325;', 'global buf: u8[..40];', 'global letters: u8[40] = [76, 65, 78, 84, 69, 82, 78, 82, 79, 80, 69, 65, 0, 66, 69, 77, 66, 69, 82, 32, 87, 73, 78, 68, 79, 87, 32, 73, 83, 32, 76, 79, 78, 71, 69, 82, 32, 84, 255, 254];');
  roots.push({ path: 'sum', t: 'i64', mut: true }, { path: 'letters', t: { k: 'arr', of: 'u8', n: 40 }, mut: true });
  const global = (t, init = '') => { const n = fresh('g'); out.push(`global ${n}: ${T(t)}${init};`); roots.push({ path: n, t, mut: true }); };
  for (const t of [...SCALAR, ...SCALAR]) if (chance(0.5)) global(t, chance(0.5) ? ` = ${lit(t).replace(/^\((-?\S+) as \w+\)$/, '$1')}` : '');
  for (const t of SCALAR) if (chance(0.5)) global({ k: chance(0.7) ? 'arr' : 'few', of: t, n: many(1, 9) });
  for (let i = many(2, 6); i > 0; i--) { const t = anyType(3); if (t !== 'i64') global(t); }
  for (let i = many(1, 3); i > 0; i--) { let t = anyType(2); if (typeof t !== 'string' && t.k === 'cases') t = 'i32'; global({ k: 'list', of: t }); if (chance(0.3)) global({ k: 'list', of: t }); }
  for (let i = many(1, 3); i > 0; i--) { let t = chance(0.3) ? 'string' : anyType(2); if (typeof t !== 'string' && t.k === 'cases') t = 'u16'; const key = chance(0.35) ? 'string' : chance(0.2) ? pick(enums) : chance(0.1) ? 'bool' : pick(INT); global({ k: 'map', key, val: t }); if (chance(0.3)) global({ k: 'map', key, val: t }); }
  for (let i = 0, n = rnd(3); i < n; i++) {
    const l = pickRoot('list') || { t: { k: 'list', of: 'i64' } }, m = pickRoot('map') || { t: { k: 'map', key: 'i64', val: 'i64' } }, many_ = chance(0.5), name = `hold${i}`;
    out.push(`struct H${i} { n: i32; l: ${T(l.t)}; m: ${T(m.t)}; }`, `global ${name}: H${i}${many_ ? '[3]' : ''};`);
    for (const at of many_ ? ['[0]', '[2]'] : ['']) roots.push({ path: `${name}${at}.l`, t: l.t, mut: true }, { path: `${name}${at}.m`, t: m.t, mut: true }, { path: `${name}${at}.n`, t: 'i32', mut: true });
  }
  out.push('fn word(n: i64) -> u8[] { let i = (n & 7) * 3; return letters[i..i + (n & 15)]; }', 'fn mix(a: u64, t: u8[]) -> u64 { let mut x = a; for (c in t) { x = (x ^ (c as u64)) * (0x100000001b3 as u64); } return x; }',
    'fn note(n: i64) { sum = sum * 3 + n; }', 'fn put(t: u8[]) { for (c in t) { if (len(buf) < cap(buf)) { push(buf, c); } } }');
  for (let i = 0, n = many(2, 6); i < n; i++) {
    const recursive = chance(0.3), name = `f${i}`, params = Array.from({ length: rnd(4) }, (_, j) => { const k = rnd(12); return { name: `a${j}`, t: k < 2 ? { k: 'view', of: chance(0.6) ? 'u8' : pick(SCALAR), least: 1 } : k < 3 && structs.length ? pick(structs) : k < 4 && cases.length ? pick(cases) : noFew(anyType(1, true)) }; });
    if (recursive) params.unshift({ name: 'n', t: 'i64' });
    const held = chance(0.4) ? pickRoot(pick(['list', 'map'])) : null, known = roots.length;
    if (held) { params.push({ name: 'held', t: held.t }); roots.push({ path: 'held', t: held.t, mut: true }); }
    let ret = chance(0.2) ? 'void' : chance(0.3) ? anyType(2) : pick(SCALAR);
    if (typeof ret !== 'string' && ret.k === 'few') ret = 'i64';
    env = params.filter((p) => p.t.k !== 'list' && p.t.k !== 'map').map((p) => ({ path: p.name, t: p.t, mut: false }));
    out.push(`fn ${name}(${params.map((p) => `${p.name}: ${T(p.t)}`).join(', ')})${ret === 'void' ? '' : ` -> ${T(ret)}`} {`);
    const f = { name, params, ret, recursive, shut: true }; needs = ''; only = name;
    indent = 1;
    if (recursive) stmt(() => `if (n <= 0) { ${ret === 'void' ? 'return;' : `return ${plainValue(ret)};`} }`);
    indent = 0; block(many(1, 4), ret); indent = 1;
    if (recursive) {
      const again = () => `${name}(n - 1${params.slice(1).map((p) => `, ${p.t.k === 'view' || p.t.k === 'list' || p.t.k === 'map' ? p.name : expr(p.t, 1)}`).join('')})`;
      if (ret === 'void') stmt(() => `${again()};`); else { const v = fresh('r'); stmt(() => `let ${v}: ${T(ret)} = ${again()};`); env.push({ path: v, t: ret, mut: false }); }
    }
    if (ret !== 'void') stmt(() => `return ${expr(ret, 2)};`);
    indent = 0; out.push('}'); env = []; f.step = needs !== '';
    funcs.push(f); roots.length = known;
  }
  function plainValue(t) { if (typeof t === 'string') return zero(t); const p = roots.filter((r) => same(r.t, t)); return p.length ? pick(p).path : whole(t, 0); }
  // functions that write into the texts they are given, inside whatever, and small ones that only hand literals down to them
  const written = (t) => (t.k === 'view' ? pick(TEXTS.slice(1)) : typeof t === 'string' ? lit(t) : t.k === 'enum' ? `${t.name}::${t.vars[0].name}` : t.k === 'struct' ? `${t.name} { ${t.fields.map((f) => `${f.name}: ${written(f.t)}`).join(', ')} }` : t.k === 'cases' ? ((v) => (v.fields.length ? `${t.name}::${v.name} { ${v.fields.map((f) => `${f.name}: ${written(f.t)}`).join(', ')} }` : `${t.name}::${v.name}`))(t.vars.find((v) => v.fields.some((f) => hasText(f.t))) || t.vars[0]) : null);
  const able = (t) => typeof t === 'string' || t.k === 'view' || t.k === 'enum' || (t.k === 'struct' && t.fields.every((f) => able(f.t))) || (t.k === 'cases' && t.vars.every((v) => v.fields.every((f) => able(f.t)))), scribbles = [];
  const change = (p) => `if (len(${p}) > 0) { ${p}[len(${p}) - 1] = ${p}[len(${p}) - 1] + 1; } h = mix(h, ${p});`;
  out.push(`fn scribble(t: u8[]) { ${change('t')} }`, `fn scribbles(t: u8[][2]) { ${change('t[1]')} }`, 'fn hand(t: u8[]) { scribbles([t, "XY"]); }'); scribbles.push(() => `scribble(${pick(TEXTS)});`, () => `hand(${pick(TEXTS)});`, () => `scribbles([${pick(TEXTS)}, ${pick(TEXTS)}]);`);
  for (const t of [...structs, ...cases]) if (hasText(t) && able(t)) {
    const n = `on_${t.name}`, l = t.k === 'struct' ? t.fields.filter((f) => f.t.k === 'view') : []; if (t.k === 'struct' && !l.length) continue;
    out.push(`fn ${n}(x: ${t.name}) { ${t.k === 'struct' ? l.map((f) => change(`x.${f.name}`)).join(' ') : `match (x) { ${t.vars.map((v) => (v.fields.length ? `${t.name}::${v.name} { ${v.fields.map((f) => f.name).join(', ')} } => { ${v.fields.filter((f) => f.t.k === 'view').map((f) => change(f.name)).join(' ')} sum += 1; }` : `${t.name}::${v.name} => { sum += 2; }`)).join(', ')} }`} }`);
    scribbles.push(() => `${n}(${written(t)});`, () => `${n}(${written(t)});`);
  }
  for (let i = 0; i < 2; i++) { const w = () => pick(scribbles)(); out.push(`fn small${i}() { ${w()} for (i in 0..${many(1, 3)}) { ${w()} } }`); funcs.push({ name: `small${i}`, params: [], ret: 'void', shut: false }); }
  // function values
  for (const f of funcs) if (f.ret !== 'void' && !f.params.some((p) => p.t.k === 'list' || p.t.k === 'map' || (p.t.k === 'view' && p.t.of !== 'u8')) && chance(0.5)) { out.push(`global hand_${f.name}: ${T(sig(f))} = &${f.name};`); f.handle = `hand_${f.name}`; }
  const body = (n, kind) => { env = []; indent = 0; loops = 0; block(n, 'void'); };
  only = '@'; out.push('@entry fn setup() {', '  sprite("0123\\n4567", 1);'); body(many(1, 5)); out.push('}'); only = '';
  out.push('@on_step fn tick() {', '  if (len(buf) > 30) { clear(buf); }'); out.push('  small0(); small1();');
  const outside = roots.length; for (const k of ['list', 'map']) { const x = chance(0.5) && pickRoot(k); if (x) { const n = fresh('mine'); out.push(`  let mut ${n}: ${T(x.t)};`); roots.push({ path: n, t: x.t, mut: true }); } }
  body(many(4, how.size || 14)); out.push('  result(15, sum % 1000000007);', '}'); roots.length = outside;
  drawing = true; only = '@'; out.push('@on_draw fn paint() {', '  cls(1);'); body(many(2, 7)); out.push('}');
  const records = Array.from({ length: how.steps || 16 }, () => (chance(0.3) ? {} : { keys: KEY_CODES.filter(() => chance(0.3)), mouseX: rnd(400) - 200, mouseY: rnd(300) - 150, buttons: rnd(32), wheel: rnd(5) - 2, mouseIn: chance(0.5), focused: chance(0.7) }));
  return { params: given, source: out.join('\n').replace(/\bmutable\b/g, '') + '\n', records };
}
