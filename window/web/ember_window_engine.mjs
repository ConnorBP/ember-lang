// ember_window_engine.mjs - createEngine: runs, replays, and the check of every argument. ember_window.mjs gives it to the world. It takes a compiled WebAssembly.Module
// and nothing else: it loads no file, compiles nothing, knows no page and does nothing when it is imported. Written within the rules of window/tools/bundle.mjs.
import { ABI_VERSION, LIMIT_NAMES, DEFAULT_LIMITS, LEAST_LIMITS, MOST_LIMITS, FLAG, STATUS, REASON, INPUT, INPUT_FLAG, SPRITE_KIND, MOST_PARAMS } from './ember_window_const.mjs';
import { Core, EmberWindowError, decoder, encoder } from './ember_window_module.mjs';

const SPRITE_IDS = 256;
const REASON_NAMES = Object.fromEntries(Object.entries(REASON).map(([name, number]) => [number, name]));

// ---- arguments
const wrong = (text) => new EmberWindowError('use', text);
const whole = (v, least, most) => typeof v === 'number' && Number.isInteger(v) && v >= least && v <= most;

// the bytes behind a Uint8Array or its like; null for anything else, and for one whose buffer was given away (postMessage, structuredClone)
function bytesOfView(v) {
  if (!ArrayBuffer.isView(v) || v.BYTES_PER_ELEMENT !== 1) return null;
  try { return new Uint8Array(v.buffer, v.byteOffset, v.byteLength); } catch (e) { return null; }
}

// An option in other letters (`limit`, `anyengine`) would be left out without a word, and the run be played by the default. Other names pass: they may be the caller's own.
const letters = (name) => name.toLowerCase().replace(/s$/, '');
function checkNames(options, names, what) {
  for (const name of Object.keys(options)) {
    const meant = names.includes(name) ? undefined : names.find((n) => letters(n) === letters(name));
    if (meant !== undefined) throw wrong(`${what}: there is no option '${name}'; it is written '${meant}'`);
  }
}

// The caller's params as numbers of 64 bits of our own, so that nothing he does with his list afterwards changes a run. Each value is read once.
const LISTS = ['[object BigInt64Array]', '[object Int32Array]'];
const shown = (v) => (typeof v === 'string' ? JSON.stringify(v.length > 40 ? v.slice(0, 40) + '...' : v) : typeof v === 'function' ? 'a function' : v !== null && typeof v === 'object' ? 'an object' : String(v));
function checkedParams(given) {
  if (given === undefined || given === null) return new BigInt64Array(0);
  const typed = ArrayBuffer.isView(given);
  if (!(typed ? LISTS.includes(Object.prototype.toString.call(given)) : Array.isArray(given))) throw wrong('params: an array of whole numbers (or a BigInt64Array or an Int32Array)');
  if (typed) try { BigInt64Array.prototype.values.call(given); } catch (e) { throw wrong('params: the buffer of this list was given away or made smaller'); }     // (its length says 0, which would be "no params")
  const count = given.length;
  if (!whole(count, 0, MOST_PARAMS)) throw wrong(`params: ${shown(count)} numbers, and a run takes at most ${MOST_PARAMS}`);
  const out = new BigInt64Array(count);
  for (let i = 0; i < count; i++) {
    const v = given[i];
    if (typeof v === 'bigint') {
      if (BigInt.asIntN(64, v) !== v) throw wrong(`params[${i}] is ${v}: it does not fit 64 bits`);
      out[i] = v;
    } else if (Number.isSafeInteger(v)) out[i] = BigInt(v);
    else throw wrong(`params[${i}] is ${shown(v)}: ` + (Number.isInteger(v) ? 'a whole number beyond 2^53 - 1 has to be a bigint (such as 9007199254740993n)' : 'whole numbers only'));
  }
  return out;
}

