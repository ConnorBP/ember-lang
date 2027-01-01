// ember_window_const.mjs - the numbers of window/core/ember_window.hpp that JavaScript needs. tests/contract/const_test.mjs compares
// the two files. No imports, nothing runs here: the engine and the browser host both take this in.
export const ABI_VERSION = 3;
export const STEPS_PER_SECOND = 60;
export const ENGINE_MARK = 'EMBER-WINDOW-ENGINE-HASH-FOLLOWS';   // in the .wasm file, then a 0, then the 32 bytes of ew_engine_hash()
export const HASH_MARK = 0xee;        // those 32 bytes while the hash is worked out
export const ENGINE_HASH_BYTES = 32;
export const GAME_SECTION = 'ember_window.game';   // the custom section of a game.wasm with its notes

// limits, in the order of EwLimits: 6 x u32, then workRun as u64 (at byte 24, low word first)
export const LIMIT_NAMES = Object.freeze(['steps', 'logBytes', 'workStep', 'workEntry', 'depth', 'workDraw', 'workRun']);
export const LIMIT_BYTES = 32;
export const DEFAULT_LIMITS = Object.freeze({ steps: 36000, logBytes: 262144, workStep: 1000000, workEntry: 10000000, depth: 256, workDraw: 2000000, workRun: 3000000000 });
export const LEAST_LIMITS = Object.freeze({ steps: 1, logBytes: 100, workStep: 1000, workEntry: 1000, depth: 8, workDraw: 1000, workRun: 1000 });
export const MOST_LIMITS = Object.freeze({ steps: 10000000, logBytes: 16777216, workStep: 2000000000, workEntry: 2000000000, depth: 512, workDraw: 2000000000, workRun: 9007199254740991 });

export const FLAG = Object.freeze({ RECORD: 1, SOUND: 2, ANY_ENGINE: 4 });
export const STATUS = Object.freeze({ RUNNING: 0, FINISHED: 1, TRAPPED: 2, NOT_STARTED: 3, STEP_LIMIT: 4, LOG_LIMIT: 5, WORK_LIMIT: 6, RUN_IS_OVER: -1, BAD_INPUT: -2 });
export const REASON = Object.freeze({
  OK: 0, TOO_BIG: 1, SHORT: 2, MAGIC: 3, VERSION: 4, HEAD: 5, LENGTH: 6, STEP_LIMIT: 7, LIMITS: 8, ENGINE: 9, SOURCE: 10, SEED: 11,
  CUT: 12, CODING: 13, RANGE: 14, STEP_COUNT: 15, AFTER_FINISH: 16, NOT_FINISHED: 17, TRAP: 18, COMPILE: 19, MEMORY: 20,
  WORK: 21, ENGINE_STOPPED: 22, PARAMS: 23,
});

// input: byte places in EwInput (24 bytes), button bits, flag bits
export const INPUT = Object.freeze({ KEYS: 0, MOUSE_X: 16, MOUSE_Y: 18, BUTTONS: 20, WHEEL: 21, FLAGS: 22, BYTES: 24 });
// The bits of MouseEvent.buttons, not the numbers of MouseEvent.button (there 1 is the middle one). In the language MOUSE_LEFT .. MOUSE_FORWARD
// are the numbers 0 to 4 of these bits.
export const BUTTON_MASK = Object.freeze({ LEFT: 1, RIGHT: 2, MIDDLE: 4, BACK: 8, FORWARD: 16 });
export const INPUT_FLAG = Object.freeze({ MOUSE_IN: 1, FOCUSED: 2 });

// KeyboardEvent.code -> key number (USB HID usage; modifiers at 112..118)
export const KEYS = Object.freeze({
  KeyA: 4, KeyB: 5, KeyC: 6, KeyD: 7, KeyE: 8, KeyF: 9, KeyG: 10, KeyH: 11, KeyI: 12, KeyJ: 13, KeyK: 14, KeyL: 15, KeyM: 16, KeyN: 17, KeyO: 18,
  KeyP: 19, KeyQ: 20, KeyR: 21, KeyS: 22, KeyT: 23, KeyU: 24, KeyV: 25, KeyW: 26, KeyX: 27, KeyY: 28, KeyZ: 29, Digit1: 30, Digit2: 31, Digit3: 32,
  Digit4: 33, Digit5: 34, Digit6: 35, Digit7: 36, Digit8: 37, Digit9: 38, Digit0: 39, Enter: 40, Escape: 41, Backspace: 42, Space: 44, Minus: 45,
  Equal: 46, BracketLeft: 47, BracketRight: 48, Backslash: 49, Semicolon: 51, Quote: 52, Backquote: 53, Comma: 54, Period: 55, Slash: 56, CapsLock:
  57, Insert: 73, Home: 74, PageUp: 75, Delete: 76, End: 77, PageDown: 78, ArrowRight: 79, ArrowLeft: 80, ArrowDown: 81, ArrowUp: 82, NumpadDivide:
  84, NumpadMultiply: 85, NumpadSubtract: 86, NumpadAdd: 87, NumpadEnter: 88, Numpad1: 89, Numpad2: 90, Numpad3: 91, Numpad4: 92, Numpad5: 93,
  Numpad6: 94, Numpad7: 95, Numpad8: 96, Numpad9: 97, Numpad0: 98, NumpadDecimal: 99, IntlBackslash: 100, ControlLeft: 112, ShiftLeft: 113, AltLeft:
  114, ControlRight: 116, ShiftRight: 117, AltRight: 118,
});

// how many whole numbers start and replay take as params, and the bytes of one
export const MOST_PARAMS = 4096;
export const PARAM_BYTES = 8;

// the log's head; the params follow it, then the steps
export const LOG = Object.freeze({ HEAD: 100, VERSION: 2, AT_STEPS: 8, AT_BODY: 12, AT_SEED: 16, AT_WORK_STEP: 20, AT_WORK_ENTRY: 24, AT_DEPTH: 28, AT_ENGINE: 32, AT_SOURCE: 64, AT_PARAMS: 96 });

// the draw list: op numbers and words of a command (TEXT: 6 and the letters)
export const DRAW = Object.freeze({ CLEAR: 1, RECT: 2, FRAME: 3, LINE: 4, DISC: 5, RING: 6, SPRITE: 7, TEXT: 8, CLIP: 9, NOCLIP: 10 });
export const DRAW_WORDS = Object.freeze([0, 2, 6, 7, 7, 5, 6, 8, 6, 5, 1]);
export const FLIP = Object.freeze({ X: 1, Y: 2 });
export const SPRITE_KIND = Object.freeze({ NONE: 0, PIXELS: 1, PICTURE: 2 });
export const VIEW = Object.freeze({ FIT: 0, EXPAND: 1 });
