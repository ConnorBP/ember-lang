// The example of a server (sample/check_run.mjs) with a game.wasm: the same verdict and score as without one, and a game.wasm that does not belong to the source is an
// exception of the server (its own mistake) and never a verdict on the player's run. The control is a server that turns the exception into 'refused': it must be found.
import { api, module, text, proofData } from '../wasm/data.mjs';
import { readSample } from '../wasm/proof.mjs';
import { made } from './games.mjs';

const mod = (wasm) => WebAssembly.compile(wasm);

export async function serverCompiledTests(s) {
  const code = text('sample/check_run.mjs'), load = async (t) => (await import('data:text/javascript;base64,' + Buffer.from(t).toString('base64'))).runChecker;
  const d = proofData(), run = readSample(d.sample), engine = await api.createEngine({ module });
  const good = await mod(await made(d.sampleSource, 'arena')), stale = await mod(await made('@on_step fn t() { result(0, rnd(1000)); }', 'another game'));
  const ask = async (runChecker, compiled, mended = null) => {      // mended: the server gets this game.wasm afterwards, and the player asks once more
    let t = 0; const tickets = new Map();
    const checker = (game) => runChecker({ engine: { replay: (o) => engine.replay({ ...o, anyEngine: true }) }, source: d.sampleSource, limits: run.limits, compiled: game, now: () => t, tickets });
    const { id } = checker(compiled).begin(); tickets.get(id).seed = run.seed; t = 60000;
    try { return { answer: checker(compiled).check(id, run.log) }; } catch (e) { return mended ? { threw: e.code, then: checker(mended).check(id, run.log) } : { threw: e.code || String(e) }; }
  };
  const real = await load(code), plain = await ask(real, null), fast = await ask(real, good);
  s.eq([plain.answer.verdict, plain.answer.score], ['counts', run.results[0]], 'the sample\'s run counts on the example server without a game.wasm');
  s.eq(fast, plain, 'and the same, to the last field, with the game.wasm');
  s.eq(await ask(real, stale), { threw: 'compiled' }, 'a game.wasm of another game is an exception of the server, no verdict on the run');
  s.eq(await ask(real, stale, good), { threw: 'compiled', then: plain.answer }, 'and when the server has the right one again, the same run counts');
  // control: a server that catches the exception and calls it the player's fault, and one that has thrown the ticket away
  const careless = code.replace('{ tickets.set(id, t); throw e; }', '{ return refused("compiled"); }'), spent = code.replace('{ tickets.set(id, t); throw e; }', '{ throw e; }');
  if (careless === code) throw new Error('the control does not fit check_run.mjs any more');
  s.control([(await ask(await load(spent), stale, good)).then].filter((a) => a.verdict !== 'counts').map((a) => a.why), 'a server that spends the ticket on its own mistake');
  const seen = await ask(await load(careless), stale);
  s.control(seen.threw ? [] : [`it answered ${JSON.stringify(seen.answer)}`], 'a server that turns a stale game.wasm into "refused"');
}
