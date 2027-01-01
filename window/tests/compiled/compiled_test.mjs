// The parts of run.mjs that play games in this process.
import { memoryAnswers, MEMORY_GAME } from './memory.mjs';
import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { DIST, api, module, text } from '../wasm/data.mjs';
import { begin, playBoth, proofOfCompiled } from './both.mjs';
import { games, make, made } from './games.mjs';

export const mod = (bytes) => new WebAssembly.Module(bytes);
const idle = (n) => Array.from({ length: n }, () => ({}));
let list = null; const all = async () => (list ??= await games());
const code = (f) => { try { f(); return 'nothing'; } catch (e) { return `${e.code || e.name}: ${e.message}`; } };
/** A game.wasm whose notes name another source, as if it had been made from it. */
export function renamed(wasm, source) {
  const out = Buffer.from(wasm), at = out.lastIndexOf('EWGM'); if (at < 0) throw new Error('no notes');
  return crypto.subtle.digest('SHA-256', new TextEncoder().encode(source)).then((d) => { out.set(new Uint8Array(d), at + 40); return closed(out); });
}
/** The same bytes with the sum at the end of the notes made anew: what somebody would do who changes them on purpose. */
export function closed(wasm) { const out = Buffer.from(wasm); createHash('sha256').update(out.subarray(out.lastIndexOf('EWGM'), out.length - 32)).digest().copy(out, out.length - 32); return out; }
/** The sections of a module: [{ id, name (custom ones) }]. */
function sections(b) {
  const out = []; let p = 8; const u = () => { let v = 0, m = 1; for (;;) { const c = b[p++]; v += (c & 127) * m; if (c < 128) return v; m *= 128; } };
  while (p < b.length) { const id = b[p++], end = u() + p; let name = ''; if (id === 0) { const n = u(); name = Buffer.from(b.subarray(p, p + n)).toString(); } out.push(id === 0 ? '0 ' + name : String(id)); p = end; }
  return out;
}

export async function madeTests(s) {
  const g = await all();
  for (const x of g) {
    s.eq(sections(x.wasm).filter((i) => !['1', '2', '3', '6', '7', '10'].includes(i)), ['0 ember_window.game'], `${x.name}: ${x.wasm.length} bytes with its notes, no data, no memory of its own, nothing that starts by itself`);
    const needs = WebAssembly.Module.imports(x.compiled).filter((i) => !(i.module === 'env' && i.name === 'memory' && i.kind === 'memory') && !(i.module === 'ember' && i.kind === 'function')), gives = WebAssembly.Module.exports(x.compiled).map((e) => e.name);
    s.eq([needs, gives.filter((n) => !/^(@\d+|ember_depth|ember_sp)$/.test(n))], [[], []], `${x.name}: it asks for the engine's memory and natives and gives its three functions and two counters`);
  }
  const again = await made(g[0].source);
  s.ok(Buffer.compare(Buffer.from(again), Buffer.from(g[0].wasm)) === 0, 'the same source and build give the same bytes');
  s.eq([...Buffer.from(g[0].wasm).toString('latin1').matchAll(/(\/home\/|\/Users\/|\/root\/|\/tmp\/)/g)].length, 0, 'no path of the machine is in it');
}

export async function proofTests(s) {
  const g = await all(), p = await proofOfCompiled(api, module, { games: g });
  s.eq(p.problems, [], `${g.length} games, the sample's played run among them: status, work, state, results, messages, trace, sounds and pictures after every step, the log and playing it again`);
  s.ok(p.facts.arena.startsWith(`${g[0].expect.steps} steps`) && p.facts.arena.endsWith(g[0].expect.stateHash), 'the sample ends in the state hash of tests/sample_run.txt', p.facts.arena);
  // controls: a game.wasm made from a source that differs in one place, its notes changed to name the right one, must be told apart
  const engine = await api.createEngine({ module }), game = g.find((x) => x.name === 'game200'), other = async (from, to) => {
    if (!game.source.includes(from)) throw new Error('control: ' + from);
    const compiled = mod(await renamed(await made(game.source.replace(from, to)), game.source)), r = playBoth([engine, engine], { ...game, compiled });
    return r.problem === '' ? [] : [r.problem];
  };
  s.control(await other('score += 10;', 'score += 11;'), 'one number of the game changed');
  s.control(await other('move_mobs(); fill_grid();', 'fill_grid(); move_mobs();'), 'two calls exchanged');
  s.control(await other('result(0, score);', 'let unused = score * 3; result(0, score);'), 'one statement more that changes only the work');
}