function checkedOptions(options, what) {
  if (options === null || typeof options !== 'object') throw wrong(what + ' takes an object');
  checkNames(options, ['source', 'seed', 'params', 'limits', 'compiled', 'record', 'sound', 'log', 'anyEngine'], what);
  const { source, seed, limits } = options;
  const isText = typeof source === 'string';
  if (!isText && bytesOfView(source) === null) throw wrong('source: the game as text or as its bytes (a Uint8Array)');
  if (!whole(seed, 0, 4294967295)) throw wrong('seed: a whole number from 0 to 4294967295');
  const all = { ...DEFAULT_LIMITS };
  if (limits !== undefined && limits !== null) {
    // (a Map or a list has nothing that Object.keys shows: it must not pass for "no limits given")
    if (Object.prototype.toString.call(limits) !== '[object Object]') throw wrong('limits: an object such as { steps: 3800 }');
    for (const name of Object.keys(limits)) if (!LIMIT_NAMES.includes(name)) throw wrong(`limits: there is no limit named '${name}' (${LIMIT_NAMES.join(', ')})`);
    for (const name of LIMIT_NAMES) {
      const value = limits[name];
      if (value === undefined) continue;
      if (!whole(value, LEAST_LIMITS[name], MOST_LIMITS[name])) throw wrong(`limits.${name}: a whole number from ${LEAST_LIMITS[name]} to ${MOST_LIMITS[name]}`);
      all[name] = value;
    }
  }
  const params = checkedParams(options.params), compiled = options.compiled ?? null, bytes = isText ? encoder.encode(source) : bytesOfView(source);     // (the source last: reading a list may run code of the caller's)
  if (bytes === null) throw wrong('source: its buffer was given away');
  return { source: bytes, seed, params, limits: all, compiled };
}

function bytesOfLog(log) {
  let bytes = bytesOfView(log);
  if (bytes === null && Object.prototype.toString.call(log) === '[object ArrayBuffer]') try { bytes = new Uint8Array(log); } catch (e) { bytes = null; }
  if (bytes !== null) return bytes;
  throw wrong('log: the bytes of takeLog() (a Uint8Array or an ArrayBuffer)');
}

// A StepInput into the 24 bytes of `record`, an EwInput outside the engine. false: something in it does not belong into a record. Whether a key is known, a
// wheel or a mouse place is allowed, the core says (EW_BAD_INPUT); here only what would not fit its field. Reading the input may run code of the caller's
// (a getter, an iterator), and that may destroy the run or make the memory grow: so everything is read before the engine's memory is touched.
const record = new Uint8Array(INPUT.BYTES), recordView = new DataView(record.buffer);
function readInput(input) {
  if (input === null || typeof input !== 'object') return false;
  const { keys, keyBits, mouseX = 0, mouseY = 0, buttons = 0, wheel = 0, mouseIn = false, focused = false } = input;
  const bits = [0, 0, 0, 0];
  if (keyBits !== undefined) {
    if (keyBits === null || keyBits.length !== 4) return false;
    for (let i = 0; i < 4; i++) { if (!whole(keyBits[i], 0, 4294967295)) return false; bits[i] = keyBits[i]; }
  } else if (keys !== undefined) {
    if (keys === null || typeof keys[Symbol.iterator] !== 'function' || typeof keys === 'string') return false;
    for (const k of keys) { if (!whole(k, 0, 127)) return false; bits[k >> 5] |= 1 << (k & 31); }
  }
  if (!whole(mouseX, -32768, 32767) || !whole(mouseY, -32768, 32767) || !whole(buttons, 0, 255) || !whole(wheel, -128, 127)) return false;
  if (typeof mouseIn !== 'boolean' || typeof focused !== 'boolean') return false;
  const d = recordView;
  for (let i = 0; i < 4; i++) d.setUint32(INPUT.KEYS + 4 * i, bits[i], true);
  d.setInt16(INPUT.MOUSE_X, mouseX, true); d.setInt16(INPUT.MOUSE_Y, mouseY, true);
  d.setUint8(INPUT.BUTTONS, buttons); d.setInt8(INPUT.WHEEL, wheel);
  d.setUint8(INPUT.FLAGS, (mouseIn ? INPUT_FLAG.MOUSE_IN : 0) | (focused ? INPUT_FLAG.FOCUSED : 0));
  return true;
}
const clampTo = (v, least, most) => (Number.isFinite(v) ? Math.min(most, Math.max(least, Math.trunc(v))) : least);
const NOTHING = Object.freeze({});

