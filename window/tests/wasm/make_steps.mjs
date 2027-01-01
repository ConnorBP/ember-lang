// node window/tests/wasm/make_steps.mjs [FILE] - writes window/tests/steps.txt: the two games of window/tests/games with an input of their own (as a log), a room of sample/rooms.ember with its params and what its player does, and a hash
// over the state hash, the work and the status after EVERY step. proof.mjs (Node, workerd, Chromium) and tests/native/test_steps.cpp play them again. Make it anew
// when a game changes or the state hash gets another meaning, never to make a test pass.
import fs from 'node:fs';
import path from 'node:path';
import { WINDOW, api, module, text } from './data.mjs';
import { playSteps, stepsOfLog, toHex } from './proof.mjs';
import { numbersOf, playRoom } from '../../sample/rooms.mjs';
import { Random } from '../contract/reference.mjs';

const STEPS = 600, KEYS = Object.values(api.KEYS).filter((k) => k !== api.KEYS.Escape);
/** keys, mouse, buttons, wheel and focus as wild as a record allows; Escape at the end finishes the run */
function records(seed, mostX, mostY) {
  const r = new Random(seed), out = [], held = new Set(); let x = 0, y = 0, buttons = 0, flags = 0;
  for (let i = 0; i < STEPS; i++) {
    if (r.rnd(3) === 0) { const k = KEYS[r.rnd(KEYS.length)]; if (!held.delete(k)) held.add(k); }
    if (r.rnd(4)) { x = Math.max(-mostX, Math.min(mostX, x + r.rnd(2001) - 1000)); y = Math.max(-mostY, Math.min(mostY, y + r.rnd(2001) - 1000)); }
    if (r.rnd(5) === 0) buttons = r.rnd(32);
    if (r.rnd(9) === 0) flags = r.rnd(4);
    out.push({ keys: [...held, ...(i === STEPS - 1 ? [api.KEYS.Escape] : [])], mouseX: x, mouseY: y, buttons, wheel: r.rnd(6) ? 0 : r.rnd(255) - 127, mouseIn: (flags & 1) !== 0, focused: (flags & 2) !== 0 });
  }
  return out;
}
let out = '# made by window/tests/wasm/make_steps.mjs: name, seed, steps, hash over all steps, state hash at the end, log\n';
const room = { source: text('sample/rooms.ember'), seed: 23757, params: numbersOf(3, { hearts: 5, weapon: 1, damage: 3, speed: 4 }) };
room.records = stepsOfLog(playRoom(await api.createEngine({ module }), { source: room.source }, room, api.KEYS).log);
for (const [name, game] of [...[['numbers', 42, 1280, 800], ['texts', 4000000043, 32767, 32767]].map(([name, seed, mostX, mostY]) => [name, { source: text('tests/games', name + '.ember'), seed, records: records(seed, mostX, mostY) }]), ['rooms', room]]) {
  const p = playSteps(await api.createEngine({ module }), game), seed = game.seed;
  if (p.status !== api.STATUS.FINISHED || p.steps !== game.records.length) throw new Error(`${name} ended with status ${p.status} after ${p.steps} steps: ${JSON.stringify(p.diagnostics)}`);
  const log = p.log.slice(); log.fill(0xee, 32, 64);
  out += [name, seed, p.steps, p.chain, p.stateHash, toHex(log)].join('\t') + '\n';
}
fs.writeFileSync(process.argv[2] || path.join(WINDOW, 'tests/steps.txt'), out);