// Every way a run can stop inside the game: the same words, the same line, the same work, the same state left behind.
const DEEP = 'fn f(n: i64) -> i64 { a[n & 3] = n; return f(n + 1) + 1; }\n';
const TRAPS = {
  'index outside': ['global a: i64[4]; global n: i64;\n@on_step fn t() {\n  n += 1;\n  a[n] = n;\n}', 'bounds'],
  'index outside, a list': ['global xs: i64[..]; global n: i64;\n@on_step fn t() {\n  push(xs, n);\n  n += 2;\n  n += xs[n];\n}', 'bounds'],
  'a slice too long': ['global a: i64[4]; global n: i64;\n@on_step fn t() {\n  n += 1;\n  let s = a[n..n + 2];\n  result(0, len(s));\n}', 'bounds'],
  'division by zero': ['global n: i64 = 3;\n@on_step fn t() {\n  n -= 1;\n  result(0, 100 / n);\n}', 'zero'],
  'the smallest by -1': ['global n: i64 = -9223372036854775807;\n@on_step fn t() {\n  n -= step() == 3 ? 1 : 0;\n  result(0, (n / -1) >> 20);\n}', 'overflow'],
  'modulo zero, i32': ['global n: i32 = 3;\n@on_step fn t() {\n  n -= 1;\n  result(0, (100 % n) as i64);\n}', 'zero'],
  'too deep': ['global a: i64[4];\n' + DEEP + '@on_step fn t() {\n  if (step() == 3) { result(0, f(0)); }\n}', 'depth'],
  'no end': ['global n: i64;\n@on_step fn t() {\n  while (step() == 3) { n += 1; }\n}', 'budget'],
  'a native in the wrong phase': ['@on_step fn t() {\n  if (step() == 3) {\n    cls(0);\n  }\n}', 'cls'],
  'a native in the wrong phase, by a handle': ['fn paint(n: i64) -> i64 { cls(0); return n; }\nglobal h: fn(i64) -> i64 = &paint;\n@on_step fn t() {\n  if (step() == 3) {\n    let g = h;\n    g(1);\n  }\n}', 'cls'],
  'a refused value': ['@on_step fn t() {\n  result(step() * 5, 1);\n}', 'slot'],
  'in @entry': ['global a: i64[4];\n@entry fn e() {\n  for (let mut i: i64 = 0; i < 9; i += 1) { a[i] = 1; }\n}\n@on_step fn t() {}', 'bounds'],
  'pop of an empty list': ['global xs: i64[..];\n@on_step fn t() {\n  if (step() == 2) {\n    result(0, pop(xs));\n  }\n}', 'empty'],
  'an unknown key of a map': ['global m: map[i64]i64;\n@on_step fn t() {\n  m[step()] = 1;\n  result(0, m[step() / 3 * 7 + 1]);\n}', 'key'],
  'an unknown text key': ['global m: map[string]i64;\n@on_step fn t() {\n  m["a"] = 1;\n  result(0, m[step() == 3 ? "b" : "a"]);\n}', 'key'],
  'the lists\' memory used up': ['global xs: i64[..];\n@on_step fn t() {\n  resize(xs, 300000 * step());\n}', 'bytes'],
  'the work of a list used up': ['global xs: u8[..];\n@on_step fn t() {\n  if (step() == 1) { resize(xs, 8000000); }\n  while (len(xs) > 0) { insert(xs, 0, 1); }\n}', 'budget'],
  'assert': ['@on_step fn t() {\n  assert(step() < 3, "three is too many");\n}', 'three'],
};
export async function trapTests(s) {
  const engine = await api.createEngine({ module });
  for (const [name, [source, word]] of Object.entries(TRAPS)) {
    const m = await make(source); if (m.wasm === null) { s.ok(false, 'trap: ' + name, JSON.stringify(m.diagnostics)); continue; }
    const compiled = mod(m.wasm), r = playBoth([engine, engine], { source, compiled, seed: 1, records: idle(8) }), b = begin(engine, { source, compiled, seed: 1 });
    let said; if (b.run) { while (b.run.status() === 0 && b.run.steps() < 8) b.run.step(); said = b.run.diagnostics().filter((d) => d.kind === 'trap'); b.run.destroy(); } else said = b.said[1];
    s.ok(r.problem === '' && said.length === 1 && said[0].line > 0 && said[0].text.toLowerCase().includes(word), `trap: ${name} (${said.length ? `${said[0].line}:${said[0].column} ${said[0].text}` : 'none'})`, r.problem);
  }
  // control: the same game one line further down
  const [source] = TRAPS['index outside'], down = source.replace('  a[n]', '\n  a[n]'), r = playBoth([engine, engine], { source, compiled: mod(await renamed(await made(down), source)), seed: 1, records: idle(8) });
  s.control(r.problem === '' ? [] : [r.problem], 'a trap one line further down');
}

