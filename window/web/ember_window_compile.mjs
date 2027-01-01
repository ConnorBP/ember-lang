// ember_window_compile.mjs - makes a game.wasm out of a game's source, for whoever builds a page or a server: node ember_window_compile.mjs game.ember game.wasm. It needs
// the files that lie beside it (ember_window.wasm, ember_window_compile.wasm) and nothing else. Neither a page nor a server ever loads it. Types: ember_window_compile.d.ts;
// docs/planning/plan_EMBER_WINDOW_COMPILED.md. Written within the rules of window/tools/bundle.mjs.
import { DEFAULT_LIMITS, GAME_SECTION, STATUS, MOST_LIMITS, LOG, MOST_PARAMS, PARAM_BYTES, REASON } from './ember_window_const.mjs';
import { Core, EmberWindowError, encoder, notAModule } from './ember_window_module.mjs';
import { createEngine } from './ember_window_engine.mjs';

const PLACES_BYTES = 12;
const DEPTHS_AT = 100;          // in the notes: u32 least and u32 most limits.depth that the game is good for (core/ember_window.hpp, "EWGM")
const IDLE_STEPS = 600, PICTURE_EVERY = 20;
const PLAYED = [REASON.OK, REASON.AFTER_FINISH, REASON.NOT_FINISHED, REASON.TRAP, REASON.WORK];      // every other reason: the log was refused before a step was played
const LOG_MAGIC = 0x474c5745;    // "EWLG"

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
  let run = 0;
  if (places !== 0 && at !== 0) try { run = c.call('ew_compile', at, text.length, places); } catch (x) {
    throw x.code !== 'crash' ? x : new EmberWindowError('crash', 'the stack of the JavaScript engine was too small for a function with very many branches one after another: split it, or call compileGame in a thread with a larger one (node:worker_threads, resourceLimits: { stackSizeMb: 64 })');
  }
  if (run === 0) throw new EmberWindowError('memory', 'no memory left for this game');
  return { wasm: c.copyOf('ew_module', run), diagnostics: c.diagnostics(run) };
}

/** Plays both ways and says where they part; '' when they do not. Without a log: 600 steps with nothing held and with these params, looked at after every one, and some pictures. With
 *  one: the whole of it, with the seed, the limits and the params that stand in it. */
export async function sameBothWays(options) { return (await playedBothWays(options)).parted; }

// { parted: as above, entry: what stopped both in @entry, '' when nothing did }
async function playedBothWays({ engine, source, compiled, log, params }) {
  const e = await createEngine({ module: engine }), of = (r) => JSON.stringify(r), answer = (parted, entry = '') => ({ parted, entry });
  if (log) {
    const d = new DataView(log.buffer, log.byteOffset, log.byteLength), count = log.byteLength < LOG.HEAD ? 0 : d.getUint32(LOG.AT_PARAMS, true);
    if (log.byteLength < LOG.HEAD || d.getUint32(0, true) !== LOG_MAGIC) throw new EmberWindowError('use', 'log: this is not what takeLog() gives');
    // (a number that does not fit the file is the reader's to refuse: it is asked with none)
    const own = count > MOST_PARAMS || LOG.HEAD + PARAM_BYTES * count > log.byteLength ? [] : Array.from({ length: count }, (_, i) => d.getBigInt64(LOG.HEAD + PARAM_BYTES * i, true));
    const ask = { source, log, seed: d.getUint32(LOG.AT_SEED, true), params: own, anyEngine: true, limits: {
      steps: MOST_LIMITS.steps, logBytes: MOST_LIMITS.logBytes, workRun: MOST_LIMITS.workRun, workStep: d.getUint32(LOG.AT_WORK_STEP, true), workEntry: d.getUint32(LOG.AT_WORK_ENTRY, true), depth: d.getUint32(LOG.AT_DEPTH, true) } };
    const played = e.replay(ask), a = of(played), b = of(e.replay({ ...ask, compiled }));
    if (a === b && !PLAYED.includes(played.reason)) throw new EmberWindowError('use', `log: it could not be played, so it says nothing (${played.reasonName}${played.reason === REASON.SOURCE ? ': it was recorded with another source' : ''})`);
    return answer(a === b ? '' : `interpreted ${a}, compiled ${b}`);
  }
  const say = (r) => `${r.status()} ${r.steps()} ${r.units()} ${r.unitsRun()} ${r.stateHash()} ${of(r.results())} ${of(r.diagnostics())} ${of(r.takeTrace())}`;
  const picture = (r, n) => { const p = r.draw(n & 255, 640, 360); return p === null ? 'none ' + say(r) : `${p.cut} ${p.words.join()} ${r.units()}`; };
  // the usual depth of calls, or the nearest that the game was made for
  const notes = WebAssembly.Module.customSections(compiled, GAME_SECTION)[0], at = notes && notes.byteLength > DEPTHS_AT + 8 ? new DataView(notes) : null;
  const depth = at === null ? DEFAULT_LIMITS.depth : Math.min(Math.max(DEFAULT_LIMITS.depth, at.getUint32(DEPTHS_AT, true)), at.getUint32(DEPTHS_AT + 4, true));
  let a, b;
  const begin = (more) => { try { return e.start({ source, seed: 1, params, limits: { workRun: MOST_LIMITS.workRun, depth }, ...more }); } catch (x) { if (x.code !== 'trap') throw x; return x.message; } };
  a = begin({}); b = begin({ compiled });
  if (typeof a === 'string' || typeof b === 'string') return a === b ? answer('', a) : answer(`@entry: interpreted ${typeof a === 'string' ? a : 'ran'}, compiled ${typeof b === 'string' ? b : 'ran'}`);
  for (let n = 0; ; n++) {
    const x = say(a), y = say(b);
    if (x !== y) return answer(`after step ${n}: interpreted ${x}, compiled ${y}`);
    if (n % PICTURE_EVERY === 0 && picture(a, n) !== picture(b, n)) return answer(`in the picture after step ${n}`);
    if (n === IDLE_STEPS || a.status() !== STATUS.RUNNING) return answer('');
    a.step(); b.step();
  }
}

