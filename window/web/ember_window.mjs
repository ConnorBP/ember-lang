// ember_window.mjs - the engine of Ember Window for browsers, Node and Workers. Types and the meaning of every call: ember_window.d.ts; what lies
// behind them: window/core/ember_window.hpp. It takes a compiled WebAssembly.Module and nothing else: it loads no file, compiles nothing, knows no page
// and does nothing when it is imported. Written within the rules of window/tools/bundle.mjs.
import {
  ABI_VERSION, LIMIT_NAMES, LIMIT_BYTES, DEFAULT_LIMITS, LEAST_LIMITS, MOST_LIMITS, FLAG, STATUS, REASON, INPUT, INPUT_FLAG, SPRITE_KIND,
} from './ember_window_const.mjs';
export { KEYS, BUTTON_MASK, STATUS, REASON, DEFAULT_LIMITS, LEAST_LIMITS, MOST_LIMITS } from './ember_window_const.mjs';

export class EmberWindowError extends Error {
  constructor(code, message, diagnostics = []) {
    super(message);
    this.name = 'EmberWindowError';
    this.code = code;
    this.diagnostics = diagnostics;
  }
}

// What the core exports (EW_API in the header). A module without one of them is not this engine's.
const EXPORTS = ['ew_abi_version', 'ew_engine_hash', 'ew_alloc', 'ew_free', 'ew_start', 'ew_destroy', 'ew_status', 'ew_input', 'ew_step', 'ew_steps', 'ew_units',
  'ew_units_run', 'ew_results', 'ew_finish_reason', 'ew_state_hash', 'ew_diag', 'ew_trace', 'ew_trace_clear', 'ew_log', 'ew_replay', 'ew_reason', 'ew_draw',
  'ew_draw_list', 'ew_draw_cut', 'ew_view', 'ew_sprite', 'ew_sounds', 'ew_sound_filters', 'ew_sound_mix'];
const SCRATCH_BYTES = 64;       // one place for the numbers a call gives back beside its answer
const SPRITE_IDS = 256;
const BAD_FILE = 8;             // the errno of a file that is not open: the core opens none
// what was given instead, where that says what is missing
function notAModule(v) {
  if (ArrayBuffer.isView(v) || Object.prototype.toString.call(v) === '[object ArrayBuffer]') return ', not the bytes of the file: compile them first (the README shows how)';
  if (v && typeof v.then === 'function') return ', not a promise of one: await it first';
  if (v && v.instance && v.module) return ', not what instantiate() gives: take its .module';
  return typeof v === 'string' ? ', not an address: load and compile the file first (the README shows how)' : '';
}
const encoder = new TextEncoder(), decoder = new TextDecoder();
const REASON_NAMES = Object.fromEntries(Object.entries(REASON).map(([name, number]) => [number, name]));

// One instance of the module with its memory. `dead` once the JavaScript engine has stopped it in the middle of something.
class Core {
  constructor(module) {
    this.dead = false;
    this.said = '';             // the last words of the C++ runtime (fd_write), for the message after a crash
    this.x = this.instantiate(module);
    this.bytesNow = null;
    this.viewNow = null;
    if (this.x._initialize) this.x._initialize();
    this.scratch = this.x.ew_alloc(SCRATCH_BYTES);
  }