// Limits that end a step, @entry, a picture or the run in the middle: at the same place, whatever the number.
const dearest = (engine, game, steps) => { const r = engine.start({ source: game.source, seed: game.seed, params: game.params }); let most = 0; for (const i of game.records.slice(0, steps)) { r.step(i); most = Math.max(most, r.units()); } r.destroy(); return most; };
export async function limitTests(s) {
  const engine = await api.createEngine({ module }), g = await all(), both = (game, limits, n, how) => playBoth([engine, engine], { ...game, limits, records: game.records.slice(0, n) }, how);
  for (const name of ['game200', 'numbers', 'texts']) {
    const game = g.find((x) => x.name === name), one = dearest(engine, game, 20), bad = []; let stopped = 0, n = 0;
    for (let work = 1000; work < one * 1.3; work += Math.max(7, Math.floor(one / 90))) { const r = both(game, { workStep: work }, 20, { pictures: 0 }); n++; if (r.problem) bad.push(`${work}: ${r.problem}`); if (r.steps < 20) stopped++; }
    s.ok(bad.length === 0 && stopped > n / 4 && stopped < n, `${name}: ${n} limits on the work of a step, ${stopped} of them ended the run inside one, at the same place`, bad[0]);
  }
  const game = g.find((x) => x.name === 'numbers'), bad = []; let trapped = 0;
  for (let work = 1000; work < 12000; work += 97) { const r = both(g.find((x) => x.name === 'game200'), { workEntry: work }, 2); if (r.problem) bad.push(`@entry ${work}: ${r.problem}`); if (r.steps === 0) trapped++; }
  for (let work = 1000; work < 200000; work += 9973) for (const limits of [{ workRun: work }, { workDraw: work }]) { const r = both(game, limits, 30, { pictures: 1 }); if (r.problem) bad.push(`${JSON.stringify(limits)}: ${r.problem}`); }
  s.ok(bad.length === 0 && trapped > 0, `limits on @entry (${trapped} trapped), on the run and on a picture`, bad[0]);

  // depth: a game that recurses and one that does not, at every limit; a limit below what the second was made for is refused in words
  const rec = 'global a: i64[4]; global m: i64;\n' + DEEP.replace('return f(n + 1) + 1', 'if (n < m) { return f(n + 1) + 1; } return 0') + '@on_step fn t() { m = step() * 3; result(0, f(0)); }';
  const chain = Array.from({ length: 12 }, (_, i) => `fn c${i}(n: i64) -> i64 { return ${i === 11 ? 'n' : `c${i + 1}(n + 1)`}; }`).reverse().join('\n') + '\n@on_step fn t() { result(0, c0(step())); }';
  const deep = { source: rec, seed: 1, records: idle(200), compiled: mod(await made(rec)) }, flat = { source: chain, seed: 1, records: idle(4), compiled: mod(await made(chain)) }, wrong = [], refused = [];
  for (const depth of [8, 9, 10, 11, 12, 13, 17, 31, 64, 200, 256, 511, 512]) {
    const r = playBoth([engine, engine], { ...deep, limits: { depth } }); if (r.problem || r.steps !== Math.ceil((depth - 1) / 3)) wrong.push(`${depth}: ${r.problem || r.steps + ' steps'}`);
    const say = code(() => { const q = playBoth([engine, engine], { ...flat, limits: { depth } }); if (q.problem || q.steps !== 4) wrong.push(`flat ${depth}: ${q.problem || q.steps}`); }); if (say !== 'nothing') refused.push(`${depth} ${say}`);
  }
  s.eq(wrong, [], 'recursion ends at the same call at every limit of depth');
  s.ok(refused.length > 0 && refused.length < 9 && refused.every((t) => /^\d+ compiled: compiled: compiled, this game needs limits\.depth of at least \d+, and \d+ was given$/.test(t)), `a game without recursion says which depth it needs (${refused.length} limits below it refused)`, refused.join('; '));
}

