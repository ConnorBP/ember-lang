// reference.mjs - a second, slow and plain implementation of the parts of Ember Window that must never drift: the log, the random
// numbers, the bytes of the state hash. Written from window/core/ember_window.hpp, sharing no code with the core. Used to make
// vectors.json (make_vectors.mjs) and by the tests, which compare the core with it. Not for a page or a server.
import { KEYS, REASON as R } from '../../web/ember_window_const.mjs';

const KNOWN = new Set(Object.values(KEYS));
export const ZERO = Object.freeze({ keys: [], x: 0, y: 0, buttons: 0, wheel: 0, flags: 0 });
const full = (r) => ({ keys: [...(r.keys || [])].sort((a, b) => a - b), x: r.x | 0, y: r.y | 0, buttons: r.buttons | 0, wheel: r.wheel | 0, flags: r.flags | 0 });
const same = (a, b) => a.x === b.x && a.y === b.y && a.buttons === b.buttons && a.wheel === b.wheel && a.flags === b.flags && a.keys.join() === b.keys.join();

// ---- the log
const varint = (out, v) => { while (v > 127) { out.push((v % 128) | 128); v = Math.floor(v / 128); } out.push(v); };
const zigzag = (d) => (d >= 0 ? 2 * d : -2 * d - 1);
export function encodeBody(records) {
  const out = []; let prev = ZERO, repeat = 0;
  const flush = () => { if (repeat > 127) { out.push(255); varint(out, repeat - 128); } else if (repeat) out.push(128 | (repeat - 1)); repeat = 0; };
  for (const rec of records) {
    const r = full(rec);
    if (same(r, prev)) { repeat++; continue; }
    flush();
    const at = out.length; out.push(0);
    if (r.x !== prev.x || r.y !== prev.y) { out[at] |= 1; varint(out, zigzag(r.x - prev.x)); varint(out, zigzag(r.y - prev.y)); }
    const changed = [...new Set([...r.keys, ...prev.keys])].filter((k) => r.keys.includes(k) !== prev.keys.includes(k)).sort((a, b) => a - b);
    if (changed.length) { out[at] |= 2; out.push(changed.length, ...changed); }
    if (r.buttons !== prev.buttons) { out[at] |= 4; out.push(r.buttons); }
    if (r.flags !== prev.flags) { out[at] |= 8; out.push(r.flags); }
    if (r.wheel !== prev.wheel) { out[at] |= 16; out.push(r.wheel & 255); }
    prev = r;
  }
  flush();
  return Uint8Array.from(out);
}
// params: whole numbers, as numbers or as bigints
export const HEAD = 100;
export function makeLog(records, { seed, params = [], limits, engine, source }) {
  const body = encodeBody(records), at = HEAD + 8 * params.length, log = new Uint8Array(at + body.length), d = new DataView(log.buffer);
  log.set([0x45, 0x57, 0x4c, 0x47, 2, 0, HEAD, 0]);
  [records.length, body.length, seed, limits.workStep, limits.workEntry, limits.depth].forEach((v, i) => d.setUint32(8 + 4 * i, v, true));
  log.set(engine, 32); log.set(source, 64); d.setUint32(96, params.length, true);
  params.forEach((v, i) => d.setBigInt64(HEAD + 8 * i, BigInt(v), true));
  log.set(body, at);
  return log;
}
// Everything that can be said without the game: { reason, steps } or { reason: 0, records }.
export function readLog(log, { seed, params = [], limits, engine, source }) {
  const no = (reason) => ({ reason });
  if (log.length > limits.logBytes) return no(R.TOO_BIG);
  if (log.length < HEAD) return no(R.SHORT);
  const d = new DataView(log.buffer, log.byteOffset, log.length), eq = (at, b) => b.every((v, i) => log[at + i] === v);
  if (!eq(0, [0x45, 0x57, 0x4c, 0x47])) return no(R.MAGIC);
  if (log[4] !== 2) return no(R.VERSION);
  if (log[5] !== 0 || d.getUint16(6, true) !== HEAD) return no(R.HEAD);
  const count = d.getUint32(96, true), from = HEAD + 8 * count;
  if (d.getUint32(12, true) + from !== log.length) return no(R.LENGTH);
  const steps = d.getUint32(8, true);
  if (steps > limits.steps) return no(R.STEP_LIMIT);
  if (d.getUint32(20, true) !== limits.workStep || d.getUint32(24, true) !== limits.workEntry || d.getUint32(28, true) !== limits.depth) return no(R.LIMITS);
  if (engine && !eq(32, [...engine])) return no(R.ENGINE);
  if (d.getUint32(16, true) !== seed) return no(R.SEED);
  if (!eq(64, [...source])) return no(R.SOURCE);
  if (count !== params.length || params.some((v, i) => d.getBigInt64(HEAD + 8 * i, true) !== BigInt(v))) return no(R.PARAMS);
  let at = from, prev = ZERO, last = false; const records = [];
  const CUT = {}, BAD = {};
  const byte = () => { if (at >= log.length) throw CUT; return log[at++]; };
  const num = (most) => { let v = 0, m = 1; for (let i = 0; i < most; i++) { const b = byte(); v += (b & 127) * m; if (b < 128) { if (b === 0 && i) throw BAD; return v; } m *= 128; } throw BAD; };
  const unzig = (v) => (v & 1 ? -(v + 1) / 2 : v / 2);
  try {
    while (at < log.length) {
      const op = byte();
      if (op & 128) {
        if (last) return no(R.CODING);
        const n = op === 255 ? 128 + num(5) : (op & 127) + 1;
        if (n > steps - records.length) return no(R.STEP_COUNT);
        for (let i = 0; i < n; i++) records.push(prev);
        last = true; continue;
      }
      if (op === 0 || op > 31) return no(R.CODING);
      if (records.length === steps) return no(R.STEP_COUNT);
      const r = full(prev);
      if (op & 1) { const dx = unzig(num(3)), dy = unzig(num(3)); if (!dx && !dy) return no(R.CODING); r.x += dx; r.y += dy; if (Math.abs(r.x) > 32767 || Math.abs(r.y) > 32767) return no(R.RANGE); }
      if (op & 2) { const n = byte(); let before = -1; if (!n) return no(R.CODING); for (let i = 0; i < n; i++) { const k = byte(); if (k <= before) return no(R.CODING); if (!KNOWN.has(k)) return no(R.RANGE); before = k; r.keys = r.keys.includes(k) ? r.keys.filter((q) => q !== k) : [...r.keys, k].sort((a, b) => a - b); } }
      if (op & 4) { const b = byte(); if (b > 31) return no(R.RANGE); if (b === r.buttons) return no(R.CODING); r.buttons = b; }
      if (op & 8) { const b = byte(); if (b > 3) return no(R.RANGE); if (b === r.flags) return no(R.CODING); r.flags = b; }
      if (op & 16) { const b = (byte() << 24) >> 24; if (b === -128) return no(R.RANGE); if (b === r.wheel) return no(R.CODING); r.wheel = b; }
      records.push(r); prev = r; last = false;
    }
  } catch (e) { if (e === CUT) return no(R.CUT); if (e === BAD) return no(R.CODING); throw e; }
  return records.length === steps ? { reason: 0, records } : no(R.STEP_COUNT);
}
// EwInput, 24 bytes
export function inputBytes(r) {
  const b = new Uint8Array(24), d = new DataView(b.buffer);
  for (const k of r.keys) b[k >> 3] |= 1 << (k & 7);
  d.setInt16(16, r.x, true); d.setInt16(18, r.y, true); b[20] = r.buttons; d.setInt8(21, r.wheel); b[22] = r.flags;
  return b;
}

