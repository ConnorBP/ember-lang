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

  // the server of the README, asked as a page would ask it (all it refuses and why: tests/wasm/server_test.mjs)
  const ticket = await w.get('/begin'), again = await w.get('/begin'), page = await api.createEngine({ module }), mine = page.start({ source: proofData().sampleSource, seed: ticket.seed, limits: { steps: 3800, workStep: 1000000 } });
  for (let i = 0; i < 120; i++) mine.step({ mouseX: i, focused: true });
  const send = (id, log) => w.post('/check?id=' + id, log);
  s.eq([await send(ticket.id, mine.takeLog()), await send(ticket.id, mine.takeLog()), await send(again.id, mine.takeLog())].map((a) => a.why), ['NOT_FINISHED', 'no such run, or it was answered already', 'SEED'], 'the server gives out the seed, plays the log again, and answers a ticket once');
  s.ok((await fetch(w.url + '/check?id=x', { method: 'POST', body: new Uint8Array(65537) })).status === 413, 'and does not read what is larger than a log may be');

  // the engine alone, behind an address of the tests
  const run = readSample(proofData().sample), ask = (log, seed = run.seed, more = '&any') => w.post(`/replay?seed=${seed}${more}`, log);
  const good = await ask(run.log);
  s.eq([good.ok, good.score, good.stateHash], [true, run.results[0], run.stateHash], 'a log is sent to the Worker, and it answers with the score it worked out itself');
  const cut = run.log.slice(0, -1), bent = run.log.slice(); bent[bent.length - 1] ^= 1;
  s.eq([(await ask(cut)).reason, (await ask(new Uint8Array(0))).reason, (await ask(run.log, run.seed + 1)).reason, (await ask(run.log, run.seed, '')).reason], ['LENGTH', 'SHORT', 'SEED', 'ENGINE'], 'a cut log, no log, another seed and another build are refused by name');
  s.ok((await ask(bent)).score !== run.results[0] || !(await ask(bent)).ok, 'a log with one byte changed does not give the same answer');
  s.eq((await ask(run.log)).stateHash, run.stateHash, 'and the same isolate still answers rightly after them');
} catch (e) { s.ok(false, 'the Worker answered to the end', String((e && e.stack) || e)); } finally { await w.stop(); }
process.exit(s.done('workerd through wrangler dev, asked from Node ' + process.version) ? 0 : 1);