  instantiate(module) {
    const has = {
      env: { emscripten_notify_memory_growth: () => {} },
      wasi_snapshot_preview1: {
        environ_sizes_get: (count, size) => { this.view().setUint32(count, 0, true); this.view().setUint32(size, 0, true); return 0; },
        environ_get: () => 0,
        fd_close: () => BAD_FILE,
        fd_seek: () => BAD_FILE,
        fd_write: (fd, list, n, out) => {
          const d = this.view(); let total = 0;
          for (let i = 0; i < n; i++) {
            const p = d.getUint32(list + 8 * i, true), len = d.getUint32(list + 8 * i + 4, true);
            this.said = (this.said + decoder.decode(this.bytes().subarray(p, p + len))).slice(-2000); total += len;
          }
          d.setUint32(out, total, true); return 0;
        },
      },
    };
    let needs, gives;
    try { needs = WebAssembly.Module.imports(module); gives = WebAssembly.Module.exports(module).map((e) => e.name); } catch (e) {
      throw new EmberWindowError('module', 'createEngine takes { module }, a compiled WebAssembly.Module' + notAModule(module));
    }
    for (const i of needs) if (!(has[i.module] && has[i.module][i.name])) throw new EmberWindowError('module', `the module asks for ${i.module}.${i.name}, which this file does not have`);
    for (const name of [...EXPORTS, 'memory']) if (!gives.includes(name)) throw new EmberWindowError('module', `the module has no ${name}: it is not ember_window.wasm, or not of this version`);
    try { return new WebAssembly.Instance(module, has).exports; } catch (e) {
      throw new EmberWindowError(e instanceof WebAssembly.LinkError ? 'module' : 'memory', 'the module could not be started: ' + (e && e.message));
    }
  }

  // The memory's buffer is another one after it has grown; a view of the old one is empty.
  fresh() {
    const buffer = this.x.memory.buffer;
    if (this.bytesNow === null || this.bytesNow.buffer !== buffer) { this.bytesNow = new Uint8Array(buffer); this.viewNow = new DataView(buffer); }
  }
  bytes() { this.fresh(); return this.bytesNow; }
  view() { this.fresh(); return this.viewNow; }

  // Every call into the module goes through here. The core throws nothing, so whatever comes out is the JavaScript engine's: no destructor ran on the way,
  // the instance is not to be used again, and the engine makes a new one the next time it needs one.
  call(name, ...args) {
    if (this.dead) throw new EmberWindowError('crash', 'the engine was stopped; this run is lost');
    try { return this.x[name](...args); } catch (e) {
      this.dead = true;
      throw new EmberWindowError('crash', `the JavaScript engine stopped the module in ${name}: ${e && e.message ? e.message : e}` + (this.said ? ' (' + this.said.trim() + ')' : ''));
    }
  }

  // The caller's bytes as they are now. A view of the engine's own memory (a picture's words, say) would be empty as soon as that memory grows.
  own(bytes) { return bytes.buffer === this.x.memory.buffer ? bytes.slice() : bytes; }

  // bytes -> their place in the module's memory; 0 when there is no room
  put(bytes) {
    const p = this.call('ew_alloc', bytes.length);
    if (p !== 0) this.bytes().set(bytes, p);
    return p;
  }
  free(p) { if (p !== 0 && !this.dead) this.call('ew_free', p); }

  // the bytes behind a function (run, &length) -> pointer: a copy
  copyOf(name, run) {
    const p = this.call(name, run, this.scratch);
    return p === 0 ? null : this.bytes().slice(p, p + this.view().getUint32(this.scratch, true));
  }
  text(name, run) { const b = this.copyOf(name, run); return b === null ? '' : decoder.decode(b); }
  diagnostics(run) {
    return this.text('ew_diag', run).split('\n').filter((line) => line !== '').map((line) => {
      const [kind, at, column, ...rest] = line.split('\t');
      return { kind, line: Number(at), column: Number(column), text: rest.join(' ') };
    });
  }
  results(run) { return Array.from(new BigInt64Array(this.x.memory.buffer, this.call('ew_results', run), 16).slice(), Number); }
  finishReason(run) { return this.call('ew_status', run) === STATUS.FINISHED ? this.call('ew_finish_reason', run) : null; }
  stateHash(run) {
    const h = BigInt.asUintN(64, this.call('ew_state_hash', run));
    return h === 0n ? '' : 'ew1:' + h.toString(16).padStart(16, '0');
  }

  // source and limits in the module's memory while `use` runs; null when there is no room for them
  withStart(source, limits, use) {
    const src = this.put(source), lim = src === 0 ? 0 : this.call('ew_alloc', LIMIT_BYTES);
    if (lim === 0) { this.free(src); return null; }
    const d = this.view();
    LIMIT_NAMES.slice(0, 6).forEach((name, i) => d.setUint32(lim + 4 * i, limits[name], true));
    d.setBigUint64(lim + 24, BigInt(limits.workRun), true);
    const out = use(src, lim);
    this.free(src); this.free(lim);
    return out;
  }
}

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

