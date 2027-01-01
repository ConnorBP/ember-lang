// The params of a run through the built module and its loader: what start and replay take and what they refuse in words, that they are the caller's numbers at the moment of the call
// and nothing else, every kind of difference between a log and the caller's list, none and the most there may be, runs with different lists in turns, and no memory lost.
// How compiled games have them: tests/compiled/params_test.mjs. The bytes of the log and of the hash: proof.mjs and log_test.mjs, against the second implementation.
import fs from 'node:fs';
import path from 'node:path';
import { DIST, api, module } from './data.mjs';
import { paramsOfLog, stepsOfLog } from './proof.mjs';

const { createEngine, EmberWindowError, KEYS } = api;
// every phase reads all of them; result 0 counts the steps in which they were what @entry saw, and the picture shows whether @on_draw sees them too
export const SEES = `global seen: i64; global good: i64;
fn sum() -> i64 { let mut s: i64 = params(); for (let mut i: i64 = 0; i < params(); i += 1) { s = s * 31 + param(i); } return s; }
@entry fn e() { seen = sum(); }
@on_step fn t() { if (sum() == seen) { good += 1; } result(0, good); result(1, params()); result(2, seen % 1000003); if (key(KEY_ESCAPE)) { finish(1); } }
@on_draw fn d() { let s = sum(); let n = seen % 1000003; cls(s == seen ? 0x00ff00ff : 0xff0000ff); num(n); num(params()); }`;
const said = (f) => { try { f(); return 'nothing'; } catch (e) { return e instanceof EmberWindowError ? `${e.code}: ${e.message}` : 'another error: ' + e; } };
/** What SEES has to put into result 2. */
export const sumOf = (list) => Number(list.reduce((s, v) => BigInt.asIntN(64, s * 31n + BigInt(v)), BigInt(list.length)) % 1000003n);
/** Plays SEES for `steps` steps with a picture between; what it says, as text. */
function look(engine, params, steps = 5, more = {}) { const r = engine.start({ source: SEES, seed: 1, params, ...more }); for (let i = 0; i < steps; i++) { r.step(); r.draw(0, 1, 1); } const p = r.draw(0, 1, 1), out = [...r.results().slice(0, 3), p === null ? 'no picture' : p.words[1].toString(16)].join(' '); r.destroy(); return out; }
const right = (list, steps = 5) => `${steps} ${list.length} ${sumOf(list)} ff00ff00`;

const WRONG = {
  'a fraction': [[1, 2, 3, 1.5], 'params[3] is 1.5: whole numbers only'], 'NaN': [[NaN], 'params[0] is NaN: whole numbers only'], 'no end': [[1, -Infinity], 'params[1] is -Infinity: whole numbers only'],
  'a text': [['5'], 'params[0] is "5": whole numbers only'], 'true': [[0, true], 'params[1] is true: whole numbers only'], 'null in it': [[null], 'params[0] is null: whole numbers only'], 'a hole': [[1, , 3], 'params[1] is undefined: whole numbers only'],
  'a list in it': [[[1]], 'params[0] is an object: whole numbers only'], 'an object in it': [[{ valueOf: () => 1 }], 'params[0] is an object: whole numbers only'], 'a symbol': [[Symbol('x')], 'params[0] is Symbol(x): whole numbers only'],
  '2^53 as a number': [[2 ** 53], 'params[0] is 9007199254740992: a whole number beyond 2^53 - 1 has to be a bigint (such as 9007199254740993n)'], '-2^60 as a number': [[1, -(2 ** 60)], 'params[1] is -1152921504606847000: a whole number beyond 2^53 - 1 has to be a bigint (such as 9007199254740993n)'],
  '2^63': [[2n ** 63n], 'params[0] is 9223372036854775808: it does not fit 64 bits'], 'below -2^63': [[0, 0, -(2n ** 63n) - 1n], 'params[2] is -9223372036854775809: it does not fit 64 bits'],
  'too many': [new Array(4097).fill(0), 'params: 4097 numbers, and a run takes at most 4096'], 'too many, 64 bits': [new BigInt64Array(5000), 'params: 5000 numbers, and a run takes at most 4096'],
  'a number': [5, 'params: an array of whole numbers (or a BigInt64Array or an Int32Array)'], 'a text instead': ['123', 'params: an array of whole numbers (or a BigInt64Array or an Int32Array)'], 'an object': [{ 0: 1, length: 1 }, 'params: an array of whole numbers (or a BigInt64Array or an Int32Array)'],
  'a Set': [new Set([1]), 'params: an array of whole numbers (or a BigInt64Array or an Int32Array)'], 'fractions of 64 bits': [new Float64Array(2), 'params: an array of whole numbers (or a BigInt64Array or an Int32Array)'], 'bytes': [new Uint8Array(2), 'params: an array of whole numbers (or a BigInt64Array or an Int32Array)'],
  'a length that is none': [new Proxy([1], { get: (t, k) => (k === 'length' ? 1.5 : t[k]) }), 'params: 1.5 numbers, and a run takes at most 4096'],
};

