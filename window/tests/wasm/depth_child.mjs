// depth_child.mjs DEPTH - started by depth_test.mjs with a small stack: five kinds of recursion without an end, warmed up first, then the greatest depth. Prints
// one line of JSON: for every kind what the first call did, what replay said, and whether a game still plays afterwards.
import { api, module } from './data.mjs';

const depth = Number(process.argv[2]);
const KINDS = {
  plain: 'fn f(n: i64, m: i64) -> i64 { if (n >= m) { return n; } return f(n + 1, m) + 1; }',
  two: 'fn g(n: i64, m: i64) -> i64 { if (n >= m) { return n; } return f(n + 1, m) + 1; }\nfn f(n: i64, m: i64) -> i64 { if (n >= m) { return n; } return g(n + 1, m) + 1; }',
  handle: 'fn f(n: i64, m: i64) -> i64 { if (n >= m) { return n; } let g = &f; return g(n + 1, m) + 1; }',
  lambda: 'fn f(n: i64, m: i64) -> i64 { if (n >= m) { return n; } let g = fn[m](x: i64) -> i64 { return f(x, m) + 1; }; return g(n + 1); }',
  frames: 'fn h(q: i64[], n: i64, m: i64) -> i64 { if (n >= m) { return n; } let mut z: i64[16]; z[n & 15] = n; return h(q, n + 1, m) + z[3] + q[0]; }\nglobal q: i64[8];\nfn f(n: i64, m: i64) -> i64 { return h(q[..], n, m); }',
};
const out = {};
for (const [name, defs] of Object.entries(KINDS)) {
  const engine = await api.createEngine({ module }), limits = { depth, workStep: 100000000 };
  // 400 steps of ordinary depth, so that the optimised code is there, then a depth without an end
  const source = defs + '\n@on_step fn t() { result(0, f(0, step() <= 400 ? 200 : 100000000)); if (step() == 402) { finish(0); } }';
  const run = engine.start({ source, seed: 1, limits }); let first, log = null;
  try { let st = 0; while (st === 0 && run.steps() < 401) st = run.step(); first = `${run.steps()} ${st === 2 ? run.diagnostics().find((d) => d.kind === 'trap').text : 'status ' + st}`; log = run.takeLog(); } catch (e) { first = e.code; }
  // the same from a log: 402 steps without input are one repeat
  if (log === null) { const calm = engine.start({ source: source.replace('step() <= 400 ? 200 : 100000000', '1'), seed: 1, limits }); while (calm.step() === 0); log = calm.takeLog(); calm.destroy(); const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(source))); log.set(digest, 64); }
  const replay = engine.replay({ source, seed: 1, limits, log }).reasonName;
  const next = engine.start({ source: '@on_step fn t() { result(0, 7); finish(0); }', seed: 1 }); next.step();
  out[name] = { first, replay, next: next.results()[0] };
}
console.log(JSON.stringify(out));