// ---- random numbers and the hash
const M = (1n << 64n) - 1n;
export class Random {
  constructor(seed) { this.s = BigInt(seed); }
  next() { this.s = (this.s + 0x9e3779b97f4a7c15n) & M; let z = this.s; z = ((z ^ (z >> 30n)) * 0xbf58476d1ce4e5b9n) & M; z = ((z ^ (z >> 27n)) * 0x94d049bb133111ebn) & M; return z ^ (z >> 31n); }
  rnd(n) { if (n <= 0) return 0; const b = BigInt(n); return Number(b <= 1n << 32n ? ((this.next() >> 32n) * b) >> 32n : this.next() % b); }
}
export class Hash {
  constructor() { this.h = 0xcbf29ce484222325n; }
  bytes(b) { for (const v of b) this.h = ((this.h ^ BigInt(v)) * 0x100000001b3n) & M; return this; }
  int(v, width) { let u = BigInt.asUintN(width * 8, BigInt(v)); const b = []; for (let i = 0; i < width; i++) { b.push(Number(u & 255n)); u >>= 8n; } return this.bytes(b); }
  f64(v) { if (Number.isNaN(v)) return this.int(0x7ff8000000000000n, 8); const d = new DataView(new ArrayBuffer(8)); d.setFloat64(0, v, true); return this.bytes(new Uint8Array(d.buffer)); }
  f32(v) { if (Number.isNaN(v)) return this.int(0x7fc00000, 4); const d = new DataView(new ArrayBuffer(4)); d.setFloat32(0, v, true); return this.bytes(new Uint8Array(d.buffer)); }
  // the last of all, after the globals; a run without params adds nothing
  params(list) { if (list.length) { this.int(list.length, 4); for (const v of list) this.int(v, 8); } return this; }
  text() { return 'ew1:' + this.h.toString(16).padStart(16, '0'); }
}
// everything of the hash before the globals
export function hashHead({ step, finished, finishReason, random, results, view, input }) {
  const h = new Hash().bytes([0x45, 0x57, 0x53, 0x31]).int(step, 4).int(finished ? 1 : 0, 1).int(finished ? finishReason : 0, 4).int(random, 8);
  for (let i = 0; i < 16; i++) h.int(results[i] || 0, 8);
  return h.int(view[0], 4).int(view[1], 4).int(view[2], 4).bytes(inputBytes(input));
}
