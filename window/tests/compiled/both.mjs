// both.mjs - one game played twice, interpreted and compiled ahead of time, and compared after @entry and after every step: status, units of the step and of the run, state
// hash, results, messages, trace, the sounds, every few steps the picture; at the end the log, byte for byte, and both ways of playing it again. It imports only
// proof.mjs, so that a Worker and a page can load it too. games: [{ name, source, compiled (a module), seed, params, limits, records: [StepInput], expect: { steps, stateHash, results } }]
import { stepsOfLog, toHex } from '../wasm/proof.mjs';

const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
const seen = (r) => [r.status(), r.steps(), r.units(), r.unitsRun(), r.stateHash(), r.results(), r.finishReason(), r.diagnostics(), r.takeTrace(), Object.values(r.sounds()).map((v) => Array.from(v.length === undefined ? [v] : v))];
const picture = (r, i) => { const p = r.draw((i * 37) & 255, 640 + (i % 300), 360 + (i % 200)); return p === null ? ['trap', r.units(), r.diagnostics()] : [toHex(new Uint8Array(p.words.buffer, p.words.byteOffset, p.words.byteLength)), p.cut, r.units()]; };

/** Starts one; a trap in @entry is an answer like any other. */
export function begin(engine, options) {
  try { return { run: engine.start(options) }; } catch (e) { if (e.code !== 'trap') throw e; return { said: [e.message, e.diagnostics] }; }
}

/** Gives { problem: '' or where they part, steps, units, stateHash }. `engines`: the one that interprets, the one that runs compiled code (the same or two). */
export function playBoth(engines, game, how = {}) {
  const { source, seed, params, limits, records } = game, every = how.pictures === undefined ? 7 : how.pictures, given = { source, seed, params, limits, sound: true };
  const b = begin(engines[1], { ...given, compiled: game.compiled }), a = begin(engines[0], given);      // (compiled first: what refuses the module leaves nothing behind)
  const out = (problem, r) => { const end = r ? { steps: r.steps(), units: r.unitsRun(), stateHash: r.stateHash() } : { steps: 0, units: 0, stateHash: '' }; if (a.run) a.run.destroy(); if (b.run) b.run.destroy(); return { problem, ...end }; };
  if (!a.run || !b.run) return out(same(a.said, b.said) ? '' : `@entry: interpreted ${JSON.stringify(a.said)}, compiled ${JSON.stringify(b.said)}`);
  const parted = (where, x, y) => out(`${where}: interpreted ${JSON.stringify(x).slice(0, 600)}, compiled ${JSON.stringify(y).slice(0, 600)}`, a.run);
  let x = seen(a.run), y = seen(b.run);
  if (!same(x, y)) return parted('after @entry', x, y);
  for (let i = 0; i < records.length && a.run.status() === 0; i++) {
    a.run.step(records[i]); b.run.step(records[i]);
    x = seen(a.run); y = seen(b.run);
    if (!same(x, y)) return parted('after step ' + (i + 1), x, y);
    if (every && i % every === 0) {
      x = picture(a.run, i); y = picture(b.run, i);
      if (!same(x, y)) return parted('the picture after step ' + (i + 1), x, y);
      if (a.run.stateHash() !== b.run.stateHash()) return parted('the state after the picture of step ' + (i + 1), a.run.stateHash(), b.run.stateHash());
    }
  }
  const log = a.run.takeLog();
  if (toHex(log) !== toHex(b.run.takeLog())) return out('the logs differ', a.run);
  const again = { source, seed, params, limits, log };
  x = engines[0].replay(again); y = engines[1].replay({ ...again, compiled: game.compiled });
  if (!same(x, y)) return parted('played again', x, y);
  if (x.steps !== a.run.steps() || x.units !== a.run.unitsRun() || x.stateHash !== a.run.stateHash()) return parted('live and played again', [a.run.steps(), a.run.unitsRun(), a.run.stateHash()], [x.steps, x.units, x.stateHash]);
  return out('', a.run);
}

/** The run that was played in the sample's page, as a game for playBoth. */
export const sampleGame = (sample, source, compiled) => ({ name: 'arena', source, compiled, seed: sample.seed, limits: sample.limits, records: stepsOfLog(sample.log), expect: { steps: sample.steps, stateHash: sample.stateHash, results: sample.results } });

/** What Node, workerd and Chromium have to answer alike. data: { sample (readSample), games: [as above] }. */
export async function proofOfCompiled({ createEngine }, module, data) {
  const facts = {}, problems = [], one = await createEngine({ module }), two = await createEngine({ module });
  for (const g of data.games) {
    const r = playBoth([one, one], g); facts[g.name] = `${r.steps} steps, ${r.units} units, ${r.stateHash}`;
    if (r.problem !== '') problems.push(`${g.name}, one engine: ${r.problem}`);
    if (g.expect && (r.steps !== g.expect.steps || r.stateHash !== g.expect.stateHash)) problems.push(`${g.name}: ${r.steps} ${r.stateHash}, wanted ${g.expect.steps} ${g.expect.stateHash}`);
    const apart = playBoth([one, two], g, { pictures: 0 });
    if (apart.problem !== '' || apart.stateHash !== r.stateHash) problems.push(`${g.name}, two engines: ${apart.problem || 'another end'}`);
  }
  return { engine: one.hash, facts, problems };
}
