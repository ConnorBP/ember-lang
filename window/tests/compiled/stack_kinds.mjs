// stack_kinds.mjs - recursion without an end in the ways that need the JavaScript engine's stack: for stack_child.mjs (Node, a smaller stack than usual) and for a page, a Web
// Worker and a Worker, which have other stacks. It imports nothing.
const many = (k, t) => `fn f(n: i64) -> ${t} { ${Array.from({ length: k }, (_, i) => `let v${i}: ${t} = (n + ${i}) as ${t} * (3 as ${t});`).join(' ')} let r = f(n + 1); return r ${Array.from({ length: k }, (_, i) => `+ v${i}`).join(' ')}; }\n@on_step fn t() { result(0, f(0) as i64); }`;
export const KINDS = {
  plain: 'fn f(n: i64) -> i64 { return f(n + 1) + 1; }\n@on_step fn t() { result(0, f(0)); }',
  fill: 'global g: u8[4096];\nfn fill(x: i64, y: i64) { if (x < 0 || y < 0 || x >= 1000000 || y >= 64) { return; } g[(y * 64 + x) & 4095] = 1; fill(x + 1, y); fill(x - 1, y); fill(x, y + 1); fill(x, y - 1); }\n@on_step fn t() { fill(0, 3); }',
  arguments: 'fn f(a: i64, b: i64, c: i64, d: i64, e: i64, g: i64, h: i64, i: i64) -> i64 { let q = a * b + c * d; let w = e * g + h * i; return f(a + 1, b + q, c + w, d, e, g, h, i) + q * w; }\n@on_step fn t() { result(0, f(0, 1, 2, 3, 4, 5, 6, 7)); }',
  handle: 'fn f(n: i64) -> i64 { let g = &f; return g(n + 1) + 1; }\n@on_step fn t() { result(0, f(0)); }',
  arrays: 'fn a(n: i64) -> i64 { let t: i64[16] = [n; 16]; return b(n + 1) * 2 + t[n & 15]; }\nfn b(n: i64) -> i64 { let t: i64[4] = [n, 1, 2, 3]; return a(n + 1) + t[n & 3]; }\n@on_step fn t() { result(0, a(0)); }',
  'many variables': many(40, 'i64'), 'many floats': many(40, 'f64'),
};

/** Plays each with the greatest limits.depth that its game.wasm allows, compiled and interpreted: { name: [depth, compiled, interpreted] }, each a status with the trap's words, or the code of an
 *  error. list: [{ name, source, compiled (a module), depth }]. */
export async function deepest({ createEngine }, module, list) {
  const out = {};
  for (const { name, source, compiled, depth } of list) {
    const engine = await createEngine({ module }), play = (how) => { try { const r = engine.start({ source, seed: 1, compiled: how, limits: { depth, workStep: 2000000000 } }), s = r.step(); const said = `${s} ${s === 2 ? r.diagnostics().pop().text : ''}`; r.destroy(); return said; } catch (e) { return e.code; } };
    out[name] = [depth, play(compiled), play(null)];
  }
  return out;
}
