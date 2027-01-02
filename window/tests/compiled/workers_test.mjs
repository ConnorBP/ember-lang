// Games compiled ahead of time in workerd (wrangler dev, local): each game.wasm is a static module of the Worker (worker.mjs here). See tests/workers/workers.mjs.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { WINDOW, api, module } from '../wasm/data.mjs';
import { toHex } from '../wasm/proof.mjs';
import { startWorker } from '../workers/workers.mjs';
import { proofOfCompiled } from './both.mjs';
import { games } from './games.mjs';
import { deepGames, someGames } from './games_test.mjs';
import { memoryFiles, memoryFindings } from './compiled_test.mjs';
import tidy from '../../../tools/test_tmp/tidy.cjs';

/** The games that bring a module of their own (`of`: another one's). */
const own = (list) => list.filter((g) => g.of === undefined || g.of === g.name);
/** What a place without a disk needs of the games: games.json (names, sources, input as a log) and a NAME.wasm for each. Name -> bytes. */
async function gameFiles(list) {
  const engine = await api.createEngine({ module }), log = (g) => { const r = engine.start({ source: g.source, seed: g.seed, params: g.params, limits: g.limits }); for (const i of g.records) r.step(i); const l = toHex(r.takeLog()); r.destroy(); return l; };
  return { 'games.json': Buffer.from(JSON.stringify(list.map((g) => ({ name: g.name, of: g.of, source: g.source, seed: g.seed, params: (g.params ?? []).map(String), limits: g.limits, expect: g.expect, log: log(g) })))), ...Object.fromEntries(own(list).map((g) => [`${g.name}.wasm`, Buffer.from(g.wasm)])) };
}
/** The recursions of stack_kinds.mjs: deep.json and deep0.wasm ... */
async function deepFiles() { const list = await deepGames(); return { 'deep.json': Buffer.from(JSON.stringify(list.map((g, i) => ({ name: g.name, source: g.source, depth: g.depth, file: `deep${i}` })))), ...Object.fromEntries(list.map((g, i) => [`deep${i}.wasm`, g.wasm])) }; }
/** Every kind ends in a trap of the game, compiled; what the others say (the interpreter's way needs another stack: only told). */
export const deepFindings = (d) => Object.entries(d).filter(([, [, compiled]]) => !/^2 .*depth/.test(compiled)).map(([name, v]) => `${name}: ${JSON.stringify(v)}`);
/** The same as a folder, for a page. */
export async function gamesFolder(list) {
  const dir = tidy.mk('ew-games-'); for (const [name, bytes] of Object.entries({ ...await gameFiles(list), ...await memoryFiles(), ...await deepFiles() })) fs.writeFileSync(path.join(dir, name), bytes);
  return dir;
}

/** Starts the Worker with these games beside the engine. */
export async function startCompiledWorker(list) {
  const names = own(list).map((g) => g.name), here = (f) => path.join(WINDOW, 'tests', f), files = await gameFiles(list), mem = await memoryFiles(), deep = await deepFiles(), kinds = Object.keys(deep).filter((f) => f.endsWith('.wasm')).map((f) => f.slice(0, -5));
  return startWorker({ main: 'compiled/worker.mjs', files: {
    'compiled/worker.mjs': here('compiled/worker.mjs'), 'compiled/both.mjs': here('compiled/both.mjs'), 'wasm/proof.mjs': here('wasm/proof.mjs'),
    'compiled/modules.mjs': Buffer.from(names.map((n) => `import ${n} from './${n}.wasm';\n`).join('') + `export const modules = { ${names.join(', ')} };\n` + kinds.map((n) => `import ${n} from './${n}.wasm';\n`).join('') + `export const deep = { ${kinds.join(', ')} };\n`),
    'compiled/stack_kinds.mjs': here('compiled/stack_kinds.mjs'), ...Object.fromEntries(Object.entries(deep).map(([name, bytes]) => ['compiled/' + name, bytes])),
    'compiled/memory.mjs': here('compiled/memory.mjs'), 'ew_faults.wasm': mem['ew_faults.wasm'], 'compiled/memgame.wasm': mem['memgame.wasm'], 'compiled/memory.json': mem['memory.json'],
    ...Object.fromEntries(Object.entries(files).map(([name, bytes]) => ['compiled/' + name, bytes])),
  } });
}

export async function workersTests(s) {
  const list = [...await games(), ...await someGames(12)], w = await startCompiledWorker(list);
  try {
    const there = await w.get('/proof'), here = await proofOfCompiled(api, module, { games: list });
    s.eq(there.problems, [], `workerd: ${list.length} games compiled ahead of time (twelve of them random), each a static module, the same as the interpreter after every step`);
    s.eq(there, here, 'and the same as in Node');
    s.eq((await w.get('/wrong')).map((t) => t.split(':')[0]), ['compiled', 'compiled', 'use', 'started'], 'a wrong one is refused there too');
    s.eq(memoryFindings(await w.get('/memory')), { open: true, noMemory: true, after: true, caught: true }, 'a native without memory in workerd: no verdict on both ways, and the exception taken for a trap is found');
    const deep = await w.get('/deep'); s.eq([Object.keys(deep).length, deepFindings(deep)], [7, []], 'workerd: seven kinds of recursion at the greatest depth end in a trap of the game (' + Object.values(deep).map((d) => d[0]).join(', ') + ' levels)');
  } finally { await w.stop(); }
}
