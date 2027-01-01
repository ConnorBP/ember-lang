// T7: a run after another run, after every kind of end, and beside another run, is the run of a fresh instance; many runs leave no memory behind.
// T3, the part of the built module: what @on_draw writes is put back.
import { api, module, text } from './data.mjs';
import { hostileSources } from '../contract/hostile_sources.mjs';
import { thrown } from './loader_test.mjs';

const GAME = text('tests/contract/contract_game.ember'), ARENA = text('sample/arena.ember');
const input = (i) => ({ keys: i % 7 < 3 ? [4, 113] : [26], mouseX: (i * 37) % 1200 - 600, mouseY: (i * 11) % 700 - 350, buttons: i % 5 === 0 ? 1 : 0, wheel: i % 50 === 0 ? 1 : 0, mouseIn: true, focused: true });
const told = (run) => JSON.stringify([run.status(), run.steps(), run.stateHash(), run.results(), run.unitsRun(), Array.from(run.takeLog()), run.diagnostics()]);
/** plays a game to an end of the test's choice and says everything a run tells; extra steps are the control's fault */
function played(engine, source, seed, steps, extra = 0) {
  const run = engine.start({ source, seed }); for (let i = 0; i < steps + extra; i++) run.step(input(i));
  const out = told(run); run.destroy(); return out;
}
// what may have happened in the instance before
const BEFORE = {
  'a whole run': (e) => played(e, GAME, 99, 300),
  'a run that was never destroyed': (e) => { const r = e.start({ source: GAME, seed: 5 }); r.step(input(3)); },
  'a trap in a step': (e) => { const r = e.start({ source: 'global a: i64[4]; global xs: i64[..];\n@on_step fn t() { push(xs, step()); let mut i: i64 = 9; a[i] = 1; }', seed: 1 }); if (r.step() !== 2) throw new Error('no trap'); r.destroy(); },
  'a trap in @entry': (e) => { if (thrown(() => e.start({ source: 'global a: i64[4];\n@entry fn e() { let mut i: i64 = 9; a[i] = 1; }\n@on_step fn t() { }', seed: 1 })) !== 'trap') throw new Error('no trap'); },
  'a trap in @on_draw': (e) => { const r = e.start({ source: 'global a: i64[4]; global xs: i64[..];\n@on_step fn t() { push(xs, 1); }\n@on_draw fn d() { xs[0] = 5; let mut i: i64 = 9; a[i] = 1; }', seed: 1 }); r.step(); if (r.draw(0, 640, 360) !== null) throw new Error('no trap'); r.destroy(); },
  'a source that does not compile': (e) => { if (thrown(() => e.start({ source: '@on_step fn t() { x = 1; }', seed: 1 })) !== 'compile') throw new Error('it compiled'); },
  'too many unknown names': (e) => {
    let d = []; try { e.start({ source: hostileSources(262144).find(([n]) => n === 'unknown_calls')[1], seed: 1 }); } catch (x) { d = x.diagnostics; }
    if (!d.some((l) => l.text.includes('too many unknown names'))) throw new Error('it did not stop at the names');
  },
  'a list that filled its memory': (e) => { const r = e.start({ source: 'global xs: i64[..];\n@on_step fn t() { while (true) { push(xs, 1); } }', seed: 1, limits: { workStep: 100000000 } }); if (r.step() !== 2) throw new Error('no trap'); r.destroy(); },
  'an endless loop stopped by its budget': (e) => { const r = e.start({ source: '@on_step fn t() { while (true) { } }', seed: 1 }); if (r.step() !== 2) throw new Error('no trap'); r.destroy(); },
  'recursion to the limit': (e) => { const r = e.start({ source: 'fn f(n: i64) -> i64 { return f(n + 1) + 1; }\n@on_step fn t() { let x: i64 = f(0); }', seed: 1 }); if (r.step() !== 2) throw new Error('no trap'); r.destroy(); },
  'a refused log': (e) => { if (e.replay({ source: GAME, seed: 1, log: new Uint8Array(200) }).reason !== 3) throw new Error('not refused'); },
  'a game with sprites, music and drawing': (e) => { const r = e.start({ source: ARENA, seed: 8, sound: true }); for (let i = 0; i < 200; i++) { r.step(input(i)); r.draw(i % 256, 480, 270); r.sounds(); } r.destroy(); },
};
const DRAWS = `struct P { x: i64; f: f64; }
global n: i64 = 5; global a: i64[4]; global p: P; global xs: i64[..]; global m: map[i64]i64; global b: i64[..4];
fn scribble() { n = 99; a[1] = rnd(1000); p.x = 7; p.f = 0.25; xs[0] = 1000 + rnd(50); m[3] = rnd(50); b[0] = 77; }
@entry fn e() { push(xs, 1); push(xs, 2); m[3] = 4; push(b, 1); }
@on_step fn t() { n += rnd(10); xs[0] += 1; m[3] += 1; result(0, n); STEP }
@on_draw fn d() { cls(0x000000ff); DRAW rect(n, xs[0], 5 + m[3], 5 + a[1]); }`;