async function command(args) {
  const builtin = 'node:', { default: fs } = await import(builtin + 'fs'), { default: path } = await import(builtin + 'path');
  const names = [], logs = [], lists = [];
  for (let i = 0; i < args.length; i++) if (args[i] === '--check') logs.push(args[++i]); else if (args[i] === '--params') lists.push(args[++i]); else names.push(args[i]);
  if (names.length !== 2 || names.some((n) => n.startsWith('-')) || logs.includes(undefined) || lists.includes(undefined) || lists.length > 1) {
    console.error('usage: node ember_window_compile.mjs GAME.ember GAME.wasm [--params PARAMS.json] [--check RUN.log]...\n--params: the whole numbers that param() gives in the 600 steps without input, as a list (one beyond 2^53 - 1 as a text); a log has its own\nexit code: 0 made; 1 the source or a file is wrong; 2 usage; 3 the game uses something that only the interpreter has (nothing is written)');
    return 2;
  }
  const place = (f) => { try { return fs.realpathSync(f); } catch (e) { return path.resolve(f); } };
  if (place(names[0]) === place(names[1])) { console.error(`the game.wasm would be written over the source (${names[0]}): name another file`); return 2; }
  const beside = path.dirname(fs.realpathSync(process.argv[1])), load = async (f) => WebAssembly.compile(fs.readFileSync(path.join(beside, f)));
  let params = null;
  if (lists.length) try {
    const given = JSON.parse(fs.readFileSync(lists[0], 'utf8'));
    if (!Array.isArray(given)) throw new Error('not a list of whole numbers, such as [3, 0, 12]');
    params = given.map((v) => (typeof v === 'string' && /^-?\d+$/.test(v) ? BigInt(v) : v));
  } catch (e) { console.error(`${lists[0]}: ${e.message}`); return 1; }
  const source = fs.readFileSync(names[0]), engine = await load('ember_window.wasm'), compiler = await load('ember_window_compile.wasm');
  // (a function with a thousand branches can need more stack than Node's first thread has, 64 MB is enough for the largest that the language takes)
  const inThread = async () => { const { Worker } = await import(builtin + 'worker_threads'); return new Promise((done, fail) => { const w = new Worker(process.argv[1], { workerData: { engine, compiler, source }, resourceLimits: { stackSizeMb: 64 } }); w.on('message', done); w.on('error', fail); }); };
  const { wasm, diagnostics } = await compileGame({ engine, compiler, source }).catch((e) => { if (!(e instanceof EmberWindowError) || e.code !== 'crash') throw e; return inThread(); });
  for (const d of diagnostics) console.error(`${names[0]}:${d.line}:${d.column} ${d.kind}: ${d.text}`);
  if (wasm === null) {
    const sound = diagnostics.every((d) => d.kind === 'compiled' || d.kind === 'warn');
    console.error(sound ? 'not made: this game runs on the interpreter as it is, and cannot be compiled ahead of time' : 'not made: the source has errors');
    return sound ? 3 : 1;
  }
  const compiled = await WebAssembly.compile(wasm); let idle = '600 steps without input', note = '';
  for (const log of [null, ...logs]) {
    let parted, entry;
    try { ({ parted, entry } = await playedBothWays({ engine, source, compiled, params, log: log === null ? null : fs.readFileSync(log) })); } catch (e) { if (!(e instanceof EmberWindowError) || (log === null && e.code !== 'use')) throw e; console.error(`not made: ${log === null ? lists[0] : log}: ${e.message}`); return 1; }
    if (log === null && entry !== '') { idle = 'a start that stopped at once'; note = `\nthe start: ${entry}` + (params === null && /\bparam\(/.test(entry) ? '; give the game a list with --params' : ''); }
    if (parted !== '') { console.error(`not made: compiled and interpreted differ${log === null ? '' : ' in ' + log}: ${parted}\nPlease report this; the game runs on the interpreter.`); return 1; }
  }
  fs.writeFileSync(names[1], wasm);
  console.log(`${names[1]}: ${wasm.length} bytes, the same as the interpreter in ${idle}${logs.length ? ` and in ${logs.length} played run${logs.length > 1 ? 's' : ''}` : ''}${note}`);
  return 0;
}
if (typeof process !== 'undefined' && /(^|[\\/])ember_window_compile\.mjs$/.test((process.argv || [])[1] || '')) {
  const node = 'node:', { isMainThread, parentPort, workerData } = await import(node + 'worker_threads');
  if (!isMainThread) parentPort.postMessage(await compileGame(workerData));
  else try { process.exitCode = await command(process.argv.slice(2)); } catch (e) { console.error('ember_window_compile: ' + (e && e.message)); process.exitCode = 1; }
}
