// ember_window.d.ts - the JavaScript interface of Ember Window (docs/planning/plan_EMBER_WINDOW.md, section 4).
// ember_window.mjs runs in browsers, Node and Workers and touches no DOM. The browser host is ember_window_host.d.ts.
// The build puts this file beside the module as ember_window.d.mts, the name TypeScript looks for.

export interface Limits {
  /** Steps a run may have. Default 36000 (10 minutes), at most 10 million. */
  steps?: number;
  /** Bytes a log may have, its head (100) and the params (8 each) included. Default 262144, at most 16 MiB. */
  logBytes?: number;
  /** Work units one step may use. Default 1000000. Part of the log: browser and server must use the same. */
  workStep?: number;
  /** Work units \@entry may use. Default 10000000. Part of the log. */
  workEntry?: number;
  /** Calls inside calls, 8 to 512. Default 256. Part of the log. */
  depth?: number;
  /** Work units one \@on_draw may use. Default 2000000. Never part of a result. */
  workDraw?: number;
  /**
   * Work units \@entry and all steps may use together. Default 3000000000. The price of a replay: count with 2 to 9 ns a unit. A run that
   * passes it without a finish ends with STATUS.WORK_LIMIT, a replay with REASON.WORK. Not part of the log.
   */
  workRun?: number;
}

/**
 * Whole numbers that a run is given beside the seed: which enemies, which doors. The game reads them with param(i) and params(). At most 4096, each of 64 bits with a
 * sign: a number has to be a safe integer (up to 2^53 - 1 in size), anything larger is a bigint. They are copied at once.
 */
export type Params = ReadonlyArray<number | bigint> | BigInt64Array | Int32Array;

export interface EngineOptions {
  /** An already compiled module: `import wasm from './ember_window.wasm'` on Workers, WebAssembly.compile(...) elsewhere. */
  module: WebAssembly.Module;
}

export interface StartOptions {
  /** The game, as text or as its UTF-8 bytes. */
  source: string | Uint8Array;
  /** A whole number, 0 to 4294967295. The only source of chance. */
  seed: number;
  /** Left out: none, and then param() traps. They stand in the log, readable for whoever has it: nothing secret belongs here. */
  params?: Params | null;
  limits?: Limits;
  /**
   * The game compiled ahead of time: the game.wasm that ember_window_compile.mjs has made of this very source for this very engine, as a compiled module (on
   * Workers `import game from './game.wasm'`). Everything stays the same (results, traps, units, state hash, log), only faster; the source is needed all
   * the same. A module that does not belong to the source, the engine or the limits is refused with the code 'compiled', never used. Left out: the interpreter.
   * It is code: take it only from your own build, never from a player.
   */
  compiled?: WebAssembly.Module | null;
  /** Keep the log. Default true. */
  record?: boolean;
  /** Make sound records. Default false; mountHost needs true for sound. */
  sound?: boolean;
}

export interface ReplayOptions {
  source: string | Uint8Array;
  seed: number;
  /** The caller's own list, never the one in the log: a log that was recorded with another (a number more or less, another value, another order) is refused as REASON.PARAMS. */
  params?: Params | null;
  limits?: Limits;
  log: Uint8Array | ArrayBuffer;
  /** As in StartOptions. The log does not say how it was played: a page may interpret what a server compiles, and the other way round. */
  compiled?: WebAssembly.Module | null;
  /** Take a log of another engine build. For tests and tools, never for a ranked run. Default false. */
  anyEngine?: boolean;
}

export interface Diagnostic {
  kind: 'lex' | 'parse' | 'sema' | 'load' | 'lower' | 'internal' | 'warn' | 'trap' | 'draw' | 'compiled';
  /** From 1; 0 when there is no place. */
  line: number;
  column: number;
  text: string;
}

/** What run.step takes. Everything left out is 0. */
export interface StepInput {
  /** Numbers of the held keys (KEYS), in any order. A Uint32Array here is a list of key numbers like any other. */
  keys?: Iterable<number>;
  /** The same as 128 bits: bit k % 32 of word k / 32. 4 words. Read instead of `keys` when both are there. */
  keyBits?: Uint32Array;
  /** Whole numbers, 1/8 units from the middle of the view. */
  mouseX?: number;
  mouseY?: number;
  /** BUTTON_MASK bits, as in MouseEvent.buttons. */
  buttons?: number;
  /** -127 to 127, up is positive. */
  wheel?: number;
  mouseIn?: boolean;
  focused?: boolean;
}

/**
 * STATUS: 0 running, 1 finished, 2 trapped, 3 not started, 4 step limit, 5 log limit, 6 work limit; from step() also -1 the run is over,
 * -2 bad input: nothing was played, because a value of the StepInput does not belong into a record (an unknown key, a fraction, a mouse
 * outside the view, ...).
 */
export type Status = number;

/** 'ew1:' and 16 hexadecimal digits. Two runs in the same state give the same text. '' when nothing was started. */
export type StateHash = string;

export interface ReplayResult {
  /** True only for a run that was played to its finish(). Read `results` only then. */
  ok: boolean;
  /** REASON: 0 when ok. */
  reason: number;
  /** The name of the reason in REASON, for messages. */
  reasonName: string;
  /** Steps played (also when it failed on the way; 0 when the log was refused before). */
  steps: number;
  /** Work units of \@entry and all steps: what limits.workRun is compared with. */
  units: number;
  /** 16 whole numbers; slot 0 is the score. */
  results: number[];
  /** What the game gave to finish(); null when it did not finish. */
  finishReason: number | null;
  stateHash: StateHash;
  /** Compile errors, the trap. */
  diagnostics: Diagnostic[];
}

