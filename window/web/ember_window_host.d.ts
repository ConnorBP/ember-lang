// ember_window_host.d.ts - the browser host of Ember Window (docs/planning/plan_EMBER_WINDOW.md, section 5). A server never loads it.
// The build puts this file beside the module as ember_window_host.d.mts.
import type { Run } from './ember_window.mjs';

/** Anything WebGL can take, or raw r g b a bytes. At most 256 x 256. */
export type PictureSource = TexImageSource | { width: number; height: number; data: Uint8Array | Uint8ClampedArray };

export interface HostOptions {
  /** Pictures for the game's image("name", id). A missing one shows as a pink square and calls onError once. */
  images?: Record<string, PictureSource>;
  /** The run finished. The host has stopped stepping and goes on drawing. */
  onFinish?(end: { finishReason: number; steps: number; results: number[]; stateHash: string }): void;
  /**
   * 'run': it stopped without a finish (a trap, the step, log or work limit; status says which). 'draw': \@on_draw trapped (told once for each
   * place, the game goes on). 'image': a picture is missing. 'webgl': WebGL2 is not there or lost for good. 'engine': the engine crashed
   * and the run is lost. After 'run', 'webgl' and 'engine' nothing steps any more. line and column are 0 when there is no place.
   */
  onError?(error: { kind: 'run' | 'draw' | 'image' | 'webgl' | 'engine'; status: number; text: string; line: number; column: number }): void;
  /** The tab was hidden (true) or shown (false). While hidden nothing steps. */
  onHidden?(hidden: boolean): void;
  /** Focus came (true) or went (false): a page can show "click to play". */
  onFocus?(focused: boolean): void;
  /** After every step: for a page that shows the score outside the canvas. */
  onStep?(step: number): void;
  /** Default true. The run must have been started with sound: true. */
  sound?: boolean;
  /** 0 to 1. Default 0.7. */
  volume?: number;
  /** The URL of filter_modules.js, for tunes with filter lines. Without it such a lane plays its fallback sound. */
  filterModules?: string;
  /** The colour beside the view in fit mode, 0xRRGGBB. Default 0. */
  borderColor?: number;
  /** Give the canvas the focus at once. Default false: the first click does. */
  autoFocus?: boolean;
  /** For tests: a clock and a pixel ratio of the caller's. */
  clock?: { now(): number; request(callback: (now: number) => void): number; cancel(id: number): void };
  pixelRatio?(): number;
}

export interface Host {
  pause(): void;
  resume(): void;
  readonly paused: boolean;
  setVolume(volume: number): void;
  setMuted(muted: boolean): void;
  focus(): void;
  /** Takes every listener, the loop, the sound and the WebGL objects away. Does not destroy the run. */
  destroy(): void;
}

/** Browser only. The canvas gets a tabindex; its size on the page is the page's business (CSS). */
export declare function mountHost(canvas: HTMLCanvasElement, run: Run, options?: HostOptions): Host;

// the pure parts, for tests in Node
export interface ViewBox { scale: number; left: number; top: number; width: number; height: number; viewWidth: number; viewHeight: number }
/** Where the view lies in a box of cssWidth x cssHeight (CSS pixels): fit or expand. */
export declare function viewBox(view: { width: number; height: number; mode: number }, cssWidth: number, cssHeight: number): ViewBox;
/** A point in CSS pixels from the canvas' corner -> 1/8 units, rounded, clamped, and whether it is inside. */
export declare function toLogical(view: { width: number; height: number; mode: number }, box: ViewBox, x: number, y: number): { x: number; y: number; inside: boolean };
/** How many steps to play now (at most 5), what is left over (seconds) and alpha 0..255. */
export declare function planFrame(carry: number, elapsed: number): { steps: number; carry: number; alpha: number };
