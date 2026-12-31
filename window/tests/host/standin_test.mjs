// The stand-in run is worth testing against: its log is a real log (reference.mjs reads it), it refuses what the core refuses, and its draw lists are the
// header's. If this file fails, a test that uses the stand-in means nothing.
import fs from 'node:fs';
import { createFakeRun, DrawList, readDrawList } from './fake_run.mjs';
import { readLog } from '../contract/reference.mjs';
import { DEFAULT_LIMITS, DRAW_WORDS, KEYS } from '../../web/ember_window_const.mjs';

const vectors = JSON.parse(fs.readFileSync(new URL('../contract/vectors.json', import.meta.url), 'utf8'));

export function standinTests(s) {
  const run = createFakeRun({ view: { width: 320, height: 180, mode: 0 }, seed: 5 });
  const recs = [{ keys: [KEYS.KeyA] }, { keys: [KEYS.KeyA], mouseX: 80, mouseY: -40, buttons: 1, focused: true }, { mouseX: 80, mouseY: -40, mouseIn: true, wheel: -2 }, {}, {}, {}];
  for (const r of recs) run.step(r);
  const log = run.takeLog(), got = readLog(log, { seed: 5, limits: DEFAULT_LIMITS, engine: new Uint8Array(32).fill(0xee), source: log.subarray(64, 96) });
  s.ok(got.reason === 0 && got.records.length === 6, 'the stand-in\'s log is read by the reference reader (6 steps)');
  const bad = (inp) => createFakeRun({ view: { width: 320, height: 180, mode: 0 } }).step(inp);
  s.eq([bad({ keys: [43] }), bad({ keys: [0] }), bad({ mouseX: 1281 }), bad({ mouseY: -721 }), bad({ mouseX: 1.5 }), bad({ wheel: -128 }), bad({ buttons: 32 }), bad({ keyBits: new Uint32Array(3) }), bad({ mouseX: -32768 })], [-2, -2, -2, -2, -2, -2, -2, -2, -2], 'the stand-in refuses an unknown key, a mouse outside the view, a fraction, wheel -128, a button beyond 5 (BAD_INPUT)');
  s.eq([bad({ mouseX: 1280, mouseY: -720, wheel: 127, buttons: 31, mouseIn: true, focused: true, keys: [KEYS.Space] })], [0], 'and takes the edge of what is allowed');
  const a = createFakeRun({ drawStepsToo: false }), b = createFakeRun({ drawStepsToo: true });
  for (let i = 0; i < 5; i++) { a.step({}); b.step({}); a.draw(0, 320, 180); b.draw(0, 320, 180); }
  s.ok(a.stateHash() !== b.stateHash(), 'control for T2: a run whose draw() also plays a step has another hash');
  const c = createFakeRun({}), d = createFakeRun({});
  for (let i = 0; i < 5; i++) { c.step({}); d.step({}); c.draw(0, 320, 180); d.draw(i * 50, 640, 360); }
  s.ok(c.stateHash() === d.stateHash(), 'drawing at other alphas and sizes leaves the hash alone');
  // the draw list: the contract's own picture (cls, one rectangle) comes out byte for byte
  const l = new DrawList().clear(0x101820ff).rect(-5, -5, 10, 10, 0xffc040ff);
  const hex = Buffer.from(l.toWords().buffer).toString('hex');
  s.eq(hex, vectors.good[0].picture, 'DrawList writes the contract\'s picture (vectors.json) byte for byte');
  const all = new DrawList().clear(1).rect(0, 0, 1, 1, 2).frame(0, 0, 1, 1, 1, 3).line(0, 0, 1, 1, 1, 4).disc(0, 0, 1, 5).ring(0, 0, 1, 1, 6).sprite(1, 0, 0).text(0, 0, 1, 7, 'AB').clip(0, 0, 1, 1).noclip();
  const w = all.toWords(), ops = []; for (let i = 0; i < w.length; i += w[i] >>> 8) ops.push([w[i] & 255, w[i] >>> 8]);
  s.eq(ops.map(([op, n]) => n === DRAW_WORDS[op] || op === 8), ops.map(() => true), 'every command has the word count of the header (a text: 6 and its letters)');
  s.eq(readDrawList(w).filter((x) => x.op === 8).map((x) => x.text), ['AB'], 'a text comes back as written');
}