/** The engine with the faults in it (ew_faults.wasm beside dist): { api whose engines have a switch, module, make }. */
export async function faulty() {
  const at = (f) => path.join(DIST, '..', f);
  if (!fs.existsSync(at('ew_faults.wasm'))) throw new Error(at('ew_faults.wasm') + ' is not there: window/tools/build_web.sh makes it');
  const engine = await WebAssembly.compile(fs.readFileSync(at('ew_faults.wasm'))), compiler = await WebAssembly.compile(fs.readFileSync(at('ember_window_compile.wasm')));     // (both without a hash, so they belong together)
  const { compileGame } = await import(path.join(DIST, 'ember_window_compile.mjs')), Real = WebAssembly.Instance; let last = null;
  WebAssembly.Instance = function Instance(m, given) { const i = new Real(m, given); if (m === engine) last = i.exports; return i; };
  const e = await api.createEngine({ module: engine }), x = last; WebAssembly.Instance = Real;
  const fault = (name) => { const b = new TextEncoder().encode(name || ''), p = x.ew_alloc(b.length); new Uint8Array(x.memory.buffer).set(b, p); const known = x.ew_fault(name ? p : 0, b.length); x.ew_free(p); if (!known) throw new Error('no fault named ' + name); };
  return { engine: e, x, fault, made: async (source) => { const m = await compileGame({ engine, compiler, source }); if (m.wasm === null) throw new Error(JSON.stringify(m.diagnostics)); return m.wasm; } };
}

