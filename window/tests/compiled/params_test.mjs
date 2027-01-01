// Params and compiled games: one game.wasm, made from the source alone, plays every list as the interpreter does, whoever plays beside it. The engine with the switches for faults is the
// control: numbers that belong to the run that began last, a replay that does not look at them.
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { DIST, WINDOW, api, module } from '../wasm/data.mjs';
import { SEES, sumOf } from '../wasm/params_test.mjs';
import { rooms, made } from './games.mjs';
import { begin, playBoth } from './both.mjs';
import { faulty, mod } from './compiled_test.mjs';

const KEYS = api.KEYS, idle = (n) => Array.from({ length: n }, (_, i) => (i === n - 1 ? { keys: [KEYS.Escape] } : { mouseX: i }));

/** Four runs, compiled and interpreted in turns, each with a list of its own; gives the ones that see another's. */
function inTurns(engine, compiled) {
  const lists = [[1, 2, 3], [9007199254740993n], [], [1, 2, 4], new Array(4096).fill(-3), [3, 2, 1]], bad = [], runs = lists.map((params, k) => engine.start({ source: SEES, seed: 1, params, compiled: k % 3 === 2 ? null : compiled }));
  for (let i = 1; i <= 40; i++) for (const [k, r] of runs.entries()) { r.step(); if ((i + k) % 3 === 0) r.draw(0, 1, 1); const got = r.results().slice(0, 3).join(' '), want = `${i} ${lists[k].length} ${sumOf(lists[k])}`; if (got !== want) bad.push(`run ${k} after step ${i}: ${got}, wanted ${want}`); }
  for (const r of runs) r.destroy();
  return bad;
}

export async function paramsCompiledTests(s) {
  const engine = await api.createEngine({ module }), sees = mod(await made(SEES));
  const [a, b] = await rooms();
  {
    const first = playBoth([engine, engine], a), second = playBoth([engine, engine], b);        // after every step: status, work, state hash, results, messages, sounds, pictures; then the log and both ways of playing it again
    const log = (() => { const r = engine.start({ source: a.source, seed: a.seed, params: a.params, limits: a.limits, compiled: a.compiled }); for (const i of a.records) r.step(i); const l = r.takeLog(); r.destroy(); return l; })();
    const replay = (params, compiled) => engine.replay({ source: a.source, seed: a.seed, params, limits: a.limits, log, compiled }).reasonName;
    s.eq([a.compiled === b.compiled, a.params.join() !== b.params.join(), a.params.length, first.problem, second.problem, first.steps > 60 && second.steps > 60, [null, a.compiled].map((c) => [replay(a.params, c), replay(b.params, c)])],
      [true, true, 21, '', '', true, [['OK', 'PARAMS'], ['OK', 'PARAMS']]], 'one compiled game plays two different lists with the same results as the interpreter, and a log made with one list is refused with the other');
  }
  const sample = spawnSync(process.execPath, [path.join(WINDOW, 'sample/rooms.mjs')], { encoding: 'utf8', env: { ...process.env, EW_DIST: DIST } });
  s.ok(sample.status === 0 && /^room 1 \[480 270 5 .*\]: \d+ s, a log of \d+ bytes, checked in .*: \d+ points, \d+ hearts, /.test(sample.stdout), `sample/rooms.mjs plays room after room with one game.wasm and its server counts them (${sample.stdout.trim().split('\n').length})`, sample.stdout + sample.stderr);
  const bad = []; for (const params of [undefined, [0], new Array(4096).fill(5), [2n ** 63n - 1n, -(2n ** 63n)], new Int32Array([4, 5])]) { const r = playBoth([engine, engine], { source: SEES, seed: 1, params, compiled: sees, records: idle(20) }, { pictures: 1 }); if (r.problem || r.steps !== 20) bad.push(`${params && params.length}: ${r.problem || r.steps}`); }
  s.eq(bad, [], 'none, one, 4096 and the largest: the same both ways, pictures too');
  const trap = '@entry fn e() {\n  trace("x");\n}\n@on_step fn t() {\n  result(0, param(step() * 2));\n}\n@on_draw fn d() {\n  num(param(9));\n}', t = { source: trap, seed: 1, params: [1, 2, 3], compiled: mod(await made(trap)) }, r = playBoth([engine, engine], { ...t, records: idle(4) }, { pictures: 1 }), x = begin(engine, t).run; x.step(); const drawn = x.draw(0, 1, 1); x.step();
  s.eq([r.problem, r.steps, drawn, x.diagnostics().map((d) => `${d.kind} ${d.line}: ${d.text}`)], ['', 2, null, ['trap 5: @on_step: illegal instruction: param(4): the run has 3 params, numbers 0 to 2', 'draw 8: @on_draw: illegal instruction: param(9): the run has 3 params, numbers 0 to 2']], 'outside the list: the same trap with the same line, in a step and in a picture'); x.destroy();
  s.eq(inTurns(engine, sees), [], 'six runs with six lists in one engine, two of them interpreted, a step of each in turns');

  const f = await faulty(), own = mod(await f.made(SEES)); s.eq(inTurns(f.engine, own), [], 'the same with the switches for faults, all off');
  f.fault('params_shared'); s.control(inTurns(f.engine, own), 'one place for the params of all runs'); f.fault(null);
  // @on_draw alone: two runs that have not played a step, and the picture of the first says whether it sees what @entry saw (green) or another's numbers (red)
  const colour = () => { const list = [[1, 2], [7, 7, 7]].map((params) => f.engine.start({ source: SEES, seed: 1, params, compiled: own })), p = list[0].draw(0, 1, 1).words[1].toString(16); for (const r of list) r.destroy(); return p; };
  s.eq(colour(), 'ff00ff00', 'param() in @on_draw gives the run\'s own numbers, before its first step too'); f.fault('params_shared'); s.control([colour()].filter((p) => p !== 'ff00ff00'), '@on_draw that reads another run\'s params'); f.fault(null);
  const log = (() => { const q = f.engine.start({ source: SEES, seed: 1, params: [1, 2], compiled: own }); for (const i of idle(9)) q.step(i); const l = q.takeLog(); q.destroy(); return l; })(), other = () => f.engine.replay({ source: SEES, seed: 1, params: [1, 3], log, compiled: own }).reasonName;
  s.eq(other(), 'PARAMS', 'a log of another list, compiled'); f.fault('params_unseen'); s.control([other()].filter((n) => n !== 'PARAMS'), 'a replay that does not compare the params'); f.fault(null);
}