function checkedOptions(options, what) {
  if (options === null || typeof options !== 'object') throw wrong(what + ' takes an object');
  checkNames(options, ['source', 'seed', 'limits', 'record', 'sound', 'log', 'anyEngine'], what);
  const { source, seed, limits } = options;
  let bytes;
  if (typeof source === 'string') bytes = encoder.encode(source);
  else bytes = bytesOfView(source);
  if (bytes === null) throw wrong('source: the game as text or as its bytes (a Uint8Array)');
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
  return { source: bytes, seed, limits: all };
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
  #core; #run; #recorded; #input;
  constructor(core, run, recorded) { this.#core = core; this.#run = run; this.#recorded = recorded; this.#input = core.call('ew_input', run); }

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
  const mark = core.call('ew_engine_hash');
  const hash = Array.from(core.bytes().slice(mark, mark + 32), (b) => b.toString(16).padStart(2, '0')).join('');

  function start(startOptions) {
    const { source, seed, limits } = checkedOptions(startOptions, 'start');
    const recorded = startOptions.record !== false, flags = (recorded ? FLAG.RECORD : 0) | (startOptions.sound === true ? FLAG.SOUND : 0);
    const c = alive(), game = c.own(source);
    const run = c.withStart(game, limits, (src, lim) => c.call('ew_start', src, game.length, seed, lim, flags));
    if (run === null || run === 0) throw new EmberWindowError('memory', 'the engine has no memory left for this run');
    const status = c.call('ew_status', run);
    if (status === STATUS.NOT_STARTED || status === STATUS.TRAPPED) {
      const lines = c.diagnostics(run), first = lines.find((d) => d.kind !== 'warn');
      c.call('ew_destroy', run);
      const code = status === STATUS.NOT_STARTED ? 'compile' : lines.some((d) => d.kind === 'internal') ? 'memory' : 'trap';     // (in a run that has started, 'internal' is memory that ran out)
      throw new EmberWindowError(code, first ? `${first.line}:${first.column} ${first.text}` : 'the game did not start', lines);
    }
    return new WindowRun(c, run, recorded);
  }

  const noVerdict = (reason) => ({ ok: false, reason, reasonName: REASON_NAMES[reason], steps: 0, units: 0, results: new Array(16).fill(0), finishReason: null, stateHash: '', diagnostics: [] });
  function replay(replayOptions) {
    const { source, seed, limits } = checkedOptions(replayOptions, 'replay');
    const flags = replayOptions.anyEngine === true ? FLAG.ANY_ENGINE : 0;
    const given = bytesOfLog(replayOptions.log);
    try {
      // one byte more than allowed is enough for the core to say TOO_BIG; the rest of a log of any size stays outside
      const c = alive(), game = c.own(source), log = c.own(given.subarray(0, limits.logBytes + 1)), at = c.put(log);
      if (at === 0) return noVerdict(REASON.MEMORY);
      const run = c.withStart(game, limits, (src, lim) => c.call('ew_replay', src, game.length, seed, lim, at, log.length, flags));
      c.free(at);
      if (run === null || run === 0) return noVerdict(REASON.MEMORY);
      const reason = c.call('ew_reason', run);
      const out = {
        ok: reason === REASON.OK, reason, reasonName: REASON_NAMES[reason] || String(reason), steps: c.call('ew_steps', run),
        units: Number(BigInt.asUintN(64, c.call('ew_units_run', run))), results: c.results(run), finishReason: c.finishReason(run), stateHash: c.stateHash(run),
        diagnostics: c.diagnostics(run),
      };
      c.call('ew_destroy', run);
      return out;
    } catch (e) {
      if (e instanceof EmberWindowError && e.code === 'crash') return noVerdict(REASON.ENGINE_STOPPED);
      if (e instanceof EmberWindowError && e.code === 'memory') return noVerdict(REASON.MEMORY);
      throw e;
    }
  }

  return Object.freeze({ hash, abiVersion, start, replay, memoryBytes: () => alive().bytes().byteLength });
}
