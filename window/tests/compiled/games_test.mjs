// What the first review of compiled games asked for: texts of the source that a function writes into, the words of every trap, random games (gen_games.mjs) with their own input,
// limits that end them anywhere, several of them in turns in one engine, and every single limit of work for some. EW_GAMES=N: N random games from the seed EW_GAMES_SEED (default 1) on.
import fs from 'node:fs';
import path from 'node:path';
import { DIST, api, module } from '../wasm/data.mjs';
import { begin, playBoth } from './both.mjs';
import { compileGame, make } from './games.mjs';
import { mod } from './compiled_test.mjs';
import { randomGame } from './gen_games.mjs';
import { KINDS } from './stack_kinds.mjs';

const option = ({ source, seed, params, limits, compiled }) => ({ source, seed, params, limits, compiled });       // of a game, what start() takes
const idle = (n) => Array.from({ length: n }, () => ({}));

/** The engine and the compiler with the faults in them, made to compile with one fault on: { engine, made(source, fault), fault(name) for the engine that plays }. */
export async function faultyCompiler() {
  const both = await WebAssembly.compile(fs.readFileSync(path.join(DIST, '..', 'ew_faults.wasm'))), Real = WebAssembly.Instance;
  const set = (x, name) => { const b = new TextEncoder().encode(name || ''), p = x.ew_alloc(b.length || 1); new Uint8Array(x.memory.buffer).set(b, p); const known = x.ew_fault(name ? p : 0, b.length); x.ew_free(p); if (!known) throw new Error('no fault named ' + name); };
  // every instance that is made while `work` runs gets the fault before anything is called in it
  const within = async (name, work) => { let last = null; WebAssembly.Instance = function Instance(m, given) { const i = new Real(m, given); if (m === both) { last = i.exports; if (name) set(last, name); } return i; }; try { return [await work(), last]; } finally { WebAssembly.Instance = Real; } };
  const [engine, x] = await within(null, () => api.createEngine({ module: both }));
  return { engine, fault: (name) => set(x, name), made: async (source, fault = null) => { const [m] = await within(fault, () => compileGame({ engine: both, compiler: both, source })); if (m.wasm === null) throw new Error(JSON.stringify(m.diagnostics)); return mod(m.wasm); } };
}

// ---- texts: a text of the source that is written into is a fresh one every time its line is reached, however it was handed on
const W = 'if (len(s) > 0) { s[0] = s[0] + 1; } trace(s);';
const TEXTS = {
  'as it is': `fn w(s: u8[]) { ${W} }\n@on_step fn t() { for (i in 0..2) { w("abc"); } }`,
  'in a structure': `struct T { n: i64; s: u8[]; }\nfn w(t: T) { let s = t.s; ${W} }\n@on_step fn t() { for (i in 0..2) { w(T { n: 1, s: "abc" }); } }`,
  'in a structure in a structure': `struct T { s: u8[]; }\nstruct U { n: u8; t: T; }\nfn w(u: U) { let s = u.t.s; ${W} }\n@on_step fn t() { for (i in 0..2) { w(U { n: 1, t: T { s: "abc" } }); } }`,
  'in the value of an enum': `enum M { Say { s: u8[] }, No }\nfn w(m: M) { match (m) { M::Say { s } => { ${W} }, M::No => { } } }\n@on_step fn t() { for (i in 0..2) { w(M::Say { s: "abc" }); } }`,
  'in a list of texts': `fn w(l: u8[][2]) { let s = l[1]; ${W} }\n@on_step fn t() { for (i in 0..2) { w(["x", "abc"]); } }`,
  'in a view of a list of texts': `fn w(l: u8[][]) { let s = l[1]; ${W} }\n@on_step fn t() { for (i in 0..2) { let l: u8[][2] = ["x", "abc"]; w(l[..]); } }`,
  'through two functions': `struct T { s: u8[]; }\nfn w(t: T) { let s = t.s; ${W} }\nfn v(s: u8[]) { w(T { s: s }); }\n@on_step fn t() { for (i in 0..2) { v("abc"); } }`,
  ...Object.fromEntries([['B', 'A', 0], ['P', 'Q', 1], ['U', 'V', 0], ['Zz', 'Ab', 1]].map(([b, a, first]) => [`in structures that hold views of each other (${b}, ${a})`, `struct ${b} { a: ${a}[]; n: i64; }\nstruct ${a} { ${first ? `s: u8[]; b: ${b}[];` : `b: ${b}[]; s: u8[];`} m: i64; }\nfn no(x: ${a}) -> i64 { return x.m; }\nfn w(b: ${b}) { let s = b.a[0].s; ${W} }\n@on_step fn t() { for (i in 0..2) { let o: ${b}[1]; let l: ${a}[1] = [${a} { b: o[..], s: "abc", m: 1 }]; w(${b} { a: l[..], n: 1 }); } }`])),
  'through a function value': `struct T { n: i64; s: u8[]; }\nglobal buf: u8[4];\nfn w(t: T) -> i64 { let s = t.s; ${W} return t.n; }\nfn v(n: i64) -> i64 { return w(T { n: n, s: "abc" }); }\nglobal h: fn(i64) -> i64 = &v;\n@on_step fn t() { let g = h; for (i in 0..2) { g(i); } }`,
};
export async function textTests(s) {
  const f = await faultyCompiler(), bad = [], found = [];
  for (const [name, source] of Object.entries(TEXTS)) {
    const m = await make(source); if (m.wasm === null) { bad.push(`${name}: ${JSON.stringify(m.diagnostics)}`); continue; }
    const engine = await api.createEngine({ module }), game = { source, seed: 1, compiled: mod(m.wasm), records: idle(3) }, first = playBoth([engine, engine], game), again = playBoth([engine, engine], game);
    const r = engine.start({ source, seed: 1, compiled: game.compiled }); r.step(); const said = r.takeTrace(); r.destroy();
    if (first.problem || again.problem || said.join() !== 'bbc,bbc') bad.push(`${name}: ${first.problem || again.problem || said}`);
    if (playBoth([f.engine, f.engine], { ...game, compiled: await f.made(source, 'texts_unseen') }).problem) found.push(name);
  }
  s.eq(bad, [], `a text of the source that a function writes into is a fresh one each time, ${Object.keys(TEXTS).length} ways to hand it on, also in the next step and the next run`);
  s.control(found.length >= 6 ? found : [], `a compiler that sees only the texts handed on as they are (${found.length} of ${Object.keys(TEXTS).length} ways)`);
}