/** Every list of WRONG, given to both; gives the ones that are not refused in the right words. */
function notRefused(engine, E) {
  const game = { source: SEES, seed: 1 }, out = [], code = (f) => { try { f(); return 'nothing'; } catch (e) { return e instanceof E ? `${e.code}: ${e.message}` : 'another error: ' + e; } };
  for (const [what, [list, want]] of Object.entries(WRONG)) for (const [how, f] of [['start', () => engine.start({ ...game, params: list }).destroy()], ['replay', () => engine.replay({ ...game, params: list, log: new Uint8Array(0) })]]) { const got = code(f); if (got !== 'use: ' + want) out.push(`${how}, ${what}: ${got}`); }
  return out;
}
/** Many runs with many params one after another; gives how much memory they have taken beyond the first twenty. */
function memoryOf(engine, rounds) {
  const many = new Array(4096).fill(1), game = { source: SEES, seed: 1 }; let steady = 0;
  for (let i = 0; i < rounds; i++) { look(engine, many, 1); engine.replay({ ...game, params: many, log: new Uint8Array(200) }); said(() => engine.start({ ...game, params: [0.5] })); if (i === 20) steady = engine.memoryBytes(); }
  return engine.memoryBytes() - steady;
}
/** ember_window.mjs with a guard taken away. */
async function without(from, to) {
  const built = fs.readFileSync(path.join(DIST, 'ember_window.mjs'), 'utf8'); if (!built.includes(from)) throw new Error('the control does not fit ember_window.mjs any more: ' + from);
  return import('data:text/javascript;base64,' + Buffer.from(built.replace(from, to)).toString('base64'));
}

/** What a page or a server may do with its list around a call; gives what went wrong. */
async function meddle({ createEngine: create, EmberWindowError: E }) {
  const engine = await create({ module }), wrong = [], said = (f) => { try { return f(); } catch (e) { return e instanceof E ? `${e.code}: ${e.message}` : 'another error: ' + e; } }, eq = (what, got, want) => { if (got !== want) wrong.push(`${what}: ${got}, wanted ${want}`); };
  for (const [what, list, change] of [['an array', [1, 2, 3], (l) => { l[0] = 9; l.push(4); }], ['64 bits', new BigInt64Array([1n, 2n, 3n]), (l) => l.fill(7n)], ['32 bits', new Int32Array([1, 2, 3]), (l) => structuredClone(l.buffer, { transfer: [l.buffer] })]]) {
    const r = engine.start({ source: SEES, seed: 1, params: list }); r.step(); change(list); for (let i = 0; i < 4; i++) r.step(); eq(`${what} changed after the start`, r.results().slice(0, 3).join(' '), `5 3 ${sumOf([1, 2, 3])}`);
    eq(`${what}: what stands in the log`, paramsOfLog(r.takeLog()).join(), '1,2,3'); r.destroy();
  }
  // each value is read once, and what reading it does to the engine (a run started, its memory grown) changes nothing
  let reads = 0; const held = [], before = engine.memoryBytes(), sly = new Proxy([5, 6], { get: (t, k) => { if (k === '1') { reads++; while (engine.memoryBytes() < before + 2097152) held.push(engine.start({ source: SEES, seed: 2, params: [8, 8] })); return reads > 1 ? 'no number' : 6; } return t[k]; } });
  eq('a list that answers only once', said(() => look(engine, sly)), right([5, 6])); eq('reads of a value', String(reads), '1'); for (const r of held) r.destroy();
  const given = new Int32Array([1, 2]); structuredClone(given.buffer, { transfer: [given.buffer] });
  eq('a list whose buffer was given away', said(() => look(engine, given)), 'use: params: the buffer of this list was given away or made smaller');
  if (ArrayBuffer.prototype.resize) { const b = new ArrayBuffer(32, { maxByteLength: 32 }), cut = new BigInt64Array(b, 8, 2); b.resize(8); eq('a list beyond the end of its buffer', said(() => look(engine, cut)), 'use: params: the buffer of this list was given away or made smaller'); }
  // reading the list may run code of the caller's, and that may give the source away
  const text = new TextEncoder().encode(SEES), thief = [1]; Object.defineProperty(thief, 0, { get: () => { structuredClone(text.buffer, { transfer: [text.buffer] }); return 1; } });
  eq('a list that gives the source away', said(() => engine.start({ source: text, seed: 1, params: thief })), 'use: source: its buffer was given away');
  return wrong;
}

