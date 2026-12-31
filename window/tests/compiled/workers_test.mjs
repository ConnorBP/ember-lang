// Games compiled ahead of time in workerd (wrangler dev, local): each game.wasm is a static module of the Worker (worker.mjs here). See tests/workers/workers.mjs.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { WINDOW, api, module } from '../wasm/data.mjs';
import { toHex } from '../wasm/proof.mjs';
import { startWorker } from '../workers/workers.mjs';
import { proofOfCompiled } from './both.mjs';
import { games } from './games.mjs';
import { memoryFiles, memoryFindings } from './compiled_test.mjs';

/** What a place without a disk needs of the games: games.json (names, sources, input as a log) and a NAME.wasm for each. Name -> bytes. */
async function gameFiles(list) {
  const engine = await api.createEngine({ module }), log = (g) => { const r = engine.start({ source: g.source, seed: g.seed, limits: g.limits }); for (const i of g.records) r.step(i); const l = toHex(r.takeLog()); r.destroy(); return l; };
  return { 'games.json': Buffer.from(JSON.stringify(list.map((g) => ({ name: g.name, source: g.source, seed: g.seed, limits: g.limits, expect: g.expect, log: log(g) })))), ...Object.fromEntries(list.map((g) => [`${g.name}.wasm`, Buffer.from(g.wasm)])) };
}
/** The same as a folder, for a page. */
export async function gamesFolder(list) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ew-games-')); for (const [name, bytes] of Object.entries({ ...await gameFiles(list), ...await memoryFiles() })) fs.writeFileSync(path.join(dir, name), bytes);
  return dir;
}

/** Starts the Worker with these games beside the engine. */
export async function startCompiledWorker(list) {
  const names = list.map((g) => g.name), here = (f) => path.join(WINDOW, 'tests', f), files = await gameFiles(list), mem = await memoryFiles();
  return startWorker({ main: 'compiled/worker.mjs', files: {
    'compiled/worker.mjs': here('compiled/worker.mjs'), 'compiled/both.mjs': here('compiled/both.mjs'), 'wasm/proof.mjs': here('wasm/proof.mjs'),
    'compiled/modules.mjs': Buffer.from(names.map((n) => `import ${n} from './${n}.wasm';\n`).join('') + `export const modules = { ${names.join(', ')} };\n`),
    'compiled/memory.mjs': here('compiled/memory.mjs'), 'ew_faults.wasm': mem['ew_faults.wasm'], 'compiled/memgame.wasm': mem['memgame.wasm'], 'compiled/memory.json': mem['memory.json'],
    ...Object.fromEntries(Object.entries(files).map(([name, bytes]) => ['compiled/' + name, bytes])),
  } });
}

export async function workersTests(s) {
  const list = await games(), w = await startCompiledWorker(list);
  try {
    const there = await w.get('/proof'), here = await proofOfCompiled(api, module, { games: list });
    s.eq(there.problems, [], `workerd: ${list.length} games compiled ahead of time, each a static module, the same as the interpreter after every step`);
    s.eq(there, here, 'and the same as in Node');
    s.eq((await w.get('/wrong')).map((t) => t.split(':')[0]), ['compiled', 'compiled', 'use', 'started'], 'a wrong one is refused there too');
    s.eq(memoryFindings(await w.get('/memory')), { open: true, noMemory: true, after: true, caught: true }, 'a native without memory in workerd: no verdict on both ways, and the exception taken for a trap is found');
  } finally { await w.stop(); }
}