/** Many runs of several games in one engine, played in turns, drawn, ended and started again: each must be what it is alone. Gives the ones that are not. */
function inTurns(engine, list) {
  const bad = [], alone = list.map((g) => { const r = engine.start({ source: g.source, seed: g.seed, params: g.params, compiled: g.compiled }), out = []; for (const i of g.records) { r.step(i); out.push(`${r.stateHash()} ${r.unitsRun()}`); } r.destroy(); return out; });
  const runs = list.map((g, k) => ({ g, k, at: 0, r: engine.start({ source: g.source, seed: g.seed, params: g.params, compiled: g.compiled }) }));
  for (let round = 0; round < list[0].records.length * 2; round++)
    for (const x of runs) {
      if ((round + x.k) % 3 === 0 || x.at >= x.g.records.length) continue;                  // not everybody every time
      x.r.step(x.g.records[x.at]);
      if (x.k % 2) x.r.draw(round & 255, 640, 360);
      const now = `${x.r.stateHash()} ${x.r.unitsRun()}`;
      if (now !== alone[x.k][x.at]) { bad.push(`${x.g.name} (${x.k}) after step ${x.at + 1}: ${now}, alone ${alone[x.k][x.at]}`); return bad; }
      x.at++;
      if (x.k === 2 && x.at === 40) { x.r.destroy(); x.r = engine.start({ source: x.g.source, seed: x.g.seed, params: x.g.params, compiled: x.g.compiled }); x.at = 0; x.k2 = true; x.g = { ...x.g, records: x.g.records.slice(0, 60) }; }
    }
  for (const x of runs) x.r.destroy();
  return bad;
}
export async function turnTests(s) {
  const g = await all(), pick = (engineGames, n) => engineGames.map((x) => ({ ...x, records: x.records.slice(0, n) }));
  const engine = await api.createEngine({ module }), by = (name) => g.find((x) => x.name === name), plain = { ...by('texts'), compiled: undefined };
  const mixed = pick([by('texts'), { ...by('texts'), seed: 9 }, by('numbers'), by('game200'), plain, { ...by('numbers'), seed: 77 }, by('arena'), by('room1'), by('room3'), { ...by('room2'), compiled: undefined }, by('room2')], 120);
  s.eq(inTurns(engine, mixed), [], `${mixed.length} runs of five games in one engine, two of them interpreted and four of them rooms with params of their own, played in turns, drawn, one ended and started anew: each as alone`);
  const held = [], before = engine.memoryBytes(); while (engine.memoryBytes() < before + 16777216) held.push(engine.start({ source: g[0].source, seed: 1 }));
  s.eq(inTurns(engine, mixed), [], `and in a memory that has grown (${before >> 20} to ${engine.memoryBytes() >> 20} MiB)`);
  for (const r of held) r.destroy();
  const steady = engine.memoryBytes(); for (let i = 0; i < 300; i++) { const r = engine.start({ source: g[0].source, seed: i, compiled: g[0].compiled }); r.step(); r.destroy(); }
  s.eq(engine.memoryBytes(), steady, '300 compiled runs one after another take no more memory');
  // a server that compiles game.wasm anew for every request: the engine lets the old ones go, but none that a run still uses
  const kept = mod(g[1].wasm), long = engine.start({ source: g[1].source, seed: 5, compiled: kept }), short = engine.start({ source: g[1].source, seed: 5 }); let size = 0;
  for (let i = 0; i < 400; i++) { engine.start({ source: g[0].source, seed: 1, compiled: mod(g[0].wasm) }).destroy(); long.step(); short.step(); if (i === 20) size = engine.memoryBytes(); }
  s.eq([engine.memoryBytes(), long.stateHash(), long.unitsRun()], [size, short.stateHash(), short.unitsRun()], '400 modules of one game, each compiled anew, take no more memory than twenty, and a run that is held keeps its own'); long.destroy(); short.destroy();
  // memory that grows while a compiled game is in the middle of a step
  const grow = 'global xs: i64[..]; global n: i64;\n@on_step fn t() { resize(xs, step() * 100000); for (let mut i: i64 = 0; i < 1000; i += 1) { xs[len(xs) - 1 - i] = i; n += xs[i] + xs[len(xs) - 1 - i]; } result(0, n); }', fresh = await api.createEngine({ module }), small = fresh.memoryBytes();
  const many = [], compiled = mod(await made(grow)); for (let i = 0; i < 4; i++) { many.push(fresh.start({ source: grow, seed: 1, compiled })); for (let k = 0; k < 12; k++) many[i].step(); }
  const alone = fresh.start({ source: grow, seed: 1 }); for (let k = 0; k < 12; k++) alone.step();
  s.ok(fresh.memoryBytes() > small && many.every((r) => r.stateHash() === alone.stateHash() && r.unitsRun() === alone.unitsRun()), `memory that grows inside a step (${small >> 20} to ${fresh.memoryBytes() >> 20} MiB) moves nothing`);

  const f = await faulty(), own = []; for (const x of mixed.filter((x) => x.compiled !== undefined).slice(0, 4)) own.push({ ...x, compiled: mod(await f.made(x.source)) });
  s.eq(inTurns(f.engine, own), [], 'the engine with the switches for faults, all off: the same');
  for (const [name, what] of [['game_stays', 'a run that finds the globals of the run before it'], ['game_no_texts', 'a game whose texts are not there']]) { const x = await faulty(), bad = []; x.fault(name); try { bad.push(...inTurns(x.engine, own)); } catch (e) { bad.push(String(e.message)); } s.control(name === 'game_no_texts' ? bad.concat(await noTexts(x)) : bad, what); }       // (an engine for each: a run that finds another's globals may write anywhere)
}
async function noTexts(f) {
  const source = '@on_step fn t() { trace("hello"); }', other = '@on_step fn t() { trace("other"); }', r = f.engine.start({ source: other, seed: 1, compiled: mod(await f.made(other)) }); r.step();
  const q = f.engine.start({ source, seed: 1, compiled: mod(await f.made(source)) }); q.step(); const said = q.takeTrace(); r.destroy(); q.destroy();
  return said[0] === 'hello' ? [] : ['the trace says ' + JSON.stringify(said)];
}

