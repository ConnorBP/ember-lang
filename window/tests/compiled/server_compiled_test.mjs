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
  const ask = async (runChecker, compiled) => {
    let t = 0; const tickets = new Map();
    const checker = runChecker({ engine: { replay: (o) => engine.replay({ ...o, anyEngine: true }) }, source: d.sampleSource, limits: run.limits, compiled, now: () => t, tickets });
    const { id } = checker.begin(); tickets.get(id).seed = run.seed; t = 60000;
    try { return { answer: checker.check(id, run.log) }; } catch (e) { return { threw: e.code || String(e) }; }
  };
  const real = await load(code), plain = await ask(real, null), fast = await ask(real, good);
  s.eq([plain.answer.verdict, plain.answer.score], ['counts', run.results[0]], 'the sample\'s run counts on the example server without a game.wasm');
  s.eq(fast, plain, 'and the same, to the last field, with the game.wasm');
  s.eq(await ask(real, stale), { threw: 'compiled' }, 'a game.wasm of another game is an exception of the server, no verdict on the run');
  // control: a server that catches the exception and calls it the player's fault
  const careless = code.replace('const r = engine.replay({ source, seed: t.seed, limits, log, compiled });', 'let r; try { r = engine.replay({ source, seed: t.seed, limits, log, compiled }); } catch (e) { return refused("compiled"); }');
  if (careless === code) throw new Error('the control does not fit check_run.mjs any more');
  const seen = await ask(await load(careless), stale);
  s.control(seen.threw ? [] : [`it answered ${JSON.stringify(seen.answer)}`], 'a server that turns a stale game.wasm into "refused"');
}
