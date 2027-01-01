// stack_child.mjs [beyond] - started by outside_test.mjs with a small stack: compiled recursion without an end at the greatest depth that its notes allow; `beyond`: the notes
// changed to allow four times as much, and a function with many variables. One line of JSON: for every kind what the step did, what replay said, whether a game still plays.
import { api, module } from '../wasm/data.mjs';
import { make } from './games.mjs';
import { closed } from './compiled_test.mjs';
import { KINDS } from './stack_kinds.mjs';

const beyond = process.argv[2] === 'beyond';
const out = {}, DEPTH_AT = 104;      // u32 "most depth" in the notes, from their start (the header, "EWGM")
for (const [name, source] of Object.entries(KINDS)) {
  const engine = await api.createEngine({ module }), m = await make(source), wasm = Buffer.from(m.wasm), at = wasm.lastIndexOf('EWGM') + DEPTH_AT, allowed = wasm.readUInt32LE(at), depth = Math.min(512, beyond ? allowed * 4 : allowed);
  if (beyond) wasm.writeUInt32LE(depth, at);
  const options = { source, seed: 1, compiled: new WebAssembly.Module(closed(wasm)), limits: { depth, workStep: 2000000000 } };
  let first, replay = '';
  try { const run = engine.start(options), st = run.step(); first = `${st} ${st === 2 ? run.diagnostics().pop().text : ''}`; } catch (e) { first = e.code; }
  if (first === 'crash') {      // the same from a log, which an idle game of the same length gives
    const calm = engine.start({ ...options, compiled: undefined, source: '@on_step fn t() {}' }); calm.step(); const log = calm.takeLog(); calm.destroy();
    log.set(new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(source))), 64); replay = engine.replay({ ...options, log }).reasonName;
  }
  const next = engine.start({ source: '@on_step fn t() { result(0, 7); }', seed: 1 }); next.step();
  out[name] = { depth, first, replay, next: next.results()[0] };
}
console.log(JSON.stringify(out));