export async function stateTests(s) {
  const shared = await api.createEngine({ module });
  const want = played(await api.createEngine({ module }), GAME, 42, 400);
  for (const [what, happen] of Object.entries(BEFORE)) { happen(shared); s.ok(played(shared, GAME, 42, 400) === want, 'T7 a run after ' + what + ' is the run of a fresh instance'); }
  s.control(played(shared, GAME, 42, 400, 1) === want ? [] : [1], 'T7 a run with one step more is not taken for the same');
  // side by side, step by step in turns, one of them a game that draws and sounds
  const x = shared.start({ source: GAME, seed: 42 }), y = shared.start({ source: ARENA, seed: 7, sound: true }), z = shared.start({ source: GAME, seed: 43 });
  for (let i = 0; i < 400; i++) { x.step(input(i)); y.step(input(i)); y.draw(i % 256, 480, 270); z.step(input(400 - i)); }
  const alone = await api.createEngine({ module });
  s.eq([told(x) === want, told(y) === played(alone, ARENA, 7, 400), told(z) !== want], [true, true, true], 'T7 three runs in turns: each as if it were alone');
  // (y was played with sound and pictures, the run beside it with neither: also the units are the same, so no limit can end one of them and not the other)
  const tune = shared.start({ source: ARENA, seed: 7, sound: true }); let notes = 0; for (let i = 0; i < 600; i++) { tune.step(input(i)); const q = tune.sounds(); notes += Math.max(0, q.records.length / 5 - q.musicFrom); }
  s.ok(notes > 50 && tune.diagnostics().length === 0, 'the sample\'s tune can be read and plays', `${notes} notes, ${JSON.stringify(tune.diagnostics())}`); tune.destroy();
  x.destroy(); s.ok(y.step() === 0 && z.step() === 0, 'and two go on when the third is destroyed'); y.destroy(); z.destroy();
  s.eq(shared.replay({ source: GAME, seed: 42, log: Uint8Array.from(JSON.parse(want)[5]) }).stateHash, JSON.parse(want)[2], 'the log of such a run replays to the same hash');

  // memory: 600 games of every kind, and how much of the 96 MiB can still be had: after 20 rounds of them and at the end the same. (The size of the memory alone would not show a loss that
  // fits into the holes the large ones have left. The engine gives its kept sources back when it is asked for all there is.)
  const Real = WebAssembly.Instance; let held = -100;      // (the hundredth start of the control)
  const lost = async (list) => {
    let x; WebAssembly.Instance = function Instance(m, given) { const i = new Real(m, given); x = i.exports; return i; }; let e; try { e = await api.createEngine({ module }); } finally { WebAssembly.Instance = Real; }
    const room = () => { let sum = 0; const held = []; for (let n = 1 << 24; n >= 4096; n >>= 1) for (let p; (p = x.ew_alloc(n)) !== 0;) { held.push(p); sum += n; } for (const p of held) x.ew_free(p); return sum; };
    let before = 0; for (let i = 0; i < 600; i++) { if (i === 20 * list.length) before = room(); list[i % list.length](e); } return [before - room(), before];
  };
  const kinds = Object.values(BEFORE), [gone, had] = await lost(kinds.filter((_, i) => i !== 1));
  s.ok(had > 50e6 && gone <= 16384, `600 runs leave nothing behind (${had} bytes to be had after 220, ${gone} fewer after 600)`);
  const [some] = await lost([...kinds.filter((_, i) => i < 5 && i !== 1), (e) => { const r = e.start({ source: GAME, seed: 5 }); if (!held++) r.step(input(3)); else r.destroy(); }]); s.control(some > 16384 ? [some] : [], 'one single run is never destroyed');
  const leaky = await api.createEngine({ module }), was = leaky.memoryBytes(); held = 0;
  s.eq(thrown(() => { for (;;) { leaky.start({ source: ARENA, seed: 1 }); held++; } }), 'memory', 'runs that are never destroyed fill the memory until start throws the code memory (' + held + ' of the sample at once)');
  s.control(held > 10 && leaky.memoryBytes() > was ? [1] : [], 'and the memory had grown');

  // An instance that is nearly full: an honest run that needs memory for its lists is played, or there is no verdict (MEMORY, or the engine was stopped); never TRAP.
  const LISTS = 'global xs: i64[..]; global m: map[i64]i64;\n@on_step fn t() { for (i in 0..2000) { push(xs, i); m[len(xs)] = i; } result(0, len(xs)); if (step() == 60) { finish(1); } }';
  const full = await api.createEngine({ module }), honest = full.start({ source: LISTS, seed: 1 }); while (honest.step() === 0);
  const honestLog = honest.takeLog(), said = {}, holds = []; honest.destroy();
  for (;;) {
    try { const r = full.start({ source: 'global xs: i64[..];\n@on_step fn t() { for (i in 0..1000) { push(xs, i); } }', seed: 1 }); holds.push(r); for (let i = 0; i < 60; i++) r.step(); } catch (e) { if (e.code !== 'memory') throw e; break; }
    const r = full.replay({ source: LISTS, seed: 1, log: honestLog }); said[r.reasonName] = (said[r.reasonName] || 0) + 1;
    if (r.reasonName === 'MEMORY' && r.steps > 0) said.inside = (said.inside || 0) + 1;
  }
  s.ok(said.OK > 10 && said.inside > 0 && Object.keys(said).every((k) => ['OK', 'MEMORY', 'ENGINE_STOPPED', 'inside'].includes(k)), 'an honest log in an engine that fills up with other runs: played, or no verdict, never a trap', JSON.stringify(said));
  for (const r of holds) r.destroy(); s.eq(full.replay({ source: LISTS, seed: 1, log: honestLog }).reasonName, 'OK', 'and when they are gone it is played again');

  // T3
  const hashes = (step, draw, frames) => {
    const run = shared.start({ source: DRAWS.replace('STEP', step).replace('DRAW', draw), seed: 6 }), out = []; let words = 0;
    for (let i = 0; i < 50; i++) { run.step(); for (let k = 0; k < frames(i); k++) { const p = run.draw(k * 80, 640, 360); if (p) words += p.words.length; } out.push(run.stateHash()); }
    run.destroy(); return { all: out.join(), words };
  };
  const still = hashes('', 'scribble();', () => 0);
  const drawn = hashes('', 'scribble();', (i) => i % 4);
  s.ok(drawn.all === still.all && drawn.words > 0, 'T3 @on_draw writes to globals, a list, a map and a bounded list and draws random numbers: the hash after each of 50 steps is that of the run without drawing', `${drawn.words} words drawn`);
  s.control(hashes('scribble();', '', () => 0).all === still.all ? [] : [1], 'T3 the same lines in @on_step do change it');
}
