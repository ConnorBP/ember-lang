// node window/tests/speed/run.mjs - numbers, no verdict: the exit code is always 0, because a machine that others use too says nothing by the clock. The best of
// many short blocks is the number to read; "median" says how disturbed the machine was. EW_DIST as for the other tests; with EW_WRANGLER also in workerd.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { DIST, api, proofData, text, wasmBytes } from '../wasm/data.mjs';
import { readSample } from '../wasm/proof.mjs';

const GAMES = { '200 movers': text('tests/native/simple200.ember'), 'game': text('tests/native/game200.ember') };
const ms = (v) => (v < 10 ? v.toFixed(4) : v.toFixed(1)) + ' ms', time = async (f) => { const t0 = performance.now(), r = await f(); return [performance.now() - t0, r]; };
const best = (list) => { const a = [...list].sort((x, y) => x - y); return [a[0], a[a.length >> 1]]; };
const data = proofData(), sample = readSample(data.sample), replayed = { source: data.sampleSource, seed: sample.seed, limits: sample.limits, log: sample.log, anyEngine: true };

try {
  console.log(`Node ${process.version}, ${os.cpus()[0].model}, load ${os.loadavg().map((v) => v.toFixed(1)).join(' ')} on ${os.cpus().length} threads`);
  for (const [f, v] of Object.entries(JSON.parse(fs.readFileSync(path.join(DIST, 'build.json'), 'utf8')).files)) console.log(`size: ${f} ${v.bytes} bytes, ${v.gzip} compressed`);
  const [compile, module] = await time(() => WebAssembly.compile(wasmBytes)), [make, engine] = await time(() => api.createEngine({ module }));
  const empty = engine.memoryBytes(), [first, run] = await time(() => engine.start({ source: data.sampleSource, seed: 1, limits: sample.limits }));
  console.log(`load: compile the module ${ms(compile)}, make an engine ${ms(make)}, start the sample the first time ${ms(first)}`);
  console.log(`memory: ${(empty / 1048576).toFixed(1)} MiB at first, ${(engine.memoryBytes() / 1048576).toFixed(1)} MiB with the sample (${data.sampleSource.length} letters) compiled`); run.destroy();
  const again = []; for (let i = 0; i < 20; i++) again.push((await time(() => engine.start({ source: data.sampleSource, seed: 1, limits: sample.limits }).destroy()))[0]);
  console.log(`start the sample again: ${ms(best(again)[0])}`);
  for (const [name, source] of Object.entries(GAMES)) {
    const r = engine.start({ source, seed: 1, record: false }), blocks = [];
    for (let b = 0; b < 40; b++) { const t0 = performance.now(); for (let i = 0; i < 200; i++) r.step(); blocks.push((performance.now() - t0) / 200); }
    const [low, mid] = best(blocks); console.log(`a step in Node, ${name}: best ${ms(low)}, median ${ms(mid)}, ${r.units()} units, ${r.stateHash()}`); r.destroy();
  }
  const whole = []; let r; for (let i = 0; i < 9; i++) { const [t, got] = await time(() => engine.replay(replayed)); whole.push(t); r = got; }
  const [low, mid] = best(whole); console.log(`replay of the sample's run in Node (${sample.steps} steps, log ${sample.log.length} bytes, ${r.units} units, ok ${r.ok}): best ${ms(low)}, median ${ms(mid)}, ${ms(low / sample.steps)} a step, ${(low * 1e6 / r.units).toFixed(1)} ns a unit`);

  if (process.env.EW_WRANGLER) {
    const { startWorker } = await import('../workers/workers.mjs'), w = await startWorker();
    try {
      for (const [name, source] of Object.entries(GAMES)) {
        const ask = async (steps) => (await time(() => w.post('/play?steps=' + steps, source)))[0], short = [], long = [];
        await ask(4000);
        for (let i = 0; i < 6; i++) { short.push(await ask(1000)); long.push(await ask(5000)); }
        console.log(`a step in workerd, ${name}: best ${ms((best(long)[0] - best(short)[0]) / 4000)} (5000 steps less 1000 steps, taken outside)`);
      }
      const t = []; for (let i = 0; i < 9; i++) t.push((await time(() => w.post(`/replay?seed=${sample.seed}&any`, sample.log)))[0]);
      console.log(`replay of the sample's run in workerd, request and answer: best ${ms(best(t)[0])}, median ${ms(best(t)[1])}`);
    } finally { await w.stop(); }
  } else console.log('workerd: not measured (EW_WRANGLER is not set)');

  // the same games compiled ahead of time (window/tests/compiled holds that they are the same)
  const { games } = await import('../compiled/games.mjs'), list = (await games()).slice(0, 3);
  const logOf = (g) => { const r = engine.start({ source: g.source, seed: g.seed, params: g.params, limits: g.limits }); for (const i of g.records) r.step(i); const l = r.takeLog(); r.destroy(); return l; };
  for (const g of list) {
    const log = logOf(g), t = [], begin = []; let r;
    for (let i = 0; i < 60; i++) { const [took, got] = await time(() => engine.replay({ source: g.source, seed: g.seed, limits: g.limits, log, compiled: g.compiled })); t.push(took); r = got; begin.push((await time(() => engine.start({ source: g.source, seed: 1, compiled: g.compiled }).destroy()))[0]); }
    const [low, mid] = best(t); console.log(`compiled, ${g.name}: ${g.wasm.length} bytes, ${r.steps} steps played again in ${ms(low)} (median ${ms(mid)}), ${ms(best(begin)[0])} of it before the first step; ${((low - best(begin)[0]) / r.steps * 1000).toFixed(2)} us a step, ${((low - best(begin)[0]) * 1e6 / r.units).toFixed(3)} ns a unit`);
  }
  // a check as a server does it, in a process and an isolate that has just started and later; one of them with params (sample/rooms.ember)
  const { report } = await import('./check.mjs'), { toHex } = await import('../wasm/proof.mjs');
  await report((await games()).filter((g) => ['arena', 'room3'].includes(g.name)).map((g) => ({ ...g, log: toHex(logOf(g)) })), DIST);
  if (process.env.EW_WRANGLER) {
    const { startCompiledWorker } = await import('../compiled/workers_test.mjs'), w = await startCompiledWorker(list);
    try {
      for (const [how, more, many] of [['compiled', '&compiled', 40], ['interpreted', '', 4]]) for (const g of list) {
        const ask = async (n) => time(() => w.get(`/replay?game=${g.name}&times=${n}${more}`)), one = [], lots = []; let first = 0, r;
        for (let i = 0; i < 8; i++) { const [t] = await ask(1); if (i === 0) first = t; one.push(t); const [u, got] = await ask(many + 1); lots.push(u); r = got; }
        const low = (best(lots)[0] - best(one)[0]) / many; console.log(`workerd, ${how}, ${g.name}: ${ms(low)} for a replay of ${r.steps} steps (${(low / r.steps * 1000).toFixed(2)} us a step), a request with one ${ms(best(one)[0])}, the first of all ${ms(first)}`);
      }
    } finally { await w.stop(); }
  }
} catch (e) { console.log('the report stopped: ' + String((e && e.stack) || e)); }
console.log('window/tests/speed: a report, no verdict');
process.exit(0);
