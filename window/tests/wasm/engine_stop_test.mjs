// T12: the JavaScript engine stops the module in the middle of a call, or there is no memory. With the stand-in core (standin.cpp, ew_standin.wasm beside dist),
// whose "source" is the word that says where. Then the limit on the work of a whole run, with the real module.
import fs from 'node:fs';
import path from 'node:path';
import { DIST, api, module } from './data.mjs';
import { makeLog, ZERO } from '../contract/reference.mjs';
import { thrown, thrownLater } from './loader_test.mjs';
import crypto from 'node:crypto';

const { DEFAULT_LIMITS } = api;

/** What is wrong with a loader when the module is stopped in `where`. */
async function problems({ createEngine }, standin) {
  const bad = [], want = (ok, text) => { if (!ok) bad.push(text); }, seed = 1, code = (f) => { try { f(); return 'nothing'; } catch (e) { return e.code || 'another error: ' + e; } };
  const engine = await createEngine({ module: standin });
  const works = (after) => { const c = code(() => { const r = engine.start({ source: 'fine', seed }); if (r.step() !== 0 || r.steps() !== 1) bad.push('after ' + after + ' a run does not play'); r.destroy(); }); want(c === 'nothing', `after ${after} the next start gives ${c}`); };
  works('nothing');
  const alive = engine.start({ source: 'fine', seed }), run = engine.start({ source: 'step', seed });
  want(code(() => run.step()) === 'crash', 'a stop in step() is not a crash');
  want(['step', 'status', 'results', 'stateHash', 'takeLog', 'diagnostics', 'view', 'sprites', 'draw', 'sounds', 'units', 'finished'].every((f) => code(() => run[f]()) === 'crash'), 'the lost run still answers');
  want(code(() => alive.step()) === 'crash' && code(() => alive.steps()) === 'crash', 'another run of the same instance still answers');
  want(code(() => { run.destroy(); alive.destroy(); }) === 'nothing', 'destroy() of a lost run throws'); want(code(() => run.step()) === 'use', 'a lost run that was destroyed says use');
  works('a stop in a step');
  for (const where of ['draw', 'results']) { const r = engine.start({ source: where, seed }); want(code(() => (where === 'draw' ? r.draw(0, 1, 1) : r.results())) === 'crash', 'a stop in ' + where); works('a stop in ' + where); }
  want(code(() => engine.start({ source: 'start', seed })) === 'crash', 'a stop in start'); works('a stop in start');
  const d = engine.start({ source: 'destroy', seed }); want(code(() => d.destroy()) === 'nothing', 'a stop in destroy() is thrown'); works('a stop in destroy');
  let r; want(code(() => { r = engine.replay({ source: 'replay', seed, log: new Uint8Array(96) }); }) === 'nothing', 'replay throws');
  want(JSON.stringify(r) === JSON.stringify({ ok: false, reason: 22, reasonName: 'ENGINE_STOPPED', steps: 0, units: 0, results: new Array(16).fill(0), finishReason: null, stateHash: '', diagnostics: [] }), 'a stop in replay: ' + JSON.stringify(r));
  works('a stop in replay');
  want(code(() => engine.start({ source: 'no memory', seed })) === 'memory', 'no memory for a run'); works('no memory');
  r = engine.replay({ source: 'no memory', seed, log: new Uint8Array(96) }); want(r.reason === 20 && r.reasonName === 'MEMORY' && r.ok === false && r.stateHash === '' && r.results.length === 16, 'no memory for a replay');
  const l = engine.start({ source: 'no memory for the log', seed }); want(code(() => l.takeLog()) === 'memory', 'no memory for the log'); l.destroy();
  return bad;
}

export async function stopTests(s) {
  const file = process.env.EW_STANDIN || path.join(DIST, '..', 'ew_standin.wasm');
  if (!fs.existsSync(file)) { s.ok(false, `T12 needs the stand-in core: ${file} is not there (window/tools/build_web.sh makes it; EW_STANDIN names another place)`); return; }
  const bytes = fs.readFileSync(file), standin = await WebAssembly.compile(bytes);
  s.eq(await problems(api, standin), [], 'T12 the module stopped in start, step, draw, results, destroy and replay, and no memory: the right code, and the next start works');
  // control: the same loader without the new instance
  const code = fs.readFileSync(path.join(DIST, 'ember_window.mjs'), 'utf8'), faulty = code.replace('if (core.dead) core = new Core(module); ', '');
  if (faulty === code) throw new Error('the control does not fit ember_window.mjs any more');
  const keeps = await import('data:text/javascript;base64,' + Buffer.from(faulty).toString('base64'));
  s.control(await problems(keeps, standin).catch((e) => [e.message]), 'T12 a loader that keeps the stopped instance');
  const mark = Buffer.from('STANDIN-ABI-VERSION\0'), at = bytes.indexOf(mark) + mark.length, other = Buffer.from(bytes); other[at] = 99;
  s.eq(await thrownLater(() => api.createEngine({ module: new WebAssembly.Module(other) })), 'module', 'a module of another interface version is refused');

  // the work of a whole run: a log of 100 bytes that asks for 36,000 idle steps, and a finish in the very step that reaches the limit
  const source = 'global n: i64;\n@on_step fn t() { let mut i: i64 = 0; while (i < 300) { i += 1; } n += 1; if (n == 50) { finish(1); } }', seed = 1, engine = await api.createEngine({ module });
  const idle = 'global n: i64;\n@on_step fn t() { let mut i: i64 = 0; while (i < 300) { i += 1; } n += 1; }', sha = (t) => new Uint8Array(crypto.createHash('sha256').update(t).digest());
  const log = (src, steps) => makeLog(new Array(steps).fill(ZERO), { seed, limits: DEFAULT_LIMITS, engine: Buffer.from(engine.hash, 'hex'), source: sha(src) });
  const workAfter = (src, steps) => { const run = engine.start({ source: src, seed }), out = [run.unitsRun()]; for (let i = 0; i < steps; i++) { run.step(); out.push(run.unitsRun()); } run.destroy(); return out; };
  const work = workAfter(source, 50), idleWork = workAfter(idle, 20)[20];
  const long = log(idle, 36000), r = engine.replay({ source: idle, seed, limits: { workRun: idleWork }, log: long });
  s.eq([long.length < 110, r.reasonName, r.ok, r.steps, r.units], [true, 'WORK', false, 20, idleWork], `T12 a log of ${long.length} bytes that asks for 36,000 steps ends after the step that reaches the limit of the run`);
  const f = (workRun) => { const q = engine.replay({ source, seed, limits: { workRun }, log: log(source, 50) }); return [q.ok, q.reasonName, q.steps]; };
  s.eq([f(work[50]), f(work[49])], [[true, 'OK', 50], [false, 'WORK', 49]], 'T12 a finish in the step that reaches it wins; one step earlier it does not');
  s.eq(thrown(() => f(0)), 'use', 'and a limit of 0 is refused');
}
