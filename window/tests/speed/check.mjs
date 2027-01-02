// A check of a run, as a server does it: what the first one costs in a process or an isolate that has just started, with and without a warm-up before it, and what every later
// one costs. Numbers, no verdict. run.mjs prints them; `node check.mjs child FILE` is the process that has just started.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath, pathToFileURL } from 'node:url';
import tidy from '../../../tools/test_tmp/tidy.cjs';

const here = (f) => fileURLToPath(new URL(f, import.meta.url)), ms = (v) => (v < 10 ? v.toFixed(2) : v.toFixed(0)) + ' ms', least = (l) => Math.min(...l), middle = (l) => [...l].sort((a, b) => a - b)[l.length >> 1];
const PROCESSES = 7, STARTS = 3;

/** One check; the engine is the built one. g: { source, seed, params, limits, log }, all plain data. */
export const check = (engine, g, compiled) => { const r = engine.replay({ source: g.source, seed: g.seed, params: g.params, limits: g.limits, log: g.bytes, compiled, anyEngine: true }); if (!r.ok) throw new Error(g.name + ': ' + r.reasonName); return r; };
/** What the README says to do when a server starts, before the first request: one step of the game, recorded and checked. */
export function warm(engine, { source, params, limits }, compiled) {
  const run = engine.start({ source, seed: 0, params, limits, compiled }); run.step();
  engine.replay({ source, seed: 0, params, limits, log: run.takeLog(), compiled }); run.destroy();
}

async function child(file) {
  const { dist, game: g, warmed } = JSON.parse(fs.readFileSync(file, 'utf8')); g.bytes = Uint8Array.from(Buffer.from(g.log, 'hex'));
  const { createEngine } = await import(pathToFileURL(path.join(dist, 'ember_window.mjs')).href), load = async (f) => WebAssembly.compile(fs.readFileSync(f)), module = await load(path.join(dist, 'ember_window.wasm')), compiled = g.wasm ? await load(g.wasm) : null;
  const time = (f) => { const t = performance.now(); f(); return performance.now() - t; }, t0 = performance.now(), engine = await createEngine({ module }), made = performance.now() - t0, out = { made };
  if (warmed) out.warm = time(() => warm(engine, g, compiled));
  out.first = time(() => check(engine, g, compiled)); out.second = time(() => check(engine, g, compiled));
  const later = Array.from({ length: compiled ? 300 : 12 }, () => time(() => check(engine, g, compiled))); out.later = middle(later.slice(later.length >> 1)); out.best = least(later);
  console.log(JSON.stringify(out));
}

/** games: as games() of tests/compiled/games.mjs gives them, with their logs: [{ name, source, seed, params, limits, wasm (bytes), log (hex) }] */
export async function report(games, dist) {
  const dir = tidy.mk('ew-check-'), plain = ({ name, source, seed, params, limits, log }) => ({ name, source, seed, params: params ?? [], limits, log });
  for (const g of games) for (const [how, compiled, warmed] of [['interpreted', false, false], ['compiled', true, false], ['compiled, warmed up', true, true]]) {
    const file = path.join(dir, 'ask.json'), wasm = path.join(dir, g.name + '.wasm'); fs.writeFileSync(wasm, g.wasm); fs.writeFileSync(file, JSON.stringify({ dist, warmed, game: { ...plain(g), wasm: compiled ? wasm : null } }));
    const all = Array.from({ length: compiled ? PROCESSES : 3 }, () => JSON.parse(spawnSync(process.execPath, [here('check.mjs'), 'child', file], { encoding: 'utf8' }).stdout)), of = (k) => `${ms(middle(all.map((x) => x[k])))} (least ${ms(least(all.map((x) => x[k])))})`;
    console.log(`check in Node, ${g.name}, ${how}: the first ${of('first')}, the second ${of('second')}, later ${of('later')}${warmed ? `; the warm-up before it ${of('warm')}` : ''}`);
  }
  if (!process.env.EW_WRANGLER) return;
  const { startWorker } = await import('../workers/workers.mjs');
  process.setMaxListeners(0);        // (each Worker that is started listens for the end of this process)
  for (const warmed of [false, true]) {
    const seen = Object.fromEntries(games.map((g) => [g.name, { first: [], later: [] }])), nothing = [];
    for (let i = 0; i < STARTS * games.length; i++) {       // a new isolate for every first check
      const g = games[i % games.length], w = await startWorker({ main: 'check_worker.mjs', files: {
        'check_worker.mjs': here('check_worker.mjs'), 'check.json': Buffer.from(JSON.stringify({ ...plain(g), warmed })), 'game.wasm': Buffer.from(g.wasm),
      } }), ask = async (where) => { const t = performance.now(); await w.get(where); return performance.now() - t; };
      try { for (let k = 0; k < 5; k++) nothing.push(await ask('/ready')); seen[g.name].first.push(await ask('/check')); for (let k = 0; k < 30; k++) await ask('/check'); for (let k = 0; k < 5; k++) seen[g.name].later.push((await ask('/check?times=101') - await ask('/check?times=1')) / 100); } finally { await w.stop(); }
    }
    for (const g of games) { const { first, later } = seen[g.name]; console.log(`check in workerd, ${g.name}, compiled${warmed ? ', warmed up when the isolate starts' : ''}: the first, request and answer, ${ms(middle(first))} (least ${ms(least(first))}), later ${ms(least(later))} of work; a request with nothing in it ${ms(middle(nothing))}`); }
  }
}
if (process.argv[2] === 'child') await child(process.argv[3]);
