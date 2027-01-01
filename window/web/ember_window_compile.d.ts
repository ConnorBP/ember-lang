// ember_window_compile.d.ts - making a game.wasm (docs/planning/plan_EMBER_WINDOW_COMPILED.md). On the command line:
//   node ember_window_compile.mjs game.ember game.wasm [--params params.json] [--check run.log]...
// It reads ember_window.wasm and ember_window_compile.wasm beside itself. Exit code: 0 made; 1 the source has errors, a file cannot be read, or the two ways differ;
// 2 usage; 3 the game uses something that only the interpreter has. Neither a page nor a server loads this file.
import type { Diagnostic, Params } from './ember_window.mjs';

export interface CompileOptions {
  /** ember_window.wasm, compiled: the engine that will run the game. */
  engine: WebAssembly.Module;
  /** ember_window_compile.wasm of the same build, compiled. */
  compiler: WebAssembly.Module;
  /** The game, as text or as its UTF-8 bytes: byte for byte what start() and replay() will be given. */
  source: string | Uint8Array;
}

export interface CompiledGame {
  /** The bytes of game.wasm; null when the source has errors or the game cannot be compiled ahead of time. The same source and build give the same bytes. */
  wasm: Uint8Array | null;
  /** Errors and warnings as start() gives them, and lines of the kind 'compiled': what the game uses that compiled code does not have. */
  diagnostics: Diagnostic[];
}

/** Throws EmberWindowError: 'module' (not these files, or not of one build), 'use', 'memory', and 'crash' for a source with a function of a thousand branches and more, for
 *  which the stack of Node's first thread is too small: call it in a thread with a larger one then (node:worker_threads, resourceLimits: { stackSizeMb: 64 }), as the command does. Never because of an error in the source. */
export declare function compileGame(options: CompileOptions): Promise<CompiledGame>;

/** Plays the game both ways and gives a text that says where they part; '' when they are the same. Without a log: 600 steps with nothing held, and with `params`. A log brings its
 *  own params, as it brings its seed and limits. Throws EmberWindowError 'use' for a log that cannot be played at all (another source, no log), since that would show nothing. */
export declare function sameBothWays(options: { engine: WebAssembly.Module; source: string | Uint8Array; compiled: WebAssembly.Module; log?: Uint8Array | null; params?: Params | null }): Promise<string>;
