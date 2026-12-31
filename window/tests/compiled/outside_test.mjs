// The parts of run.mjs that need another process or the language's own programs: the JavaScript engine's stack, the corpus of tests/lang, the command.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { execFileSync, spawnSync } from 'node:child_process';
import { DIST, ROOT, WINDOW, api, module, proofData, text } from '../wasm/data.mjs';
import { readSample } from '../wasm/proof.mjs';
import { playBoth } from './both.mjs';
import { make } from './games.mjs';
import { mod, renamed } from './compiled_test.mjs';

// The deepest calls that the notes of a game.wasm allow, with the baseline code only (--liftoff-only: every variable has its 8 bytes on the stack) and with the
// optimised code only, in 700 of Node's 984 KB: a trap of the game, never a stop of the engine.
export async function stackTests(s) {
  const child = (flags, stack, more = []) => JSON.parse(execFileSync(process.execPath, [...flags, '--stack-size=' + stack, path.join(WINDOW, 'tests/compiled/stack_child.mjs'), ...more], { encoding: 'utf8', maxBuffer: 1 << 24 }));
  for (const flags of [['--liftoff-only'], ['--no-liftoff']]) for (const [kind, v] of Object.entries(child(flags, 700))) s.ok(/^2 .*depth/.test(v.first) && v.next === 7, `${flags[0]}, ${kind}: ${v.depth} levels end in a trap of the game`, JSON.stringify(v));
  const over = child(['--liftoff-only'], 700, ['beyond']);
  s.control(Object.entries(over).filter(([, v]) => v.first === 'crash').map(([k]) => k), 'four times the levels that the notes allow stop the engine');
  s.eq(Object.values(over).filter((v) => v.first === 'crash' && (v.replay !== 'ENGINE_STOPPED' || v.next !== 7)), [], 'and then replay says ENGINE_STOPPED, no verdict, and the next game plays');
}

// Every program of tests/lang with a main() -> i64 becomes a game whose step calls it, at three limits. EW_FUZZ=N: also N programs of tools/fuzz/gen.py (needs Python), from
// the seed EW_FUZZ_SEED (default 1) on.
const LIMITS = [{}, { workStep: 1700 }, { depth: 12 }];
export async function corpusTests(s) {
  const dir = path.join(ROOT, 'tests/lang'), files = fs.readdirSync(dir).filter((f) => /^(runtime|valid)_.*\.ember$/.test(f)).sort();
  await sweep(s, 'the programs of tests/lang', files.map((f) => [f, () => fs.readFileSync(path.join(dir, f), 'utf8')]), 500);
  const n = Number(process.env.EW_FUZZ || 0), from = Number(process.env.EW_FUZZ_SEED || 1);
  if (n) await sweep(s, `${n} random programs from seed ${from}`, Array.from({ length: n }, (_, i) => ['seed ' + (from + i), () => execFileSync('python3', ['-B', path.join(ROOT, 'tools/fuzz/gen.py'), '--seed', String(from + i)], { encoding: 'utf8' })]), n / 2);
}
async function sweep(s, what, programs, least) {
  let engine = await api.createEngine({ module }), compared = 0, plays = 0, trapped = 0, refused = 0, changed = null; const bad = [];
  for (const [name, read] of programs) {
    const program = read(); if (!/fn main\(\)\s*->\s*i64/.test(program)) continue;
    const source = program.replace(/@entry\s*(?=fn main)/, '') + '\n@on_step fn ew_step__() { let r__: i64 = main(); result(0, r__ >> 32); result(1, r__ & 4294967295); }\n', m = await make(source);
    if (m.wasm === null) { if (m.diagnostics.some((d) => d.kind === 'compiled')) refused++; continue; }
    const compiled = mod(m.wasm); let ran = false;
    for (const limits of LIMITS) {
      try { const r = playBoth([engine, engine], { source, compiled, seed: 1, limits, records: [{}, {}, {}] }, { pictures: 0 }); ran = true; plays++; if (r.steps < 3) trapped++; if (r.problem) bad.push(`${name} ${JSON.stringify(limits)}: ${r.problem}`); } catch (e) {
        if (e.code !== 'compiled') { bad.push(`${name} ${JSON.stringify(limits)}: ${e.message}`); engine = await api.createEngine({ module }); }       // (a depth below what it was made for is refused, and that is right)
      }
    }
    if (ran) compared++;
    if (ran && changed === null) {            // control: the same program with one number of its step changed, its notes made to name the original source, must be told apart
      const other = source.replace('result(0, r__ >> 32)', 'result(0, (r__ >> 32) + 1)'), x = await make(other);
      changed = x.wasm === null ? [] : [playBoth([engine, engine], { source, compiled: mod(await renamed(x.wasm, source)), seed: 1, limits: {}, records: [{}, {}, {}] }, { pictures: 0 }).problem].filter((p) => p !== '');
    }
  }
  s.control(changed || [], `${what}: a game.wasm with one number changed`);
  s.ok(bad.length === 0 && compared >= least && trapped > plays / 20, `${what}: ${compared} compiled and played ${plays} times both ways (${trapped} stopped inside), ${refused} stay on the interpreter`, bad.slice(0, 3).join('\n') || `${compared} compared, at least ${least} wanted`);
}