export async function wrongTests(s) {
  const g = await all(), engine = await api.createEngine({ module }), [a, b] = g, say = (more) => code(() => engine.start({ source: a.source, seed: 1, ...more }).destroy()), notes = (wasm, at, v) => { const o = Buffer.from(wasm); o[o.lastIndexOf('EWGM') + at] ^= v; return mod(o); };
  const again = '; make it again with ember_window_compile.mjs';
  s.eq([say({ compiled: a.compiled }), say({ compiled: null }), say({})], ['nothing', 'nothing', 'nothing'], 'the right one is taken, and none at all');
  s.eq(say({ compiled: b.compiled }), 'compiled: compiled: this game.wasm was made from another source' + again, 'a game.wasm of another source is refused in words');
  s.eq(say({ source: a.source + ' ', compiled: a.compiled }), 'compiled: compiled: this game.wasm was made from another source' + again, 'one space more in the source');
  s.eq(say({ compiled: notes(a.wasm, 8, 1) }), 'compiled: compiled: this game.wasm was made for another build of the engine (ember_window.wasm)' + again, 'one of another build');
  s.eq(say({ compiled: notes(a.wasm, 4, 1) }), 'compiled: compiled: this game.wasm was made by another version of the engine' + again, 'one of another version');
  s.eq([say({ compiled: notes(a.wasm, 72, 16) }), say({ compiled: notes(a.wasm, 88, 255) })], new Array(2).fill('compiled: compiled: this game.wasm is damaged' + again), 'damaged notes');
  const smaller = (wasm) => { const o = Buffer.from(wasm), at = o.lastIndexOf('EWGM') + 96; o.writeUInt32LE(o.readUInt32LE(at) - 16, at); return mod(closed(o)); }, moved = (wasm) => { const o = Buffer.from(wasm), at = o.lastIndexOf('EWGM') + 112; o.writeInt32LE(o.readInt32LE(at) + 1, at); return mod(closed(o)); };
  s.eq([say({ compiled: smaller(a.wasm) }), say({ compiled: moved(a.wasm) })], new Array(2).fill('compiled: compiled: this game.wasm is damaged' + again), 'notes with another size of the globals, or another function');
  // every byte of the notes, a bit changed: refused, whatever it says (a letter of a text, a line of a trap, the place of the globals)
  const small = 'global n: i64;\n@on_step fn t() {\n  n += 3; trace("hello");\n  assert(n < 9, "the end");\n}', sw = Buffer.from(await made(small)), from = sw.lastIndexOf('EWGM'), taken = [], turned = (w, i) => { const o = Buffer.from(w); o[i] ^= 1 << (i % 8); return mod(o); };
  for (let i = from; i < sw.length; i++) if (!code(() => engine.start({ source: small, seed: 1, compiled: turned(sw, i) }).destroy()).startsWith('compiled: ')) taken.push(i - from);
  s.eq(taken, [], `every one of the ${sw.length - from} bytes of the notes changed: refused`);
  s.eq([say({ compiled: module }), say({ compiled: mod(Uint8Array.of(0, 97, 115, 109, 1, 0, 0, 0)) })], new Array(2).fill('compiled: compiled: this module is no game that ember_window_compile.mjs has made'), 'another module');
  s.eq(['game.wasm', a.wasm, WebAssembly.compile(a.wasm), {}].map((v) => say({ compiled: v }).startsWith('use: compiled: a compiled WebAssembly.Module, the game.wasm')), new Array(4).fill(true), 'what is no module');
  s.eq(say({ Compiled: a.compiled }).slice(0, 4), 'use:', 'the option in other letters');
  const run = engine.start({ source: a.source, seed: 1 }); run.step(); const log = run.takeLog(); run.destroy();
  s.eq([code(() => engine.replay({ source: a.source, seed: 1, log, compiled: b.compiled })).slice(0, 9), engine.replay({ source: a.source, seed: 1, log, compiled: a.compiled }).reasonName], ['compiled:', 'NOT_FINISHED'], 'a replay throws for a wrong game.wasm: it is the server\'s mistake and never a verdict on the run');
  s.eq(code(() => engine.replay({ source: a.source, seed: 1, log, compiled: smaller(a.wasm) })), 'compiled: compiled: this game.wasm is damaged' + again, 'also for one that is damaged where only the source tells');
  const stale = 'global n: i64;\n@on_step fn t() { n += 2; result(0, n); }', wasm = await made(stale.replace('+= 2', '+= 3')), before = engine.memoryBytes();
  for (let i = 0; i < 300; i++) code(() => engine.start({ source: stale, seed: 1, compiled: mod(wasm) })); s.eq(engine.memoryBytes(), before, '300 refusals of 300 modules take no memory');
  const f = await faulty(), old = mod(await f.made(stale.replace('+= 2', '+= 3'))), game = { source: stale, seed: 1, compiled: old, records: idle(3) };
  s.eq(code(() => playBoth([f.engine, f.engine], game)).slice(0, 9), 'compiled:', 'the engine with the switches refuses it too'); f.fault('game_fits_all');
  s.control([playBoth([f.engine, f.engine], game).problem].filter((p) => p !== ''), 'a stale game.wasm that is taken gives another game'); f.fault(null);
  const word = Buffer.from(await f.made(small)), one = turned(word, word.lastIndexOf('hello')), dull = () => playBoth([f.engine, f.engine], { source: small, seed: 1, compiled: one, records: idle(3) });
  s.eq(code(dull).slice(0, 9), 'compiled:', 'a changed letter of a text is refused by the engine with the switches too'); f.fault('game_sum_unseen'); s.control([dull().problem].filter((p) => p !== ''), 'the sum of the notes not looked at: another text'); f.fault(null);
}