/*
 * REASON.ENGINE_STOPPED (22) is no verdict on the run: the JavaScript engine stopped the module (its own stack was full). steps is 0, results
 * are 0, stateHash ''. The engine has replaced itself: check the run once more, or keep it for a look. Every other reason but 20 (MEMORY)
 * is a verdict and comes out the same each time.
 */

export interface Picture {
  /** The draw list (ember_window.hpp, EwDrawOp): a view of the engine's memory, good until the next call into the engine. */
  words: Uint32Array;
  /** Commands dropped because the list was full. */
  cut: number;
}

export interface Sprite {
  id: number;
  width: number;
  height: number;
  /** r g b a, width * height * 4 bytes, or null for a picture of the page. */
  pixels: Uint8Array | null;
  /** The name the game gave to image(), or null. */
  name: string | null;
}

export interface Sounds {
  /** 5 numbers a record. */
  records: Int32Array;
  /** Index of the first record of the music. */
  musicFrom: number;
  filters: Int32Array;
  mix: Int32Array;
}

/** After destroy() every call but destroy() throws code 'use'; after a crash of the engine every call but destroy() throws code 'crash'. */
export interface Run {
  /** Plays one step and gives the new status. Never throws because of the game or the input. Without an argument: nothing held, mouse 0, 0. */
  step(input?: StepInput): Status;
  status(): Status;
  finished(): boolean;
  finishReason(): number | null;
  steps(): number;
  results(): number[];
  stateHash(): StateHash;
  /** A copy of the log of all steps so far. May be called again. Throws 'use' when the run was started with record: false. */
  takeLog(): Uint8Array;
  diagnostics(): Diagnostic[];
  /** The lines of trace() and tracen() since the last call. */
  takeTrace(): string[];
  /** Work units of the last step or picture. */
  units(): number;
  /** Work units of \@entry and all steps so far. */
  unitsRun(): number;
  /** Gives the memory back. Every later call throws. A second destroy does nothing. */
  destroy(): void;

  // for a renderer; a server needs none of these
  view(): { width: number; height: number; mode: number };
  sprites(): Sprite[];
  /** Runs \@on_draw. Null when it trapped (diagnostics() has a 'draw' line); the run itself never changes. */
  draw(alpha: number, viewWidth: number, viewHeight: number): Picture | null;
  sounds(): Sounds;
}

export interface Engine {
  /** 64 hexadecimal digits: which build this is. */
  readonly hash: string;
  readonly abiVersion: number;
  /**
   * Compiles the game and runs \@entry. Throws EmberWindowError when that fails (code 'compile', 'trap' or 'memory').
   * For sources you trust. Compiling cannot be interrupted, and a source of 1 MiB made for it takes many seconds. For games of other people:
   * refuse more than 64 KiB, and call this in something you can stop from outside (a Web Worker, a Worker with a CPU limit, a process).
   */
  start(options: StartOptions): Run;
  /**
   * Plays a log to its end, in one call. The log and the game never make it throw, a crash of the engine neither (REASON.ENGINE_STOPPED);
   * only a wrong argument does (code 'use'; 'compiled' for a game.wasm that does not fit). At most limits.workRun + limits.workStep units and one compile. For sources you trust, as start.
   */
  replay(options: ReplayOptions): ReplayResult;
  /** Bytes of memory the engine holds (never shrinks). */
  memoryBytes(): number;
}

export declare class EmberWindowError extends Error {
  /**
   * 'compile'  the source is refused (diagnostics)
   * 'trap'     \@entry trapped (diagnostics)
   * 'memory'   the engine has no memory left for this run
   * 'use'      a wrong argument: a limit outside its range or unknown, a seed that is no whole number of 32 bits, a param that is no whole number (the message names its place), a run that was destroyed
   * 'module'   the module does not fit this file (createEngine)
   * 'compiled' the game.wasm does not fit: another source, another build of the engine, a depth below what it needs, or no game.wasm at all (start, replay)
   * 'crash'    the JavaScript engine stopped the module; the engine has already replaced itself, the runs it held are lost
   */
  code: 'compile' | 'trap' | 'memory' | 'use' | 'module' | 'compiled' | 'crash';
  /** Never missing; empty where there is nothing to say. */
  diagnostics: Diagnostic[];
}

export declare function createEngine(options: EngineOptions): Promise<Engine>;

export declare const KEYS: Readonly<Record<string, number>>;
/** Bits, in the order of MouseEvent.buttons. (MOUSE_LEFT .. MOUSE_FORWARD in the language are the numbers 0 to 4 of these bits.) */
export declare const BUTTON_MASK: Readonly<Record<'LEFT' | 'RIGHT' | 'MIDDLE' | 'BACK' | 'FORWARD', number>>;
export declare const STATUS: Readonly<Record<string, number>>;
export declare const REASON: Readonly<Record<string, number>>;
export declare const DEFAULT_LIMITS: Readonly<Required<Limits>>;
export declare const LEAST_LIMITS: Readonly<Required<Limits>>;
export declare const MOST_LIMITS: Readonly<Required<Limits>>;
