// memory.mjs - a native that cannot get memory, in the place that runs it (Node, a Worker, a page): the engine with the switches for faults (ew_faults.wasm) is
// asked for the same run interpreted and compiled, with the fault off, on, and on as another one (host_exception_traps: the exception taken for a trap, which must be
// found). Imports nothing, so that all three can load it. Gives [what, ...answers]: each answer is [reasonName, steps, diagnostics].
const fromHex = (h) => Uint8Array.from(h.match(/../g) || [], (b) => parseInt(b, 16));

/** createEngine: of ember_window.mjs; faults: the compiled ew_faults.wasm; compiled: the game.wasm made with it; source, log: the game and a played run of it (log as hex) */
export async function memoryAnswers({ createEngine, faults, compiled, source, log }) {
  const Real = WebAssembly.Instance; let last = null;
  WebAssembly.Instance = function Instance(m, given) { const i = new Real(m, given); if (m === faults) last = i.exports; return i; };
  let engine, x; try { engine = await createEngine({ module: faults }); x = last; } finally { WebAssembly.Instance = Real; }
  const fault = (name) => { const b = new TextEncoder().encode(name || ''), p = x.ew_alloc(b.length); new Uint8Array(x.memory.buffer).set(b, p); const known = x.ew_fault(name ? p : 0, b.length); x.ew_free(p); if (!known) throw new Error('no fault named ' + name); };
  const bytes = fromHex(log), ask = (how) => { const r = engine.replay({ source, seed: 1, log: bytes, ...how }); return [r.reasonName, r.steps, r.diagnostics.map((d) => `${d.kind} ${d.text}`)]; };
  const out = {};
  out.open = [ask({}), ask({ compiled })];
  fault('native_no_memory'); out.noMemory = [ask({}), ask({ compiled })];
  fault('host_exception_traps'); out.taken = [ask({}), ask({ compiled })];
  fault(null); out.after = [ask({}), ask({ compiled })];
  return out;
}

export const MEMORY_GAME = '@on_step fn t() { if (step() == 3) { trace("x"); } if (step() == 5) { finish(1); } }';
