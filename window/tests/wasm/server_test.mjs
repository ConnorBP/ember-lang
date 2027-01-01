// The example of a server (sample/check_run.mjs), attacked: what a page can send that is not the run it was asked for. Every guard is taken away once.
import { api, module, text } from './data.mjs';
import { readSample } from './proof.mjs';

const GAME = '@on_step fn t() { result(0, rnd(1000)); if (key(KEY_ESCAPE)) { finish(1); } if (key(KEY_X)) { result(1, 1 / (step() - step())); } }';
const LIMITS = { steps: 600, logBytes: 4096, workStep: 100000, workRun: 5000000 };

// a game that reads two doors and an enemy: what it scores depends on them
const ROOM = '@on_step fn t() { result(0, rnd(1000) + param(0) * 1000); result(1, param(1)); result(2, param(2)); if (key(KEY_ESCAPE)) { finish(1); } }';

/** The same server with a game that has params: what a page can do with numbers that are not its own. */
async function attackParams(make) {
  const engine = await api.createEngine({ module }), wrong = []; let clock = 1e12;
  const eq = (what, got, want) => { if (JSON.stringify(got) !== JSON.stringify(want)) wrong.push(`${what}: ${JSON.stringify(got)}, wanted ${JSON.stringify(want)}`); };
  const server = make({ engine, source: ROOM, limits: LIMITS, mostMs: 60000, now: () => clock });
  const play = ({ seed, params }, source = ROOM) => { const r = engine.start({ source, seed, params, limits: { workStep: LIMITS.workStep } }); for (let i = 1; i <= 60; i++) r.step(i === 60 ? { keys: [41] } : {}); const out = { log: r.takeLog(), score: r.results()[0] }; r.destroy(); return out; };
  const list = [3, 0, 12], ask = (params) => { const t = server.begin(params); clock += 2000; return t; }, why = (a) => a.why || a.verdict;
  const a = ask(list), run = play(a); eq('the ticket names the params', a.params, list);
  const answer = server.check(a.id, run.log); eq('an honest run', [answer.verdict, answer.score, answer.results && answer.results.slice(1, 3)], ['counts', run.score, [0, 12]]);
  // (the page plays its own seed, so that only the params are wrong)
  const other = ask([9, 9, 9]);
  for (const [what, change] of [['the params of another ticket', () => other.params], ['one of them better', (p) => [p[0] + 1, ...p.slice(1)]], ['one of them missing', (p) => p.slice(0, 2)], ['one too many', (p) => [...p, 0]], ['in another order', (p) => [p[2], p[0], p[1]]], ['4096 of them', () => new Array(4096).fill(3)]]) {
    const t = ask(list), limits = what.startsWith('4096') ? 'TOO_BIG' : 'PARAMS'; eq(what, why(server.check(t.id, play({ seed: t.seed, params: change(t.params) }).log)), limits); eq(what + ', and the ticket is spent', why(server.check(t.id, play(t).log)), 'no such run, or it was answered already');
  }
  const none = ask(list); eq('none of them', why(server.check(none.id, play({ seed: none.seed, params: [] }, ROOM.replace(/param\(\d\)/g, '0')).log)), 'SOURCE');
  const bare = ask(list), log = play(bare).log, cut = new Uint8Array(log.length - 24); cut.set(log.subarray(0, 96)); cut.set(log.subarray(124), 100); eq('the numbers cut out of the log', why(server.check(bare.id, cut)), 'PARAMS');
  // what the page does with its copy, or the server's own code with the list it gave, changes nothing in the ticket
  const mine = [3, 0, 12], held = server.begin(mine); clock += 2000; const good = play(held); mine[0] = 99; held.params[1] = 99; eq('a list that is changed afterwards', why(server.check(held.id, good.log)), 'counts');
  const plain = server.begin(); eq('a run without params', plain.params, []);
  return wrong;
}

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
  s.eq(await attackParams(await load(code)), [], 'and with params: those of another ticket, one changed, missing, too many, in another order, none, cut out of the log: refused, and the ticket is spent');
  for (const [what, from, to] of [
    ['the params are the log\'s', 'params: t.params,', 'params: Array.from({ length: log[96] }, (_, i) => Number(new DataView(log.buffer).getBigInt64(100 + 8 * i, true))),'], ['the params are not handed to the engine', 'params: t.params,', ''],
    ['a log of other params counts', 'if (!r.ok)', "if (!r.ok && r.reasonName !== 'PARAMS')"], ['the ticket holds the caller\'s own list', 'params: [...params], at:', 'params, at:'], ['the page gets the ticket\'s own list', 'const id = crypto', 'params = [...params]; const id = crypto'],
  ]) {
    if (!code.includes(from)) throw new Error('the control does not fit check_run.mjs any more: ' + what);
    const broken = what.startsWith('the page gets') ? code.replace(from, to).replaceAll('params: [...params]', 'params') : code.replace(from, to); let found; try { found = await attackParams(await load(broken)); } catch (e) { found = [String(e)]; }
    s.control(found, 'a server without a guard for params: ' + what);
  }
  for (const [what, from, to] of [
    ['a ticket is good for ever', 'tickets.delete(id);                                  ', ';'], ['no look at the clock', "if (r.steps / STEPS_PER_SECOND", 'if (false && r.steps'], ['a run may come at any time', 'if (waited > mostMs)', 'if (false)'],
    ['the seed is the log\'s', 'seed: t.seed, params', 'seed: new DataView(log.buffer).getUint32(16, true), params'], ['any log counts', 'if (!r.ok)', 'if (false)'], ['a stop of the engine is the player\'s fault', "r.reasonName === 'MEMORY' ||", 'false &&'],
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
