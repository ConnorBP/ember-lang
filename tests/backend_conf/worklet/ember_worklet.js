// ember_worklet.js - an AudioWorkletProcessor that runs one Ember audio module compiled to WebAssembly by `ember_cli emit-wasm
// --profile audio` (docs/planning/plan_WASM_BACKEND.md sections 4 and 8.2).
//
// processorOptions: { wasm: ArrayBuffer, params: Float32Array (one parameter vector per render quantum, concatenated),
//                     paramCount, rate }. The module is compiled here, synchronously, with the Math library for its three
// libm imports. Each process() call copies one 128-frame quantum into the module's input buffer, writes the parameter vector,
// calls ember_block(frames) and copies the output back. A trap (WebAssembly.RuntimeError) makes the node output silence and
// reports through the port, once.
class EmberFilter extends AudioWorkletProcessor {
  constructor(options) {
    super();
    const o = options.processorOptions;
    this.params = o.params;
    this.paramCount = o.paramCount;
    this.q = 0;
    this.dead = false;
    const mod = new WebAssembly.Module(o.wasm);
    const imports = { ember: {} };
    for (const i of WebAssembly.Module.imports(mod)) {
      const fn = { tan_f64: Math.tan, exp_f64: Math.exp, log_f64: Math.log }[i.name];
      if (!fn) throw new Error('unexpected import ' + i.name);
      imports.ember[i.name] = fn;
    }
    this.ex = new WebAssembly.Instance(mod, imports).exports;
    const ex = this.ex;
    this.ctx = ex.ember_ctx.value;
    this.inB = ex.ember_in.value;
    this.outB = ex.ember_out.value;
    this.pB = ex.ember_params.value;
    const dv = new DataView(ex.memory.buffer);
    const set64 = (off, v) => dv.setBigInt64(this.ctx + off, BigInt(v), true);
    set64(0, o.rate); set64(16, 1); set64(24, 1); set64(48, 32); set64(80, this.paramCount); set64(96, 0); set64(112, 0);
    dv.setBigInt64(Number(dv.getBigInt64(this.ctx + 32, true)), BigInt(this.inB), true);
    dv.setBigInt64(Number(dv.getBigInt64(this.ctx + 40, true)), BigInt(this.outB), true);
  }
  process(inputs, outputs) {
    const out = outputs[0][0];
    if (!out) return true;
    const n = out.length;
    if (this.dead) { out.fill(0); return true; }
    const inp = inputs[0] && inputs[0][0];
    const mem = this.ex.memory.buffer;
    const pc = this.paramCount;
    new Float32Array(mem, this.inB, n).set(inp ? inp.subarray(0, n) : new Float32Array(n));
    const off = this.q * pc;
    if (off + pc <= this.params.length) new Float32Array(mem, this.pB, pc).set(this.params.subarray(off, off + pc));
    this.q++;
    try {
      this.ex.ember_block(n);
    } catch (e) {
      this.dead = true;
      this.port.postMessage({ trap: String(e) });
      out.fill(0);
      return true;
    }
    out.set(new Float32Array(this.ex.memory.buffer, this.outB, n));
    return true;
  }
}
registerProcessor('ember-filter', EmberFilter);
