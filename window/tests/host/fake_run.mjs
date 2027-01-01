// fake_run.mjs - the stand-in for package A and B until the real engine is there: an object with the Run interface of ember_window.d.ts.
// It checks a step's input as the core does (EW_BAD_INPUT), keeps a real log (reference.mjs writes it), works out a hash of what it keeps, and
// gives draw lists as the header lays them out. Its "game" is a scene function the test hands in. It imports nothing of Node, so a test page can load it.
import { DEFAULT_LIMITS, DRAW, DRAW_WORDS, KEYS, STATUS } from '../../web/ember_window_const.mjs';
import { makeLog, hashHead, ZERO } from '../contract/reference.mjs';

const KNOWN = new Set(Object.values(KEYS));

/** Builds a draw list as ember_window.hpp lays it out. Colours are 0xRRGGBBAA numbers; places are in units from the middle of the view. */
export class DrawList {
  constructor() { this.words = []; }
  #f = new DataView(new ArrayBuffer(4));
  f(v) { this.#f.setFloat32(0, v, true); return this.#f.getUint32(0, true); }
  col(c) { return ((c >>> 24) | (((c >>> 16) & 255) << 8) | (((c >>> 8) & 255) << 16) | ((c & 255) << 24)) >>> 0; }   // r g b a bytes in memory
  op(op, ...w) { this.words.push((op | ((w.length + 1) << 8)) >>> 0, ...w); return this; }
  clear(c) { return this.op(DRAW.CLEAR, this.col(c)); }
  rect(x, y, w, h, c) { return this.op(DRAW.RECT, this.f(x), this.f(y), this.f(w), this.f(h), this.col(c)); }
  frame(x, y, w, h, t, c) { return this.op(DRAW.FRAME, this.f(x), this.f(y), this.f(w), this.f(h), this.f(t), this.col(c)); }
  line(x0, y0, x1, y1, t, c) { return this.op(DRAW.LINE, this.f(x0), this.f(y0), this.f(x1), this.f(y1), this.f(t), this.col(c)); }
  disc(x, y, r, c) { return this.op(DRAW.DISC, this.f(x), this.f(y), this.f(r), this.col(c)); }
  ring(x, y, r, t, c) { return this.op(DRAW.RING, this.f(x), this.f(y), this.f(r), this.f(t), this.col(c)); }
  /** x y is the middle; sx sy the size of one sprite pixel; a in radians clockwise; flags 1 = flip x, 2 = flip y */
  sprite(id, x, y, sx = 1, sy = sx, a = 0, tint = 0xffffffff, flags = 0) { return this.op(DRAW.SPRITE, (id | (flags << 16)) >>> 0, this.f(x), this.f(y), this.f(sx), this.f(sy), this.f(a), this.col(tint)); }
  text(x, y, s, c, str) {
    const b = new TextEncoder().encode(str), n = b.length, words = [];
    for (let i = 0; i < n; i += 4) words.push((b[i] | ((b[i + 1] || 0) << 8) | ((b[i + 2] || 0) << 16) | ((b[i + 3] || 0) << 24)) >>> 0);
    return this.op(DRAW.TEXT, this.f(x), this.f(y), this.f(s), this.col(c), n, ...words);
  }
  clip(x, y, w, h) { return this.op(DRAW.CLIP, this.f(x), this.f(y), this.f(w), this.f(h)); }
  noclip() { return this.op(DRAW.NOCLIP); }
  toWords() { return Uint32Array.from(this.words); }
}

/** Reads a draw list back into plain objects (for tests of the renderer's input and of this file). */
export function readDrawList(words) {
  const out = [], f = new DataView(new ArrayBuffer(4)), num = (w) => { f.setUint32(0, w, true); return f.getFloat32(0, true); };
  for (let i = 0; i < words.length;) {
    const op = words[i] & 255, n = words[i] >>> 8;
    if (n < 1) throw new Error('a command of 0 words');
    const w = Array.from(words.subarray(i + 1, i + n));
    if (op === DRAW.TEXT) { const len = w[4]; const bytes = []; for (let k = 0; k < len; k++) bytes.push((w[5 + (k >> 2)] >>> ((k & 3) * 8)) & 255); out.push({ op, x: num(w[0]), y: num(w[1]), s: num(w[2]), color: w[3], text: String.fromCharCode(...bytes) }); } else out.push({ op, w });
    i += n;
  }
  return out;
}
export const drawWordsOk = (op) => DRAW_WORDS[op] !== undefined;

/**
 * options: view {width,height,mode}, seed, scene(list, ctx), sprites: [{ id, width, height, pixels, name }], drawStepsToo (the control of T2: a draw that also
 * plays a step), finishAt (step number), limits.
 * ctx of the scene: { alpha, viewWidth, viewHeight, step, input }.
 */
export function createFakeRun(options = {}) {
  const view = { width: 320, height: 180, mode: 0, ...(options.view || {}) };
  const seed = options.seed ?? 1, limits = { ...DEFAULT_LIMITS, ...(options.limits || {}) };
  const source = options.source ?? 'fake game';
  const sha = new Uint8Array(32), engine = new Uint8Array(32).fill(0xee);   // (no SHA-256 here, so that a page can load this file: the stand-in's log only has to be a log)
  for (let i = 0; i < source.length; i++) sha[i % 32] = (sha[i % 32] * 31 + source.charCodeAt(i)) & 255;
  const records = []; let prev = ZERO, step = 0, status = STATUS.RUNNING, finishReason = null, hidden = 0, destroyed = false;
  const results = new Array(16).fill(0);
  const inputsSeen = [];
  const halfW = view.mode === 1 ? 32767 : 4 * view.width, halfH = view.mode === 1 ? 32767 : 4 * view.height;
  const toRecord = (inp) => {
    const bits = inp.keyBits ? Array.from(inp.keyBits) : null, keys = [];
    if (bits) { if (bits.length !== 4) return null; for (let k = 0; k < 128; k++) if ((bits[k >> 5] >>> (k & 31)) & 1) keys.push(k); } else for (const k of inp.keys || []) { if (!Number.isInteger(k)) return null; keys.push(k); }
    for (const k of keys) if (!KNOWN.has(k)) return null;
    const x = inp.mouseX ?? 0, y = inp.mouseY ?? 0, b = inp.buttons ?? 0, w = inp.wheel ?? 0;
    if (![x, y, b, w].every(Number.isInteger)) return null;
    if (Math.abs(x) > halfW || Math.abs(y) > halfH || x === -32768 || y === -32768) return null;
    if (b < 0 || b > 31 || w < -127 || w > 127) return null;
    return { keys: [...new Set(keys)].sort((a, c) => a - c), x, y, buttons: b, wheel: w, flags: (inp.mouseIn ? 1 : 0) | (inp.focused ? 2 : 0) };
  };
  const hashText = () => {
    const h = hashHead({ step, finished: status === STATUS.FINISHED, finishReason: finishReason || 0, random: BigInt(seed) + BigInt(step + hidden), results, view: [view.width, view.height, view.mode], input: prev });
    return h.int(0, 4).text();
  };
  const run = {
    inputsSeen, view: () => ({ ...view }),
    step(input = {}) {
      if (destroyed) throw Object.assign(new Error('destroyed'), { code: 'use' });
      if (status !== STATUS.RUNNING) return STATUS.RUN_IS_OVER;
      const r = toRecord(input);
      if (!r) return STATUS.BAD_INPUT;
      step++; records.push(r); prev = r; inputsSeen.push(r);
      results[0] = (results[0] + 1 + r.wheel + r.buttons) | 0;
      if (options.onStep) options.onStep(step, r, run);
      if (options.finishAt && step >= options.finishAt) { status = STATUS.FINISHED; finishReason = 1; }
      return status;
    },
    status: () => status, finished: () => status === STATUS.FINISHED, finishReason: () => finishReason, steps: () => step, results: () => results.slice(), stateHash: () => hashText(),
    takeLog: () => makeLog(records, { seed, limits, engine, source: sha }), diagnostics: () => [], takeTrace: () => [], units: () => 0, unitsRun: () => 0, destroy() { destroyed = true; },
    sprites: () => (options.sprites || []).map((s) => ({ ...s })),
    sounds: () => (options.sounds ? options.sounds(step) : { records: new Int32Array(0), musicFrom: 0, filters: new Int32Array(24), mix: new Int32Array(16) }),
    draw(alpha, vw, vh) {
      if (destroyed) throw Object.assign(new Error('destroyed'), { code: 'use' });
      run.drawCalls = (run.drawCalls || 0) + 1; run.lastDraw = { alpha, vw, vh };
      if (options.drawStepsToo) hidden++;      // the control: a draw that changes what the hash covers
      if (options.drawTraps) return null;
      const list = new DrawList();
      if (options.scene) options.scene(list, { alpha, viewWidth: vw, viewHeight: vh, step, input: prev });
      return { words: list.toWords(), cut: 0 };
    },
    drawCalls: 0, lastDraw: null,
  };
  return run;
}
