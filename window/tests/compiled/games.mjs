// games.mjs - the games that are played both ways, in Node; the Worker and the page get them as data and finished modules. The two games of tests/games use lambdas, try and
// throw, which compiled code does not have: `plain` puts a plain line in the place of each, and everything else they are made of stays.
import fs from 'node:fs';
import path from 'node:path';
import { DIST, api, module, proofData, text } from '../wasm/data.mjs';
import { readSample, readSteps, stepsOfLog } from '../wasm/proof.mjs';
import { sampleGame } from './both.mjs';
import { LIMITS, numbersOf, playRoom } from '../../sample/rooms.mjs';

const { createEngine, KEYS } = api;
export const { compileGame, sameBothWays } = await import(path.join(DIST, 'ember_window_compile.mjs'));
export const compiler = await WebAssembly.compile(fs.readFileSync(path.join(DIST, 'ember_window_compile.wasm')));

/** source -> { wasm, diagnostics } */
export const make = (source) => compileGame({ engine: module, compiler, source });
/** source -> the bytes; an error when there are none */
export async function made(source, name = 'a game') {
  const m = await make(source);
  if (m.wasm === null) throw new Error(`${name} was not compiled: ${JSON.stringify(m.diagnostics)}`);
  return m.wasm;
}

const PLAIN = {
  numbers: [
    [/fn risky\(n: i64\)[^\n]*\n/, 'fn risky(n: i64) -> i64 { defer note(n); if (n % 3 == 0) { return n * 7; } return n; }\n'],
    [/fn try_it\(n: i64\) -> i64 \{\n[^\n]*\n[^\n]*\n\}\n/, 'fn try_it(n: i64) -> i64 { let e: Err = Err::Bad { code: n * 7, f: 0.5 * (n as f64) }; match (e) { Err::Bad { code, f } => { acc += f; return code + risky(n); } } return -1; }\n'],
    [/fn try_any\(n: i64\)[^\n]*\n/, 'fn try_any(n: i64) -> i64 { let mut r: i64 = 0; r = try_it(n); return r; }\n'],
    [/let g = fn\[&cap_\][^\n]*\n[^\n]*\n/, 'let g = &add; cap_ += 7;\n    tot += g(3, s) + g(4, cap_) + cap_;\n'],
  ],
  texts: [
    [/fn thrower\(n: i64\) -> i64 \{\n[^\n]*\n[^\n]*\n\}\n/, 'fn thrower(n: i64) -> i64 { defer note(n); if (n > 6) { return n * 2; } return n > 4 ? -n : n; }\nfn xor7(a: i64, b: i64) -> i64 { return a ^ (b * 7); }\n'],
    [/sum \+= fold\(vs, fn\(a: i64, b: i64\)[^\n]*\n/, 'sum += fold(vs, &mix) + fold(vs, &xor7);\n'],
    [/try \{ sum \+= thrower\(s % 9\); \} catch \(e\) \{ sum -= e; \}/, 'sum += thrower(s % 9);'],
  ],
};
export function plain(name, source) {
  for (const [what, by] of PLAIN[name]) {
    if (!what.test(source)) throw new Error(`tests/games/${name}.ember has no ${what} any more: look at PLAIN in tests/compiled/games.mjs`);
    source = source.replace(what, by);
  }
  return source;
}

const wild = (n) => Array.from({ length: n }, (_, i) => ({ keys: i % 7 < 3 ? [26] : i % 5 ? [7, 4] : [], mouseX: (i * 37) % 1000 - 500, mouseY: (i * 13) % 600 - 300, buttons: i % 3 ? 1 : 0, wheel: i % 40 === 0 ? 1 : 0, mouseIn: true, focused: true }));

/** Three rooms of sample/rooms.ember, played by its own player: three games with other params and one module. `of` names the game whose module it is. */
export async function rooms() {
  const source = text('sample/rooms.ember'), wasm = await made(source, 'rooms'), compiled = await WebAssembly.compile(wasm), engine = await createEngine({ module });
  return [1, 2, 3].map((room) => {
    const params = numbersOf(room, { hearts: 5, weapon: room - 1, damage: room, speed: 4 }), seed = room * 7919, r = playRoom(engine, { source }, { seed, params }, KEYS);
    return { name: 'room' + room, of: 'room1', source, wasm, compiled, seed, params, limits: { steps: LIMITS.steps, workStep: LIMITS.workStep }, records: stepsOfLog(r.log), expect: { steps: r.steps, stateHash: r.stateHash } };
  });
}

/** The sample with the run that was played in its page, the two speed games, the two games with whatever could come out differently, and three rooms with one module. */
export async function games() {
  const d = proofData(), out = [];
  const add = async (game) => { const wasm = await made(game.source, game.name); out.push({ ...game, wasm, compiled: await WebAssembly.compile(wasm) }); };
  await add(sampleGame(readSample(d.sample), d.sampleSource));
  for (const [name, file] of [['game200', 'tests/native/game200.ember'], ['simple200', 'tests/native/simple200.ember']]) await add({ name, source: text(file), seed: 5, records: wild(1500) });
  for (const g of readSteps(d.steps).filter((x) => PLAIN[x.name])) await add({ name: g.name, source: plain(g.name, d.stepGames[g.name]), seed: g.seed, records: stepsOfLog(g.log) });
  return [...out, ...await rooms()];
}