// ---- the words of a trap that name a function, or that the interpreter cuts
const WORDS = {
  '@entry': 'enum E : i64 { A = 0, B = 1 }\nglobal e: E = E::B;\n@entry fn setup() -> i64 { let f = e + e; match (f) { E::A => { return 1; }, E::B => { return 2; } } }\n@on_step fn t() { }',
  'a function in a namespace': 'enum E : i64 { A = 0, B = 1 }\nglobal e: E = E::B;\nnamespace q { fn g() -> i64 { let f = e + e; match (f) { E::A => { return 1; }, E::B => { return 2; } } } }\n@on_step fn t() { result(0, q::g()); }',
  'a text with a \\0': '@on_step fn t() { assert(step() < 2, "a\\x00b"); }',
  'a text with other letters': '@on_step fn t() { assert(step() < 2, "zu groß \\"x\\"\\t: \\xff"); }',
};
export async function wordTests(s) {
  const f = await faultyCompiler(), engine = await api.createEngine({ module }), bad = [], found = [], said = [];
  for (const [name, source] of Object.entries(WORDS)) {
    const game = { source, seed: 1, records: idle(3) }, r = playBoth([engine, engine], { ...game, compiled: mod((await make(source)).wasm) }), x = begin(engine, option(game));
    if (x.run) { while (x.run.step() === 0); said.push(x.run.diagnostics()[0].text); x.run.destroy(); } else said.push(x.said[1][0].text);
    if (r.problem) bad.push(`${name}: ${r.problem}`);
    if (playBoth([f.engine, f.engine], { ...game, compiled: await f.made(source, 'other_names') }).problem) found.push(name);
  }
  s.eq(bad, [], 'the words of a trap are the interpreter\'s: ' + JSON.stringify(said));
  s.control(found.length >= 3 ? found : [], 'a compiler that uses the emitter\'s names and words');
  // what cannot be compiled is said in words that help
  const no = async (source) => (await make(source)).diagnostics.filter((d) => d.kind === 'compiled').map((d) => `${d.line} ${d.text}`), note = 'global n: i64;\nfn note(k: i64) { n = n * 3 + k; }\nfn f(k: i64) -> i64 { return k + 1; }\n';
  // a defer whose block calls a function runs also when that function throws: only then it needs what compiled code has not
  const DEFERS = '@on_step fn t() {\n  defer note(1);\n  n += f(2);\n}', throws = 'fn bad(k: i64) -> i64 {\n  if (k > 90) { throw 1; }\n  return k;\n}\n';
  s.eq([await no(note + DEFERS), (await no(note + throws + DEFERS)).map((x) => x.slice(0, 50))], [[], ['6 try, catch and throw are not in compiled code', '9 a defer in a block that also calls a function is']], 'defer in a block that calls a function: taken, and refused by its own name and line when the game throws');
  const same = [], lists = 'global l: f32[..4]; global d: f64[..9]; global sum: i64;\nfn grow(k: i64) { defer sum += len(l); resize(l, k % 5); resize(d, k % 10); if (len(l) > 1) { l[1] = 1.5f; } for (x in l) { sum += (x * 4.0f) as i64; } for (x in d) { sum += (x + 1.0) as i64; } }\n@on_step fn t() { grow(step()); result(0, sum); }';
  const deep = 'global n: i64;\nfn d(k: i64) -> i64 {\n  defer n += k;\n  if (k == 0) { return 0; }\n  return d(k - 1) + 1;\n}\n@on_step fn t() {\n  result(0, d(step() * 100)); result(1, n);\n}';
  for (const [name, source] of Object.entries({ 'a defer that calls': note + DEFERS, 'resize() of floats': lists, 'recursion with a defer': deep })) {
    const game = { source, seed: 1, compiled: mod((await make(source)).wasm), records: idle(20), limits: { depth: 512 } };
    for (const time of ['', ', again']) { const r = playBoth([engine, engine], game); if (r.problem) same.push(`${name}${time}: ${r.problem}`); }
  }
  s.eq(same, [], 'and played the same: a defer, resize() of a bounded list of floats, and a recursion that is stopped at 256 open defers, twice');
  const stays = { source: deep, seed: 1, compiled: await f.made(deep, 'handlers_stay'), records: idle(20), limits: { depth: 512 } }, left = [];
  for (const time of ['the first run', 'the run after one that was stopped']) if (playBoth([f.engine, f.engine], stays).problem) left.push(time);
  s.control(left, 'the number of open defers left to the next run');
}

