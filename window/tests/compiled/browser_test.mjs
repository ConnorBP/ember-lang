// Games compiled ahead of time in Chromium (HS): the same proof as in Node and workerd, on the files of the build, loaded over the network.
import { DIST, api, module } from '../wasm/data.mjs';
import { session } from '../browser/lib.mjs';
import { proofOfCompiled } from './both.mjs';
import { games } from './games.mjs';
import { gamesFolder } from './workers_test.mjs';
import { memoryFindings } from './compiled_test.mjs';

export async function browserTests(s) {
  const list = await games(), b = await session({ dist: DIST, extra: { '/games/': await gamesFolder(list) } });
  try {
    await b.open('/tests/compiled/page.html');
    const there = await b.ev('T.proof()'), here = await proofOfCompiled(api, module, { games: list });
    s.eq(there.problems, [], `Chromium: ${list.length} games compiled ahead of time, the same as the interpreter after every step`);
    s.eq(there, here, 'and the same as in Node');
    s.eq(memoryFindings(await b.ev('T.memory()')), { open: true, noMemory: true, after: true, caught: true }, 'Chromium: a native without memory is no verdict on both ways, and the exception taken for a trap is found');
  } finally { await b.close(); }
}
