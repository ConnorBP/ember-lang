// node window/tests/workers/run.mjs - the built module in workerd (wrangler dev, local). EW_DIST, EW_WRANGLER, EW_WRANGLER_NODE: see workers.mjs. Exit code 0 or 1.
import { suite } from '../host/check.mjs';
import { api, module, proofData } from '../wasm/data.mjs';
import { proof, readSample } from '../wasm/proof.mjs';
import { startWorker } from './workers.mjs';

const s = suite('window/tests/workers'), w = await startWorker();
try {
  const there = await w.get('/proof'), here = await proof(api, module, proofData());
  s.eq(there.problems, [], 'T1 in workerd: the vectors, the bad logs, the type games and the run played in the sample');
  s.eq([there.engine, there.facts], [here.engine, here.facts], 'T1 the same .wasm gives the same hashes, results and units in workerd and in Node ' + process.version);
  s.control((await w.get('/fault')).problems, 'T1 one byte of the seed in a log changed');
  s.eq(await w.get('/depth'), { status: 2, steps: 401, text: ['@on_step: stack overflow: call depth exceeded'] }, 'the greatest depth (512 calls) ends in a trap of the game, not in a stop of the engine');

  // the Worker of the README, asked as a page would ask it
  const run = readSample(proofData().sample), ask = (log, seed = run.seed, more = '&any') => w.post(`/replay?seed=${seed}${more}`, log);
  const good = await ask(run.log);
  s.eq([good.ok, good.score, good.stateHash], [true, run.results[0], run.stateHash], 'a log is sent to the Worker, and it answers with the score it worked out itself');
  const cut = run.log.slice(0, -1), bent = run.log.slice(); bent[bent.length - 1] ^= 1;
  s.eq([(await ask(cut)).reason, (await ask(new Uint8Array(0))).reason, (await ask(run.log, run.seed + 1)).reason, (await ask(run.log, run.seed, '')).reason], ['LENGTH', 'SHORT', 'SEED', 'ENGINE'], 'a cut log, no log, another seed and another build are refused by name');
  s.ok((await ask(bent)).score !== run.results[0] || !(await ask(bent)).ok, 'a log with one byte changed does not give the same answer');
  s.eq((await ask(run.log)).stateHash, run.stateHash, 'and the same isolate still answers rightly after them');
} catch (e) { s.ok(false, 'the Worker answered to the end', String((e && e.stack) || e)); } finally { await w.stop(); }
process.exit(s.done('workerd through wrangler dev, asked from Node ' + process.version) ? 0 : 1);