// ---- no address may be seen: two views or lambdas are never compared by the place where they lie, which is another one in every memory (interpreted or compiled)
const VIEWS = (op) => ({ 'two literals': [`@on_step fn t() {\n  if ("b" ${op} "a") { result(0, 1); } if ("a" ${op} "b") { result(1, 1); }\n}`, 2], 'two texts': [`global a: u8[4]; global xs: u8[..];\n@on_step fn t() {\n  push(xs, 1); if (xs[..] ${op} a[..]) { result(0, 1); }\n}`, 3], 'two views': [`global a: i64[4]; global xs: i64[..];\n@on_step fn t() {\n  push(xs, 1); if (xs[..] ${op} a[..]) { result(0, 1); }\n}`, 3], 'in a function that nobody calls': [`fn f(a: u8[], b: u8[]) -> bool {\n  return a ${op} b;\n}\n@on_step fn t() { }`, 2] });
export async function viewTests(s) {
  const f = await faultyCompiler(), engine = await api.createEngine({ module }), wrong = [], found = []; let looked = 0;
  for (const op of ['<', '<=', '>', '>=', '==', '!=']) for (const [name, [source, line]] of Object.entries(VIEWS(op))) {
    const allowed = name !== 'two views', m = await make(source); let said = 'taken'; looked++;
    try { engine.start({ source, seed: 1 }).destroy(); } catch (e) { const d = e.diagnostics.find((x) => x.kind !== 'warn'); said = `${e.code} ${d.kind} ${d.line} ${/ cannot be compared /.test(d.text)}`; }
    if (said !== (allowed ? 'taken' : `compile sema ${line} true`) || (m.wasm !== null) !== allowed) wrong.push(`${name} ${op}: ${said}`);
    if (allowed && playBoth([engine, engine], { source, seed: 1, compiled: mod(m.wasm), records: idle(3) }).problem) wrong.push(`${name} ${op}: differ`);
  }
  s.eq(wrong, [], `two texts are compared by their letters, whatever the sign; two other views are refused with the line, by start and by the compiler (${looked} looked at)`);
  const lambdas = '@on_step fn t() {\n  let k = step(); let a = fn[k](x: i64) -> i64 { return x + k; }; let b = a;\n  if (a == b) { result(0, 1); }\n}'; let says = ''; try { engine.start({ source: lambdas, seed: 1 }).destroy(); } catch (e) { says = e.message; }
  s.ok(/^3:\d+ two lambdas cannot be compared/.test(says), 'and two lambdas: ' + says);
  f.fault('views_compare'); for (const op of ['<', '>']) { const [source] = VIEWS(op)['two literals'], r = playBoth([f.engine, f.engine], { source, seed: 1, compiled: await f.made(source, 'views_compare'), records: idle(2) }); if (r.problem) found.push(op); } f.fault(null);
  s.control(found, 'texts compared by their places: the interpreter and the compiled game see other addresses');
}