export async function commandTests(s) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ew-compile-')), at = (f) => path.join(dir, f);
  // only files of the built folder, copied: nothing of this repository is in reach
  for (const f of ['ember_window.wasm', 'ember_window_compile.wasm', 'ember_window_compile.mjs']) fs.copyFileSync(path.join(DIST, f), at(f));
  const run = (...args) => { const r = spawnSync(process.execPath, [at('ember_window_compile.mjs'), ...args.map((a) => (a.startsWith('-') ? a : at(a)))], { encoding: 'utf8', cwd: os.tmpdir() }); return [r.status, (r.stdout + r.stderr).split(dir + path.sep).join('').trim()]; };
  const d = proofData(), sample = readSample(d.sample), engine = await api.createEngine({ module });
  fs.writeFileSync(at('arena.ember'), d.sampleSource); fs.writeFileSync(at('run.log'), sample.log); fs.writeFileSync(at('bad.ember'), '@on_step fn t() {\n  oops();\n}'); fs.writeFileSync(at('try.ember'), '@on_step fn t() {\n  try { result(0, 1); } catch (e) {}\n}');
  let r = run('arena.ember', 'arena.wasm', '--check', 'run.log');
  s.ok(r[0] === 0 && /in 1 played run$/.test(r[1]), 'the command makes a game.wasm out of the built files alone and checks it with a played run: ' + r[1], JSON.stringify(r));
  const got = engine.replay({ source: d.sampleSource, seed: sample.seed, limits: sample.limits, log: sample.log, anyEngine: true, compiled: mod(fs.readFileSync(at('arena.wasm'))) });
  s.eq([got.ok, got.stateHash], [true, sample.stateHash], 'and that is the game');
  r = run('bad.ember', 'bad.wasm'); s.ok(r[0] === 1 && r[1].includes('bad.ember:2:') && !fs.existsSync(at('bad.wasm')), 'a source with an error: exit code 1, file and line, nothing written', JSON.stringify(r));
  r = run('try.ember', 'try.wasm'); s.ok(r[0] === 3 && r[1].includes('try.ember:2:0 compiled: try, catch') && !fs.existsSync(at('try.wasm')), 'a game that cannot be compiled: exit code 3, the line and why, nothing written', JSON.stringify(r));
  s.eq([run()[0], run('arena.ember')[0], run('no.ember', 'no.wasm')[0]], [2, 2, 1], 'usage, and a file that is not there');
  fs.copyFileSync(path.join(DIST, '..', 'ember_window_compile.wasm'), at('ember_window_compile.wasm'));
  r = run('arena.ember', 'other.wasm'); s.ok(r[0] === 1 && /belongs to the engine [0-9a-f]{64}, and this is/.test(r[1]), 'the two .wasm files of different builds are refused', JSON.stringify(r));
}
