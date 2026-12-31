// stack_child.mjs [beyond] - started by outside_test.mjs with a small stack: compiled recursion without an end at the greatest depth that its notes allow; `beyond`: the notes
// changed to allow four times as much, and a function with many variables. One line of JSON: for every kind what the step did, what replay said, whether a game still plays.
import { api, module } from '../wasm/data.mjs';
import { make } from './games.mjs';
import { closed } from './compiled_test.mjs';

const beyond = process.argv[2] === 'beyond', many = (k, t) => `fn f(n: i64) -> ${t} { ${Array.from({ length: k }, (_, i) => `let v${i}: ${t} = (n + ${i}) as ${t} * (3 as ${t});`).join(' ')} let r = f(n + 1); return r ${Array.from({ length: k }, (_, i) => `+ v${i}`).join(' ')}; }\n@on_step fn t() { result(0, f(0) as i64); }`;
const KINDS = {
  plain: 'fn f(n: i64) -> i64 { return f(n + 1) + 1; }\n@on_step fn t() { result(0, f(0)); }',
  fill: 'global g: u8[4096];\nfn fill(x: i64, y: i64) { if (x < 0 || y < 0 || x >= 1000000 || y >= 64) { return; } g[(y * 64 + x) & 4095] = 1; fill(x + 1, y); fill(x - 1, y); fill(x, y + 1); fill(x, y - 1); }\n@on_step fn t() { fill(0, 3); }',
  arguments: 'fn f(a: i64, b: i64, c: i64, d: i64, e: i64, g: i64, h: i64, i: i64) -> i64 { let q = a * b + c * d; let w = e * g + h * i; return f(a + 1, b + q, c + w, d, e, g, h, i) + q * w; }\n@on_step fn t() { result(0, f(0, 1, 2, 3, 4, 5, 6, 7)); }',
  handle: 'fn f(n: i64) -> i64 { let g = &f; return g(n + 1) + 1; }\n@on_step fn t() { result(0, f(0)); }',
  arrays: 'fn a(n: i64) -> i64 { let t: i64[16] = [n; 16]; return b(n + 1) * 2 + t[n & 15]; }\nfn b(n: i64) -> i64 { let t: i64[4] = [n, 1, 2, 3]; return a(n + 1) + t[n & 3]; }\n@on_step fn t() { result(0, a(0)); }',
  'many variables': many(40, 'i64'), 'many floats': many(40, 'f64'),
};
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