// ---- a chain of calls longer than the usual depth: the game keeps its depth checks, and is stopped where the interpreter stops it, or not at all when it does not go down
const chain = (n, stop) => `${Array.from({ length: n }, (_, i) => `fn c${i}(n: i64) -> i64 { ${i === 0 ? 'return n;' : `${stop ? 'if (n > 40) { return n; } ' : ''}return c${i - 1}(n + 1);`} }`).join('\n')}\n@on_step fn t() { result(0, c${n - 1}(step())); }`;
export async function chainTests(s) {
  const f = await faultyCompiler(), engine = await api.createEngine({ module }), bad = [], found = [], steps = [];
  for (const [n, stop, depth] of [[300, true], [300, false], [600, true], [600, false], [300, false, 303], [300, false, 302], [600, false, 512], [252, false], [255, false], [256, false]]) {
    const source = chain(n, stop), game = { source, seed: 1, records: idle(3), limits: depth ? { depth } : {} }, name = `${n} functions${stop ? ', not gone down' : ''}${depth ? ', limits.depth ' + depth : ''}`;
    try { const r = playBoth([engine, engine], { ...game, compiled: mod((await make(source)).wasm) }); steps.push(r.steps); if (r.problem) bad.push(`${name}: ${r.problem}`); } catch (e) { bad.push(`${name}: ${e.message}`); }
    try { if (playBoth([f.engine, f.engine], { ...game, compiled: await f.made(source, 'long_chains') }).problem) found.push(name); } catch (e) { found.push(name + ' ' + e.code); }
  }
  s.eq([bad, steps], [[], [3, 1, 3, 1, 3, 3, 1, 3, 3, 1]], 'chains of 252 to 600 functions: stopped at the same call, or not at all');
  s.control(found, 'a game with a long chain of calls without its depth checks');
}