// The engine has no memory for something that a native wanted: MEMORY, no verdict on the run, on both ways.
export async function memoryTests(s) {
  const f = await faulty(), source = '@on_step fn t() { if (step() == 3) { trace("x"); } if (step() == 5) { finish(1); } }', compiled = mod(await f.made(source)), run = f.engine.start({ source, seed: 1 }); while (run.step() === 0); const log = run.takeLog(); run.destroy();
  const ask = (how) => { const r = f.engine.replay({ source, seed: 1, log, ...how }); return [r.reasonName, r.steps, r.diagnostics.map((d) => `${d.kind} ${d.text}`)]; };
  s.eq([ask({}), ask({ compiled })], new Array(2).fill(['OK', 5, []]), 'a run that has the memory');
  f.fault('native_no_memory'); const want = ['MEMORY', 3, ['internal @on_step: out of memory']];
  s.eq([ask({}), ask({ compiled })], [want, want], 'a native without memory: MEMORY and no verdict, interpreted and compiled');
  f.fault('host_exception_traps'); s.control([ask({}), ask({ compiled })].filter((r) => r[0] === 'TRAP').map((r) => r[2].join()).filter((_, i, l) => l.length === 2), 'the same taken for a trap of the game'); f.fault(null);
  s.eq([ask({}), ask({ compiled })], new Array(2).fill(['OK', 5, []]), 'and the engine goes on');
  // the same through memory.mjs, which the Worker and the page run too
  const files = await memoryFiles(), j = JSON.parse(files['memory.json']), a = await memoryAnswers({ createEngine: api.createEngine, faults: mod(files['ew_faults.wasm']), compiled: mod(files['memgame.wasm']), ...j });
  s.eq(memoryFindings(a), { open: true, noMemory: true, after: true, caught: true }, 'memory.mjs in Node: the answers of both ways, with the fault off, on, and the exception that is found');
}

