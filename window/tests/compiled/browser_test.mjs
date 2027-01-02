// Games compiled ahead of time in Chromium (HS): the same proof as in Node and workerd, on the files of the build, loaded over the network.
import { DIST, api, module } from '../wasm/data.mjs';
import { session } from '../browser/lib.mjs';
import { proofOfCompiled } from './both.mjs';
import { games } from './games.mjs';
import { gamesFolder, deepFindings } from './workers_test.mjs';
import { someGames } from './games_test.mjs';
import { memoryFindings } from './compiled_test.mjs';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { playSample } from '../browser/play_sample.mjs';
import { made } from './games.mjs';
import { text } from '../wasm/data.mjs';
import tidy from '../../../tools/test_tmp/tidy.cjs';

export async function browserTests(s) {
  const list = [...await games(), ...await someGames(12)], b = await session({ dist: DIST, extra: { '/games/': await gamesFolder(list) } });
  try {
    await b.open('/tests/compiled/page.html');
    const there = await b.ev('T.proof()'), here = await proofOfCompiled(api, module, { games: list });
    s.eq(there.problems, [], `Chromium: ${list.length} games compiled ahead of time (twelve of them random), the same as the interpreter after every step`);
    s.eq(there, here, 'and the same as in Node');
    s.eq(memoryFindings(await b.ev('T.memory()')), { open: true, noMemory: true, after: true, caught: true }, 'Chromium: a native without memory is no verdict on both ways, and the exception taken for a trap is found');
    for (const [where, how] of [['a page', 'T.deep()'], ['a Web Worker', 'T.deepInWorker()']]) { const deep = await b.ev(how); s.eq([Object.keys(deep).length, deepFindings(deep)], [7, []], `Chromium, ${where}: seven kinds of recursion at the greatest depth end in a trap of the game (${Object.values(deep).map((d) => d[0]).join(', ')} levels)`); }
  } finally { await b.close(); }
}

// The sample's own page with a game.wasm beside it: it plays compiled and says so, and its log plays again in Node, interpreted and compiled, to the same end. A game.wasm of
// another game is not played: the page says that and plays interpreted.
export async function sampleCompiledTests(s) {
  const dir = tidy.mk('ew-sample-'), source = text('sample/arena.ember'), engine = await api.createEngine({ module }), limits = { steps: 3800, workStep: 1000000 };
  const file = (name, wasm) => { fs.writeFileSync(path.join(dir, name), wasm); return path.join(dir, name); };
  const play = async (wasmFile) => {
    const b = await session({ dist: DIST, extra: { '/sample/game.wasm': wasmFile } });
    try { await b.size(800, 600, 1); const r = await playSample(b, { seed: 5, steps: 300 }); return { r, how: await b.ev('sample.how') }; } finally { await b.close(); }
  };
  const wasm = await made(source, 'the sample'), good = await play(file('game.wasm', wasm));
  s.eq([good.how, good.r.steps >= 300], ['compiled', true], 'the sample\'s page plays 300 steps with a game.wasm and says that it plays compiled');
  const log = Uint8Array.from(good.r.log), back = engine.replay({ source, seed: 5, limits, log }), again = engine.replay({ source, seed: 5, limits, log, compiled: await WebAssembly.compile(wasm) });
  s.eq([back.reasonName, back.steps, back.stateHash, back.results], ['NOT_FINISHED', good.r.steps, good.r.stateHash, good.r.results], 'its log plays again in Node, interpreted, to the same state and results');
  s.eq([again.steps, again.stateHash, again.results], [back.steps, back.stateHash, back.results], 'and compiled, to the same');
  const stale = await play(file('stale.wasm', await made('@on_step fn t() { result(0, 1); }', 'another game')));
  s.ok(stale.how.startsWith('interpreted (the game.wasm does not belong') && stale.r.steps >= 300, 'a game.wasm of another game is not played: the page says so and plays interpreted', stale.how);
}