// ---- random games
const LOW = /limits\.depth up to (\d+)/;
/** Compiles one: null when it cannot be (counted), else what playBoth takes. */
async function ready(seed, how, count, making = make) {
  const g = randomGame(seed, how), m = await making(g.source);
  if (m.wasm === null) { count[m.diagnostics.some((d) => d.kind === 'compiled') ? 'refused' : 'wrong']++; return null; }
  const low = m.diagnostics.map((d) => LOW.exec(d.text)).find((x) => x);
  return { name: 'seed ' + seed, source: g.source, records: g.records, params: g.params, seed: seed * 7 + 1, wasm: m.wasm, compiled: mod(m.wasm), limits: low ? { depth: Number(low[1]) } : {} };
}
/** The first `n` random games that compile, as playBoth and proofOfCompiled take them: for places without a compiler (a Worker, a page). */
export async function someGames(n) {
  const out = [], count = { refused: 0, wrong: 0 };
  for (let i = 1; out.length < n; i++) { const g = await ready(i, { size: 10 }, count); if (g !== null && begin(await api.createEngine({ module }), { ...option(g), compiled: null }).run) out.push({ ...g, name: 'seed' + i }); }
  return out;
}
/** The recursions of stack_kinds.mjs, compiled, with the greatest depth that each allows. */
export async function deepGames() {
  const out = [];
  for (const [name, source] of Object.entries(KINDS)) { const wasm = Buffer.from((await make(source)).wasm); out.push({ name, source, wasm, compiled: mod(wasm), depth: wasm.readUInt32LE(wasm.lastIndexOf('EWGM') + 104) }); }
  return out;
}
export async function randomTests(s) {
  const n = Number(process.env.EW_GAMES || 150), from = Number(process.env.EW_GAMES_SEED || 1), engine = await api.createEngine({ module }), other = await api.createEngine({ module }), bad = [], count = { refused: 0, wrong: 0 };
  let plays = 0, inside = 0, compared = 0; const group = [];
  for (let i = from; i < from + n; i++) {
    const game = await ready(i, { size: 6 + i % 14 }, count); if (game === null) continue; compared++;
    const play = (limits, how) => { plays++; try { const r = playBoth([engine, i % 2 ? other : engine], { ...game, limits: { ...game.limits, ...limits } }, how); if (r.problem) bad.push(`${game.name} ${JSON.stringify(limits)}: ${r.problem}`); else if (r.steps < game.records.length) inside++; return r; } catch (e) { if (e.code !== 'compiled') throw new Error(`${game.name} ${JSON.stringify(limits)}: ${e.message}`); return { steps: 1, units: 0 }; } };
    const free = play({}, { pictures: 2 }), one = Math.max(1100, Math.ceil(free.units / Math.max(1, free.steps)));
    for (const limits of [{ workStep: 1000 + (i * 7919) % one }, { workStep: 1000 + (i * 104729) % one, workEntry: 1000 + (i * 31) % 3000 }, { workDraw: 1000 + (i * 97) % 3000 }, { workRun: 1000 + (i * 7919) % (one * 9) }, { depth: 8 + i % 24 }]) play(limits, { pictures: limits.workDraw ? 1 : 0 });
    if (group.length < 8 && !free.problem && free.steps > 6) group.push(game);
  }
  s.ok(bad.length === 0 && compared > n * 0.8 && inside > plays / 5, `${compared} random games of ${n} from seed ${from} on, played ${plays} times both ways, ${inside} of them stopped inside; ${count.refused} stay on the interpreter, ${count.wrong} are no games`, bad.slice(0, 3).join('\n') || JSON.stringify({ compared, inside, plays }));

  // several of them in one engine, a step of each in turns, with pictures between: each as the interpreter plays it in an engine of its own
  const turns = (e, games) => {
    const wrong = [], runs = games.map((g) => ({ g, a: begin(other, { ...option(g), compiled: null }).run, b: begin(e, option(g)).run }));
    for (let k = 0; k < 16; k++) for (const x of runs) { if (!x.a || !x.b || x.a.status() !== 0) continue; x.a.step(x.g.records[k]); x.b.step(x.g.records[k]); if (k % 3 === 0) x.b.draw(k, 640, 360); if (x.a.stateHash() !== x.b.stateHash() || x.a.unitsRun() !== x.b.unitsRun()) { wrong.push(`${x.g.name} after step ${k + 1}`); x.a.destroy(); x.a = null; } }
    for (const x of runs) { if (x.a) x.a.destroy(); if (x.b) x.b.destroy(); } return wrong;
  };
  s.eq([group.length, turns(engine, group)], [8, []], 'eight of them in one engine, a step of each in turns');
  const f = await faultyCompiler(), own = []; for (const g of group) own.push({ ...g, compiled: await f.made(g.source) });
  s.eq(turns(f.engine, own), [], 'the same with the switches for faults, all off'); 
  // (a game that finds another's globals follows addresses that are not its own and may write anywhere: that engine is used for nothing else afterwards)
  const b = await faultyCompiler(); b.fault('game_stays'); let mixed; try { mixed = turns(b.engine, own); } catch (e) { mixed = [String(e.message)]; } s.control(mixed, 'the globals are not exchanged when another run is called');
  let seen = 0; for (const g of group) if (playBoth([f.engine, f.engine], { ...g, compiled: await f.made(g.source, 'texts_unseen') }, { pictures: 0 }).problem) seen++;
  s.control(seen >= 4 ? [seen] : [], `random games made by a compiler that does not see texts in structures (${seen} of 8 differ)`);

  // every single limit from 1000 up to what the first step costs: a run may end behind any instruction
  let every = 0, places = new Set(); const parted = [];
  for (let i = from, games = 0; games < 6 && i < from + n; i++) {
    const g = await ready(i, { size: 5, steps: 1 }, count); if (g === null) continue; const r = begin(engine, { ...option(g), compiled: null }).run; if (!r) continue; r.step(g.records[0]); const cost = r.units(); r.destroy(); if (cost < 1200 || cost > 2600) continue; games++;
    for (let work = 1000; work <= cost + 1 && !parted.length; work++) { const x = playBoth([engine, engine], { ...g, limits: { ...g.limits, workStep: work } }, { pictures: 0 }); every++; places.add(i + ' ' + x.units); if (x.problem) parted.push(`${g.name}, ${work}: ${x.problem}`); }
  }
  s.ok(parted.length === 0 && every > 1000 && places.size > 60, `${every} limits, every one there is for some games: they end in ${places.size} places, the same ones`, parted[0] || JSON.stringify([every, places.size]));
}