const REFUSED = {
  'try and catch': ['fn f() -> i64 {\n  try { return g(step()); } catch (e) { return 2; }\n}\nfn g(n: i64) -> i64 { if (n > 3) { throw 5; } return n; }\n@on_step fn t() { result(0, f()); }', 2, 'try, catch and throw are not in compiled code'],
  throw: ['@on_step fn t() {\n  if (step() > 3) {\n    throw 5;\n  }\n}', 3, 'try, catch and throw are not in compiled code'],
  lambda: ['fn f(g: fn(i64) -> i64) -> i64 { return g(1); }\n@on_step fn t() {\n  result(0, f(fn(x: i64) -> i64 { return x; }));\n}', 3, 'a lambda (a function written as a value) is not in compiled code; a function with a name and & is'],
};
export async function refusedTests(s) {
  for (const [name, [source, line, words]] of Object.entries(REFUSED)) {
    const m = await make(source), engine = await api.createEngine({ module });
    s.eq([m.wasm, m.diagnostics.filter((d) => d.kind === 'compiled').some((d) => d.line === line && d.text === words), code(() => engine.start({ source, seed: 1 }).destroy())], [null, true, 'nothing'], `${name}: no game.wasm, its line and why; the interpreter plays it`);
    if (!m.diagnostics.some((d) => d.line === line && d.text === words)) console.log('     ' + JSON.stringify(m.diagnostics));
  }
  const bad = await make('@on_step fn t() {\n  nothing_like_it();\n}');
  s.eq([bad.wasm, bad.diagnostics[0].kind, bad.diagnostics[0].line], [null, 'sema', 2], 'a source with an error gives the error');
  const huge = await make('global a: i64[131000];\n@on_step fn t() { let mut b: i64[60000]; let mut c: i64[70000]; b[step()] = 1; c[step()] = 2; a[1] = b[1] + c[1]; }');
  s.ok(huge.wasm === null && huge.diagnostics.length > 0, 'arrays that do not fit: ' + JSON.stringify(huge.diagnostics.map((d) => d.text)));
}

/** What memoryAnswers must give, in any place: the fault off, a native without memory (no verdict), and the exception taken for a trap (the control: found). */
export function memoryFindings(a) {
  const ok = new Array(2).fill(['OK', 5, []]), want = new Array(2).fill(['MEMORY', 3, ['internal @on_step: out of memory']]);
  return { open: JSON.stringify(a.open) === JSON.stringify(ok), noMemory: JSON.stringify(a.noMemory) === JSON.stringify(want), after: JSON.stringify(a.after) === JSON.stringify(ok), caught: a.taken.every((r) => r[0] === 'TRAP') };
}
/** The files that a place without a disk needs for it: the engine with the faults, the game made for it, and the source with a played run. Name -> bytes. */
export async function memoryFiles() {
  const dist = (f) => fs.readFileSync(path.join(DIST, '..', f)), f = await faulty(), source = MEMORY_GAME, wasm = await f.made(source);
  const run = f.engine.start({ source, seed: 1, compiled: mod(wasm) }); while (run.step() === 0); const log = Buffer.from(run.takeLog()).toString('hex'); run.destroy();
  return { 'ew_faults.wasm': dist('ew_faults.wasm'), 'memgame.wasm': Buffer.from(wasm), 'memory.json': Buffer.from(JSON.stringify({ source, log })) };
}
