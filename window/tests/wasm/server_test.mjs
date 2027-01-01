// The example of a server (sample/check_run.mjs), attacked: what a page can send that is not the run it was asked for. Every guard is taken away once.
import { api, module, text } from './data.mjs';
import { readSample } from './proof.mjs';

const GAME = '@on_step fn t() { result(0, rnd(1000)); if (key(KEY_ESCAPE)) { finish(1); } if (key(KEY_X)) { result(1, 1 / (step() - step())); } }';
const LIMITS = { steps: 600, logBytes: 4096, workStep: 100000, workRun: 5000000 };

/** plays the attacks against a checker made by `make`; gives what went wrong */
async function attack(make) {
  const engine = await api.createEngine({ module }), wrong = []; let clock = 1e12, engineSays = null;
  const eq = (what, got, want) => { if (JSON.stringify(got) !== JSON.stringify(want)) wrong.push(`${what}: ${JSON.stringify(got)}, wanted ${JSON.stringify(want)}`); };
  const server = make({ engine: { ...engine, replay: (o) => (engineSays ? { ok: false, reasonName: engineSays } : engine.replay(o)) }, source: GAME, limits: LIMITS, mostMs: 60000, now: () => clock });
  // a page: plays `steps` steps with that seed; the last one ends the game unless `end` says otherwise
  const play = (seed, steps, end = [41], limits = { workStep: LIMITS.workStep }) => { const r = engine.start({ source: GAME, seed, limits }); for (let i = 1; i <= steps; i++) r.step(i === steps ? { keys: end } : {}); const out = { log: r.takeLog(), score: r.results()[0] }; r.destroy(); return out; };
  const why = (a) => a.why || a.verdict;

  const a = server.begin(), run = play(a.seed, 300); clock += 5000;
  const first = server.check(a.id, run.log); eq('an honest run', [first.verdict, first.score, first.steps], ['counts', run.score, 300]);
  eq('the same run again', why(server.check(a.id, run.log)), 'no such run, or it was answered already');
  eq('an id that was never given out', why(server.check('x', run.log)), 'no such run, or it was answered already');
  const b = server.begin(), c = server.begin(); clock += 5000;
  eq('the run of another ticket', why(server.check(b.id, run.log)), a.seed === b.seed ? 'counts' : 'SEED');
  eq('and the ticket is spent', why(server.check(b.id, play(b.seed, 100).log)), 'no such run, or it was answered already');
  eq('no log at all', why(server.check(c.id, undefined)), 'no log');
  for (const [what, change, says] of [
    ['a run that was broken off', (s) => play(s, 100, []).log, 'NOT_FINISHED'], ['a run that trapped', (s) => play(s, 100, [27]).log, 'TRAP'], ['a page with more work a step', (s) => play(s, 100, [41], { workStep: 200000 }).log, 'LIMITS'],
    ['a log of another build', (s) => { const l = play(s, 100).log; l[40] ^= 1; return l; }, 'ENGINE'], ['a longer run than allowed', (s) => play(s, 601).log, 'STEP_LIMIT'], ['4097 bytes', () => new Uint8Array(4097), 'TOO_BIG'], ['nothing in it', () => new Uint8Array(0), 'SHORT'],
  ]) { const t = server.begin(); clock += 20000; eq(what, why(server.check(t.id, change(t.seed))), says); }
  const fast = server.begin(); clock += 2000; eq('five seconds of play after two', why(server.check(fast.id, play(fast.seed, 300).log)), 'faster than the clock');
  const slow = server.begin(); clock += 60001; eq('a run that comes too late', why(server.check(slow.id, play(slow.seed, 300).log)), 'too late');
  const d = server.begin(), good = play(d.seed, 60); clock += 2000;
  engineSays = 'ENGINE_STOPPED'; eq('the engine stopped', why(server.check(d.id, good.log)), 'later'); engineSays = null; eq('and is asked again', server.check(d.id, good.log).score, good.score);
  const e = server.begin(); engineSays = 'MEMORY'; clock += 2000; eq('no memory twice', [why(server.check(e.id, good.log)), why(server.check(e.id, good.log)), why(server.check(e.id, good.log))], ['later', 'could not be checked', 'no such run, or it was answered already']); engineSays = null;
  return wrong;
}

export async function serverTests(s) {
  const code = text('sample/check_run.mjs'), load = async (t) => (await import('data:text/javascript;base64,' + Buffer.from(t).toString('base64'))).runChecker;
  s.eq(await attack(await load(code)), [], 'the example of a server: an honest run counts once; other runs, seeds, builds and limits, a run too fast, too late or twice do not');
  for (const [what, from, to] of [
    ['a ticket is good for ever', 'tickets.delete(id);                                  ', ';'], ['no look at the clock', "if (r.steps / STEPS_PER_SECOND", 'if (false && r.steps'], ['a run may come at any time', 'if (waited > mostMs)', 'if (false)'],
    ['the seed is the log\'s', 'seed: t.seed, limits, log', 'seed: new DataView(log.buffer).getUint32(16, true), limits, log'], ['any log counts', 'if (!r.ok)', 'if (false)'], ['a stop of the engine is the player\'s fault', "r.reasonName === 'MEMORY' ||", 'false &&'],
    ['asked again for ever', '++t.stopped > 1', 'false'], ['no limits', 'limits, log, compiled })', 'log, compiled })'],
  ]) {
    if (!code.includes(from)) throw new Error('the control does not fit check_run.mjs any more: ' + what);
    let found; try { found = await attack(await load(code.replace(from, to))); } catch (e) { found = [String(e)]; }
    s.control(found, 'a server without a guard: ' + what);
  }
  // the sample's own real run through it
  const run = readSample(text('tests/sample_run.txt')), engine = await api.createEngine({ module }); let t = 0; const tickets = new Map();
  const checker = (await load(code))({ engine: { replay: (o) => engine.replay({ ...o, anyEngine: true }) }, source: text('sample/arena.ember'), limits: run.limits, now: () => t, tickets });
  const { id } = checker.begin(); tickets.get(id).seed = run.seed; t = 60000; const r = checker.check(id, run.log);
  s.eq([r.verdict, r.score], ['counts', run.results[0]], 'and the run that was played in the sample counts');
}
