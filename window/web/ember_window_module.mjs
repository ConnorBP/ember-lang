// ember_window_module.mjs - one instance of the engine's module with its memory, the calls into it, and the games compiled ahead of time beside it. Both files that are
// given away have it in them: ember_window.mjs (the engine) and ember_window_compile.mjs (the command that makes a game.wasm). Written within the rules of window/tools/bundle.mjs.
import { ENGINE_HASH_BYTES, GAME_SECTION, LIMIT_NAMES, LIMIT_BYTES, STATUS } from './ember_window_const.mjs';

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
  'ew_draw_list', 'ew_draw_cut', 'ew_view', 'ew_sprite', 'ew_sounds', 'ew_sound_filters', 'ew_sound_mix', 'ew_game_places', 'ew_native', 'ew_game', 'ew_game_free',
  'ew_game_misfit', 'ew_start_game', 'ew_replay_game', '__indirect_function_table'];
const GAMES_KEPT = 8;           // compiled games that no run uses, before the oldest is let go: a server that compiles game.wasm for every request must not fill the memory
const SCRATCH_BYTES = 64;       // one place for the numbers a call gives back beside its answer
const BAD_FILE = 8;             // the errno of a file that is not open: the core opens none
// what was given instead, where that says what is missing
export function notAModule(v) {
  if (ArrayBuffer.isView(v) || Object.prototype.toString.call(v) === '[object ArrayBuffer]') return ', not the bytes of the file: compile them first (the README shows how)';
  if (v && typeof v.then === 'function') return ', not a promise of one: await it first';
  if (v && v.instance && v.module) return ', not what instantiate() gives: take its .module';
  return typeof v === 'string' ? ', not an address: load and compile the file first (the README shows how)' : '';
}
export const encoder = new TextEncoder();
export const decoder = new TextDecoder();

// One instance of the module with its memory. `dead` once the JavaScript engine has stopped it in the middle of something.
export class Core {
  constructor(module) {
    this.dead = false;
    this.stopped = null;        // what stopped a compiled game that was no trap of its own
    this.games = new Map();     // the module of a game.wasm -> its instance beside this one: { game (the core's), number, runs (that are held), x, ... }
    this.instances = [];        // the same by the number that the core calls it by; null: free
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
      ember_window: { game_call: (number, slot, trap) => this.callGame(number, slot, trap) },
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
    try {
      const out = this.x[name](...args);
      if (this.stopped !== null) throw this.stopped;
      return out;
    } catch (e) {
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

  // source, limits and params (a BigInt64Array) in the module's memory while `use` runs; null when there is no room for them
  withStart(source, limits, params, use) {
    const src = this.put(source), lim = src === 0 ? 0 : this.call('ew_alloc', LIMIT_BYTES), list = lim === 0 ? 0 : this.put(new Uint8Array(params.buffer));
    if (list === 0) { this.free(src); this.free(lim); return null; }
    const d = this.view();
    LIMIT_NAMES.slice(0, 6).forEach((name, i) => d.setUint32(lim + 4 * i, limits[name], true));
    d.setBigUint64(lim + 24, BigInt(limits.workRun), true);
    try { return use(src, lim, list); } finally { this.free(src); this.free(lim); this.free(list); }
  }

  hash() { const at = this.call('ew_engine_hash'); return Array.from(this.bytes().slice(at, at + ENGINE_HASH_BYTES), (b) => b.toString(16).padStart(2, '0')).join(''); }

  // ---- games compiled ahead of time

  /** The game.wasm beside this instance: its notes told to the core, its functions given the engine's memory and natives. Nothing is compiled here. */
  game(module) {
    const known = this.games.get(module);
    if (known !== undefined) return known;
    if (this.games.size >= GAMES_KEPT) for (const [m, g] of this.games) if (g.runs === 0) { this.games.delete(m); this.instances[g.number] = null; this.call('ew_game_free', g.game); break; }
    let needs, notes;
    try { needs = WebAssembly.Module.imports(module); notes = WebAssembly.Module.customSections(module, GAME_SECTION); } catch (e) {
      throw new EmberWindowError('use', 'compiled: a compiled WebAssembly.Module, the game.wasm that ember_window_compile.mjs has made' + notAModule(module));
    }
    if (notes.length !== 1) throw new EmberWindowError('compiled', 'compiled: this module is no game that ember_window_compile.mjs has made');
    const free = this.instances.indexOf(null), number = free < 0 ? this.instances.length : free, bytes = new Uint8Array(notes[0]), at = this.put(bytes);
    const game = at === 0 ? 0 : this.call('ew_game', at, bytes.length, number);
    this.free(at);
    if (game === 0) throw new EmberWindowError('memory', 'the engine has no memory left for this game');
    const refuse = (text) => { this.call('ew_game_free', game); throw new EmberWindowError('compiled', 'compiled: ' + text); };
    const misfit = this.misfit(game, 0, 0, 0);
    if (misfit !== '') refuse(misfit);
    const given = { env: { memory: this.x.memory }, ember: {} };
    for (const i of needs) {
      if (i.module === 'env' && i.name === 'memory') continue;
      const name = encoder.encode(i.name), p = this.put(name), place = i.module === 'ember' && p !== 0 ? this.call('ew_native', p, name.length) : 0;
      this.free(p);
      if (place === 0) refuse(`the module asks for ${i.module}.${i.name}, which this engine does not have`);
      given.ember[i.name] = this.x.__indirect_function_table.get(place);
    }
    let x;
    try { x = new WebAssembly.Instance(module, given).exports; } catch (e) { refuse('the module could not be started: ' + (e && e.message)); }
    const g = { game, number, runs: 0, x, functions: new Map(), depth: x.ember_depth, sp: x.ember_sp, top: x.ember_sp.value };
    this.games.set(module, g);
    this.instances[number] = g;
    return g;
  }

  /** Why the game cannot be used with this source and these limits (their places in the module's memory; 0: only whether it belongs to this engine); '' when it can. */
  misfit(game, source, bytes, limits) {
    const p = this.call('ew_game_misfit', game, source, bytes, limits, this.scratch);
    return decoder.decode(this.bytes().slice(p, p + this.view().getUint32(this.scratch, true)));
  }

  // The core calls a function of a compiled game (import ember_window.game_call; the header says what it answers). A trap of the game has left its number at `trap`.
  // A C++ exception of a native is the core's own to catch. Whatever else comes out has stopped the code in the middle, and `call` gives the instance up.
  callGame(number, slot, trap) {
    const g = this.instances[number];
    let f = g.functions.get(slot);
    if (f === undefined) { f = g.x['@' + slot]; g.functions.set(slot, f); }
    g.depth.value = 0; g.sp.value = g.top;
    this.view().setUint32(trap, 0, true);
    try { f(); return 0; } catch (e) {
      if (typeof WebAssembly.Exception === 'function' && e instanceof WebAssembly.Exception) throw e;
      if (e instanceof WebAssembly.RuntimeError && this.view().getUint32(trap, true) !== 0) return 1;
      this.stopped = e;
      return 2;
    }
  }
}