// ---- a run
class WindowRun {
  #core; #run; #recorded; #input; #game;
  constructor(core, run, recorded, game) { this.#core = core; this.#run = run; this.#recorded = recorded; this.#input = core.call('ew_input', run); this.#game = game; if (game !== null) game.runs++; }

  #live() { if (this.#run === 0) throw wrong('this run was destroyed'); return this.#core; }

  step(input = NOTHING) {
    const core = this.#live();
    let fits = false;
    if (!core.dead) try { fits = readInput(input); } catch (e) { fits = false; }   // a getter or an iterator of the caller's that throws
    this.#live();                                                                   // it may have destroyed this very run
    if (!fits) return core.call('ew_status', this.#run) === STATUS.RUNNING ? STATUS.BAD_INPUT : STATUS.RUN_IS_OVER;
    if (!core.dead) core.bytes().set(record, this.#input);
    return core.call('ew_step', this.#run);
  }
  status() { return this.#live().call('ew_status', this.#run); }
  finished() { return this.status() === STATUS.FINISHED; }
  finishReason() { return this.#live().finishReason(this.#run); }
  steps() { return this.#live().call('ew_steps', this.#run); }
  results() { return this.#live().results(this.#run); }
  stateHash() { return this.#live().stateHash(this.#run); }
  takeLog() {
    const core = this.#live();
    if (!this.#recorded) throw wrong('this run was started with record: false');
    const log = core.copyOf('ew_log', this.#run);
    if (log === null) throw new EmberWindowError('memory', 'no memory for the log');
    return log;
  }
  diagnostics() { return this.#live().diagnostics(this.#run); }
  takeTrace() {
    const core = this.#live(), text = core.text('ew_trace', this.#run);
    core.call('ew_trace_clear', this.#run);
    return text === '' ? [] : text.replace(/\n$/, '').split('\n');
  }
  units() { return this.#live().call('ew_units', this.#run) >>> 0; }
  unitsRun() { return Number(BigInt.asUintN(64, this.#live().call('ew_units_run', this.#run))); }
  destroy() {
    const run = this.#run; this.#run = 0;
    if (run === 0 || this.#core.dead) return;
    if (this.#game !== null) this.#game.runs--;
    try { this.#core.call('ew_destroy', run); } catch (e) { /* the instance is given up, and the run with it */ }
  }

  view() {
    const core = this.#live(); core.call('ew_view', this.#run, core.scratch);
    const d = core.view(), at = core.scratch;
    return { width: d.getInt32(at, true), height: d.getInt32(at + 4, true), mode: d.getInt32(at + 8, true) };
  }
  sprites() {
    const core = this.#live(), at = core.scratch, out = [];
    for (let id = 0; id < SPRITE_IDS; id++) {
      const p = core.call('ew_sprite', this.#run, id, at), d = core.view(), kind = d.getUint32(at, true);
      if (kind === SPRITE_KIND.NONE) continue;
      const bytes = core.bytes().slice(p, p + d.getUint32(at + 12, true));
      out.push({
        id, width: d.getUint32(at + 4, true), height: d.getUint32(at + 8, true),
        pixels: kind === SPRITE_KIND.PIXELS ? bytes : null, name: kind === SPRITE_KIND.PICTURE ? decoder.decode(bytes) : null,
      });
    }
    return out;
  }
  draw(alpha, viewWidth, viewHeight) {
    const core = this.#live();
    if (core.call('ew_draw', this.#run, clampTo(alpha, 0, 255), clampTo(viewWidth, 1, 32767), clampTo(viewHeight, 1, 32767)) !== 0) return null;
    const cut = core.call('ew_draw_cut', this.#run), p = core.call('ew_draw_list', this.#run, core.scratch);
    return { words: new Uint32Array(core.x.memory.buffer, p, core.view().getUint32(core.scratch, true)), cut };
  }
  sounds() {
    const core = this.#live(), at = core.scratch, run = this.#run;
    const p = core.call('ew_sounds', run, at), n = core.view().getUint32(at, true), musicFrom = core.view().getUint32(at + 4, true);
    const numbers = (from, count) => new Int32Array(core.x.memory.buffer, from, count).slice();
    return { records: n === 0 ? new Int32Array(0) : numbers(p, 5 * n), musicFrom, filters: numbers(core.call('ew_sound_filters', run), 24), mix: numbers(core.call('ew_sound_mix', run), 16) };
  }
}

// ---- the engine
export async function createEngine(options) {
  const module = options === null || typeof options !== 'object' ? undefined : options.module;
  let core = new Core(module);
  // a new instance of the same module after a crash; the old one's memory goes with the runs that hold it
  const alive = () => { if (core.dead) core = new Core(module); return core; };
  const abiVersion = core.call('ew_abi_version');
  if (abiVersion !== ABI_VERSION) throw new EmberWindowError('module', `the module speaks version ${abiVersion} of the interface, this file version ${ABI_VERSION}`);
  const hash = core.hash();

  // the game compiled ahead of time, asked whether it is this source's, this engine's, and good for these limits
  function fitting(c, compiled, src, length, lim) {
    const g = c.game(compiled), why = c.misfit(g.game, src, length, lim);
    if (why !== '') throw new EmberWindowError('compiled', 'compiled: ' + why);
    return g;
  }

  // a game.wasm whose notes do not fit what the engine reads in the source, though both hashes do: the caller's file again, and never a verdict on a run
  function notDamaged(lines) {
    const line = lines.find((d) => d.kind === 'compiled');
    if (line !== undefined) throw new EmberWindowError('compiled', 'compiled: ' + line.text);
  }

  function start(startOptions) {
    const { source, seed, params, limits, compiled } = checkedOptions(startOptions, 'start');
    const recorded = startOptions.record !== false, flags = (recorded ? FLAG.RECORD : 0) | (startOptions.sound === true ? FLAG.SOUND : 0);
    const c = alive(), text = c.own(source); let game = null;
    const run = c.withStart(text, limits, params, compiled === null ? (src, lim, list) => c.call('ew_start', src, text.length, seed, lim, flags, list, params.length)
      : (src, lim, list) => { game = fitting(c, compiled, src, text.length, lim); return c.call('ew_start_game', src, text.length, seed, lim, flags, game.game, list, params.length); });
    if (run === null || run === 0) throw new EmberWindowError('memory', 'the engine has no memory left for this run');
    const status = c.call('ew_status', run);
    if (status === STATUS.NOT_STARTED || status === STATUS.TRAPPED) {
      const lines = c.diagnostics(run), first = lines.find((d) => d.kind !== 'warn');
      c.call('ew_destroy', run);
      notDamaged(lines);
      const code = status === STATUS.NOT_STARTED ? 'compile' : lines.some((d) => d.kind === 'internal') ? 'memory' : 'trap';     // (in a run that has started, 'internal' is memory that ran out)
      throw new EmberWindowError(code, first ? `${first.line}:${first.column} ${first.text}` : 'the game did not start', lines);
    }
    return new WindowRun(c, run, recorded, game);
  }

  const noVerdict = (reason) => ({ ok: false, reason, reasonName: REASON_NAMES[reason], steps: 0, units: 0, results: new Array(16).fill(0), finishReason: null, stateHash: '', diagnostics: [] });
  function replay(replayOptions) {
    const { source, seed, params, limits, compiled } = checkedOptions(replayOptions, 'replay');
    const flags = replayOptions.anyEngine === true ? FLAG.ANY_ENGINE : 0;
    const given = bytesOfLog(replayOptions.log);
    try {
      // one byte more than allowed is enough for the core to say TOO_BIG; the rest of a log of any size stays outside
      const c = alive(), text = c.own(source), log = c.own(given.subarray(0, limits.logBytes + 1)), at = c.put(log);
      if (at === 0) return noVerdict(REASON.MEMORY);
      let run;
      try {
        run = c.withStart(text, limits, params, compiled === null ? (src, lim, list) => c.call('ew_replay', src, text.length, seed, lim, at, log.length, flags, list, params.length)
          : (src, lim, list) => c.call('ew_replay_game', src, text.length, seed, lim, at, log.length, flags, fitting(c, compiled, src, text.length, lim).game, list, params.length));
      } finally { c.free(at); }
      if (run === null || run === 0) return noVerdict(REASON.MEMORY);
      const reason = c.call('ew_reason', run);
      const out = {
        ok: reason === REASON.OK, reason, reasonName: REASON_NAMES[reason] || String(reason), steps: c.call('ew_steps', run),
        units: Number(BigInt.asUintN(64, c.call('ew_units_run', run))), results: c.results(run), finishReason: c.finishReason(run), stateHash: c.stateHash(run),
        diagnostics: c.diagnostics(run),
      };
      c.call('ew_destroy', run);
      notDamaged(out.diagnostics);
      return out;
    } catch (e) {
      if (e instanceof EmberWindowError && e.code === 'crash') return noVerdict(REASON.ENGINE_STOPPED);
      if (e instanceof EmberWindowError && e.code === 'memory') return noVerdict(REASON.MEMORY);
      throw e;
    }
  }

  return Object.freeze({ hash, abiVersion, start, replay, memoryBytes: () => alive().bytes().byteLength });
}
