// Games compiled ahead of time in workerd (wrangler dev, local): each game.wasm is a static module of the Worker (worker.mjs here). See tests/workers/workers.mjs.
import path from 'node:path';
import { WINDOW, api, module } from '../wasm/data.mjs';
import { toHex } from '../wasm/proof.mjs';
import { startWorker } from '../workers/workers.mjs';
import { proofOfCompiled } from './both.mjs';
import { games } from './games.mjs';

/** Starts the Worker with these games beside the engine. */
export async function startCompiledWorker(list) {
  const engine = await api.createEngine({ module }), names = list.map((g) => g.name), here = (f) => path.join(WINDOW, 'tests', f);
  const log = (g) => { const r = engine.start({ source: g.source, seed: g.seed, limits: g.limits }); for (const i of g.records) r.step(i); const l = toHex(r.takeLog()); r.destroy(); return l; };
  return startWorker({ main: 'compiled/worker.mjs', files: {
    'compiled/worker.mjs': here('compiled/worker.mjs'), 'compiled/both.mjs': here('compiled/both.mjs'), 'wasm/proof.mjs': here('wasm/proof.mjs'),
    'compiled/modules.mjs': Buffer.from(names.map((n) => `import ${n} from './${n}.wasm';\n`).join('') + `export const modules = { ${names.join(', ')} };\n`),
    'compiled/games.json': Buffer.from(JSON.stringify(list.map((g) => ({ name: g.name, source: g.source, seed: g.seed, limits: g.limits, expect: g.expect, log: log(g) })))),
    ...Object.fromEntries(list.map((g) => [`compiled/${g.name}.wasm`, Buffer.from(g.wasm)])),
  } });
}

export async function workersTests(s) {
  const list = await games(), w = await startCompiledWorker(list);
  try {
    const there = await w.get('/proof'), here = await proofOfCompiled(api, module, { games: list });
    s.eq(there.problems, [], `workerd: ${list.length} games compiled ahead of time, each a static module, the same as the interpreter after every step`);
    s.eq(there, here, 'and the same as in Node');
    s.eq((await w.get('/wrong')).map((t) => t.split(':')[0]), ['compiled', 'compiled', 'use', 'started'], 'a wrong one is refused there too');
  } finally { await w.stop(); }
}