export async function paramsTests(s) {
  const engine = await createEngine({ module }), game = { source: SEES, seed: 1 };
  const LISTS = { 'none': [], 'one': [5], 'whole numbers': [3, 0, -12, 7], 'the edges': [0, -0, 2 ** 53 - 1, -(2 ** 53) + 1, 2n ** 63n - 1n, -(2n ** 63n), 9007199254740993n], '4096': Array.from({ length: 4096 }, (_, i) => i * i - 70000), 'numbers and bigints': [1, 2n, -3, -4n] };
  for (const [what, list] of Object.entries(LISTS)) s.eq(look(engine, list), right(list), `params, ${what}: the same in @entry, @on_step and @on_draw`);
  s.eq([look(engine, new BigInt64Array([1n, -(2n ** 63n)])), look(engine, new Int32Array([1, -2147483648, 3])), look(engine, undefined), look(engine, null), look(engine, new Int32Array(0))], [right([1n, -(2n ** 63n)]), right([1, -2147483648, 3]), right([]), right([]), right([])], 'a BigInt64Array, an Int32Array, nothing, null');
  s.eq(notRefused(engine, EmberWindowError), [], `${Object.keys(WRONG).length} wrong lists: start and replay refuse each with the place and the value`);
  for (const [what, from, to] of [['a number that is none', '} else if (Number.isSafeInteger(v)) out[i] = BigInt(v);', '} else if (true) out[i] = BigInt(Math.trunc(Number(v)) || 0);'], ['a bigint of more than 64 bits', 'if (BigInt.asIntN(64, v) !== v)', 'if (false)'], ['more than 4096', 'if (!whole(count, 0, MOST_PARAMS))', 'if (false)']]) {
    const loose = await without(from, to); let found; try { found = notRefused(await loose.createEngine({ module }), loose.EmberWindowError); } catch (e) { found = [String(e)]; } s.control(found, 'a loader that lets it pass: ' + what);
  }
  s.eq(said(() => engine.start({ ...game, param: [1] })), "use: start: there is no option 'param'; it is written 'params'", 'param instead of params');
  s.eq(await meddle(api), [], 'the numbers are those of the moment of the call: the list may change, be read only once, or be gone afterwards');
  for (const [what, from, to] of [['it reads a value twice', 'const v = given[i];', 'let v = given[i]; v = given[i];'], ['a buffer that was given away is an empty list', "throw wrong('params: the buffer of this list was given away or made smaller');", ''], ['a source that is gone is played', "if (bytes === null) throw wrong('source: its buffer was given away');", '']]) s.control(await meddle(await without(from, to)), 'a loader without care for the list: ' + what);
  // the trap outside the list, in words
  const outside = (params, at) => { const r = engine.start({ source: `@on_step fn t() {\n  result(0, param(${at}));\n}`, seed: 1, params }); r.step(); const d = r.diagnostics(); r.destroy(); return d.map((x) => `${x.kind} ${x.line}:${x.column} ${x.text}`).join(); };
  s.eq([outside([1, 2, 3], 'step() + 2'), outside([7], '-step()'), outside(undefined, 'step() - 1')], ['trap 2:13 @on_step: illegal instruction: param(3): the run has 3 params, numbers 0 to 2', 'trap 2:13 @on_step: illegal instruction: param(-1): the run has 1 param, number 0', 'trap 2:13 @on_step: illegal instruction: param(0): the run has 0 params'], 'param() outside the list is a trap that names the number and how many there are');

  // the log: what is written is what was given; a replay with any other list is refused before anything is played
  const play = (params) => { const r = engine.start({ ...game, params }); for (let i = 0; i < 30; i++) r.step({ mouseX: i, keys: i === 29 ? [KEYS.Escape] : [] }); const out = { log: r.takeLog(), hash: r.stateHash() }; r.destroy(); return out; };
  const list = [3, 0, 12, -7, 9007199254740993n, 4], run = play(list), none = play(undefined), ask = (params, more = {}) => { const r = engine.replay({ ...game, params, log: run.log, ...more }); return r.steps || r.units || r.stateHash ? `${r.reasonName} after ${r.steps} steps` : r.reasonName; };
  s.eq([ask(list), paramsOfLog(run.log).map(String), run.log.length - none.log.length], ['OK after 30 steps', list.map(String), 48], 'the log records the numbers, 8 bytes each, and is played again with the same list');
  const others = { 'of another run': [1, 2, 3], 'one changed': list.with(3, -8), 'one fewer': list.slice(0, 5), 'one more': [...list, 0], 'in another order': [0, 3, ...list.slice(2)], 'none': undefined, 'the most': new Array(4096).fill(3), 'the number next to it': list.with(4, 9007199254740992n) };
  const refused = Object.fromEntries(Object.entries(others).map(([what, o]) => [what, ask(o)])); s.eq(refused, Object.fromEntries(Object.keys(others).map((k) => [k, 'PARAMS'])), 'a log is refused as PARAMS when the caller has another list, and nothing of it was played');
  s.eq([ask([1], { anyEngine: true }), ask([1], { seed: 2 }), ask([1], { source: SEES + ' ' }), engine.replay({ ...game, params: list, log: none.log }).reasonName], ['PARAMS', 'SEED', 'SOURCE', 'PARAMS'], 'also with anyEngine; another seed or source is said first; a log without params too');
  const most = play(new Array(4096).fill(-1)); s.ok(most.log.length > 32868 && engine.replay({ ...game, params: new Array(4096).fill(-1), log: most.log }).ok, `4096 params: a log of ${most.log.length} bytes that is played again`);
  const tight = engine.start({ ...game, params: list, limits: { logBytes: 147 } }); s.eq([tight.step(), tight.steps()], [5, 0], 'they count towards logBytes: with no room behind them the first step is not played (status 5)'); tight.destroy();
  const same = engine.start({ source: '@on_step fn t() { result(0, param(0)); }', seed: 1, params: [5, 1] }), twin = engine.start({ source: '@on_step fn t() { result(0, param(0)); }', seed: 1, params: [5, 2] }); same.step(); twin.step();
  s.ok(same.results().join() === twin.results().join() && same.stateHash() !== twin.stateHash(), 'two lists that lead to the same globals and results are two states'); same.destroy(); twin.destroy();

  // in turns, with the memory growing between; then no memory lost
  const lists = [[1, 2, 3], undefined, [-5], new Array(4096).fill(9), [1, 2, 4], list], runs = lists.map((params) => engine.start({ ...game, params })), off = [], grown = [];
  for (let i = 1; i <= 60; i++) for (const [k, r] of runs.entries()) { r.step(); if ((i + k) % 4 === 0) r.draw(0, 1, 1); if (i % 20 === 0) grown.push(engine.start({ ...game, params: [i] })); const got = r.results().slice(0, 3).join(' '), want = `${i} ${(lists[k] ?? []).length} ${sumOf(lists[k] ?? [])}`; if (got !== want) off.push(`${k} after step ${i}: ${got}, wanted ${want}`); }
  s.eq(off.slice(0, 3), [], `${runs.length} runs with different params in one engine, a step of each in turns, drawn between`); for (const r of [...runs, ...grown]) r.destroy();
  s.eq(memoryOf(engine, 1500), 0, '1500 runs and 1500 refusals with 4096 params one after another (96 MB of numbers) take no more memory');
  s.control([memoryOf(await (await without(' this.free(list); }', ' }')).createEngine({ module }), 600)].filter((n) => n > 0), 'a loader that keeps the numbers');
}
