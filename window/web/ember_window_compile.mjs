// ember_window_compile.mjs - makes a game.wasm out of a game's source, for whoever builds a page or a server: node ember_window_compile.mjs game.ember game.wasm. It needs
// the files that lie beside it (ember_window.wasm, ember_window_compile.wasm) and nothing else. Neither a page nor a server ever loads it. Types: ember_window_compile.d.ts;
// docs/planning/plan_EMBER_WINDOW_COMPILED.md. Written within the rules of window/tools/bundle.mjs.
import { STATUS, MOST_LIMITS, LOG } from './ember_window_const.mjs';
import { Core, EmberWindowError, encoder, notAModule } from './ember_window_module.mjs';
import { createEngine } from './ember_window_engine.mjs';

const PLACES_BYTES = 12;

/** { engine, compiler, source } -> { wasm, diagnostics }: the bytes of game.wasm, or null and why. engine and compiler: the compiled ember_window.wasm and ember_window_compile.wasm. */
export async function compileGame({ engine, compiler, source }) {
  const text = typeof source === 'string' ? encoder.encode(source) : source;
  if (!(text instanceof Uint8Array)) throw new EmberWindowError('use', 'source: the game as text or as its bytes (a Uint8Array)');
  const e = new Core(engine);
  let c;
  try { if (WebAssembly.Module.exports(compiler).every((x) => x.name !== 'ew_compile')) throw new EmberWindowError('module', 'compiler: this module is not ember_window_compile.wasm'); c = new Core(compiler); } catch (x) {
    throw x instanceof EmberWindowError ? x : new EmberWindowError('module', 'compiler: the compiled ember_window_compile.wasm' + notAModule(compiler));
  }
  if (e.hash() !== c.hash()) throw new EmberWindowError('module', `ember_window_compile.wasm belongs to the engine ${c.hash()}, and this is ${e.hash()}: take both files from one build`);
  e.call('ew_game_places', e.scratch);
  const places = c.put(e.bytes().slice(e.scratch, e.scratch + PLACES_BYTES)), at = c.put(text);
  const run = places === 0 || at === 0 ? 0 : c.call('ew_compile', at, text.length, places);
  if (run === 0) throw new EmberWindowError('memory', 'no memory left for this game');
  return { wasm: c.copyOf('ew_module', run), diagnostics: c.diagnostics(run) };
}

/** Plays both ways and says where they part; '' when they do not. Without a log: 600 steps with nothing held, looked at after every one. With one: the whole of it. */
export async function sameBothWays({ engine, source, compiled, log }) {
  const e = await createEngine({ module: engine }), of = (r) => JSON.stringify(r);
  if (log) {
    const d = new DataView(log.buffer, log.byteOffset), ask = { source, log, seed: d.getUint32(LOG.AT_SEED, true), anyEngine: true, limits: {
      steps: MOST_LIMITS.steps, logBytes: MOST_LIMITS.logBytes, workRun: MOST_LIMITS.workRun, workStep: d.getUint32(LOG.AT_WORK_STEP, true), workEntry: d.getUint32(LOG.AT_WORK_ENTRY, true), depth: d.getUint32(LOG.AT_DEPTH, true) } };
    const a = of(e.replay(ask)), b = of(e.replay({ ...ask, compiled }));
    return a === b ? '' : `interpreted ${a}, compiled ${b}`;
  }
  const say = (r) => `${r.status()} ${r.steps()} ${r.units()} ${r.unitsRun()} ${r.stateHash()} ${of(r.results())} ${of(r.diagnostics())}`;
  let a, b;
  const begin = (more) => { try { return e.start({ source, seed: 1, limits: { workRun: MOST_LIMITS.workRun }, ...more }); } catch (x) { if (x.code !== 'trap') throw x; return x.message; } };
  a = begin({}); b = begin({ compiled });
  if (typeof a === 'string' || typeof b === 'string') return a === b ? '' : `@entry: interpreted ${typeof a === 'string' ? a : 'ran'}, compiled ${typeof b === 'string' ? b : 'ran'}`;
  for (let n = 0; ; n++) {
    if (say(a) !== say(b)) return `after step ${n}: interpreted ${say(a)}, compiled ${say(b)}`;
    if (n === 600 || a.status() !== STATUS.RUNNING) return '';
    a.step(); b.step();
  }
}

async function command(args) {
  const builtin = 'node:', { default: fs } = await import(builtin + 'fs'), { default: path } = await import(builtin + 'path');
  const names = [], logs = [];
  for (let i = 0; i < args.length; i++) if (args[i] === '--check') logs.push(args[++i]); else names.push(args[i]);
  if (names.length !== 2 || names.some((n) => n.startsWith('-')) || logs.includes(undefined)) {
    console.error('usage: node ember_window_compile.mjs GAME.ember GAME.wasm [--check RUN.log]...\nexit code: 0 made; 1 the source or a file is wrong; 2 usage; 3 the game uses something that only the interpreter has (nothing is written)');
    return 2;
  }
  const beside = path.dirname(fs.realpathSync(process.argv[1])), load = async (f) => WebAssembly.compile(fs.readFileSync(path.join(beside, f)));
  const source = fs.readFileSync(names[0]), engine = await load('ember_window.wasm'), compiler = await load('ember_window_compile.wasm');
  const { wasm, diagnostics } = await compileGame({ engine, compiler, source });
  for (const d of diagnostics) console.error(`${names[0]}:${d.line}:${d.column} ${d.kind}: ${d.text}`);
  if (wasm === null) {
    const sound = diagnostics.every((d) => d.kind === 'compiled' || d.kind === 'warn');
    console.error(sound ? 'not made: this game runs on the interpreter as it is, and cannot be compiled ahead of time' : 'not made: the source has errors');
    return sound ? 3 : 1;
  }
  const compiled = await WebAssembly.compile(wasm);
  for (const log of [null, ...logs]) {
    const parted = await sameBothWays({ engine, source, compiled, log: log === null ? null : fs.readFileSync(log) });
    if (parted !== '') { console.error(`not made: compiled and interpreted differ${log === null ? '' : ' in ' + log}: ${parted}\nPlease report this; the game runs on the interpreter.`); return 1; }
  }
  fs.writeFileSync(names[1], wasm);
  console.log(`${names[1]}: ${wasm.length} bytes, the same as the interpreter in 600 steps without input${logs.length ? ` and in ${logs.length} played run${logs.length > 1 ? 's' : ''}` : ''}`);
  return 0;
}
if (typeof process !== 'undefined' && /(^|[\\/])ember_window_compile\.mjs$/.test((process.argv || [])[1] || '')) {
  try { process.exitCode = await command(process.argv.slice(2)); } catch (e) { console.error('ember_window_compile: ' + (e && e.message)); process.exitCode = 1; }
}
