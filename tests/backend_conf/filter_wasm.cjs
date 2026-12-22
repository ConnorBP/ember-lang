// filter_wasm.cjs - replays a filter_ref run in WebAssembly under node and compares the output with the native one.
// (docs/planning/plan_WASM_BACKEND.md section 8.2)
//
//   node filter_wasm.cjs module.wasm PREFIX [--check] [--time SECONDS] [--block N]
//
// The native run (filter_ref) left PREFIX.in/.params/.out/.libm/.json. This script feeds the same input and the same parameters
// block by block to the module's ember_block and compares the f32 output bit for bit. The three libm imports (tan, exp, log) are
// first replayed from the native record (with a check that the arguments are the same bits), which proves everything else is
// bit-exact; then Math.* is used, and finally one import at a time, which names the function a difference comes from.
'use strict';
const fs = require('fs');

function readF32(path) { const b = fs.readFileSync(path); return new Float32Array(b.buffer, b.byteOffset, b.length >> 2).slice(); }
function readLibm(path) {
  const b = fs.readFileSync(path);
  const n = b.length / 24;
  const dv = new DataView(b.buffer, b.byteOffset, b.length);
  const fn = new Uint8Array(n), arg = new BigUint64Array(n), res = new BigUint64Array(n);
  for (let i = 0; i < n; ++i) { fn[i] = dv.getUint32(i * 24, true); arg[i] = dv.getBigUint64(i * 24 + 8, true); res[i] = dv.getBigUint64(i * 24 + 16, true); }
  return { n, fn, arg, res };
}
const f64buf = new DataView(new ArrayBuffer(8));
function bitsOf(d) { f64buf.setFloat64(0, d, true); return f64buf.getBigUint64(0, true); }
function fromBits(u) { f64buf.setBigUint64(0, u, true); return f64buf.getFloat64(0, true); }
const NAMES = ['tan_f64', 'exp_f64', 'log_f64'];
const MATH = [Math.tan, Math.exp, Math.log];

// libm record split per function id
function splitLibm(rec) {
  const per = [[], [], []];
  for (let i = 0; i < rec.n; ++i) per[rec.fn[i]].push(i);
  return per;
}

function ulp32(a, b) {   // distance in f32 steps between two finite floats (ordered integer mapping)
  const ia = new Int32Array(new Float32Array([a]).buffer)[0], ib = new Int32Array(new Float32Array([b]).buffer)[0];
  const ma = ia < 0 ? -2147483648 - ia : ia, mb = ib < 0 ? -2147483648 - ib : ib;
  return Math.abs(ma - mb);
}

// mode[i] in 'replay' | 'math' for tan, exp, log. Returns { out, divergences: [n, n, n], first: [...] }
function runOnce(mod, ref, meta, params, input, libm, per, mode, opts = {}) {
  const cursors = [0, 0, 0];
  const div = [0, 0, 0];
  const first = [null, null, null];
  const imports = { ember: {} };
  for (const imp of WebAssembly.Module.imports(mod)) {
    const id = NAMES.indexOf(imp.name);
    if (id < 0) throw new Error('unexpected import ' + imp.name);
    if (mode[id] === 'math') imports.ember[imp.name] = MATH[id];
    else imports.ember[imp.name] = (x) => {
      const k = cursors[id]++;
      if (k >= per[id].length) { div[id]++; if (!first[id]) first[id] = { call: k, why: 'more calls than the native run made' }; return NaN; }
      const r = per[id][k];
      if (bitsOf(x) !== libm.arg[r]) { div[id]++; if (!first[id]) first[id] = { call: k, arg: bitsOf(x).toString(16), want: libm.arg[r].toString(16) }; }
      return fromBits(libm.res[r]);
    };
  }
  const inst = new WebAssembly.Instance(mod, imports);
  const ex = inst.exports;
  const mem = ex.memory;
  const dv = new DataView(mem.buffer);
  const ctx = ex.ember_ctx.value, inB = ex.ember_in.value, outB = ex.ember_out.value, pB = ex.ember_params.value;
  const stride = ex.ember_channel_stride.value;
  const P = meta.params, block = meta.block, frames = meta.frames;
  // AudioContext: see src/audio_abi.hpp
  const set64 = (off, v) => dv.setBigInt64(ctx + off, BigInt(v), true);
  set64(0, meta.rate);          // sample rate
  set64(16, 1); set64(24, 1);   // channels
  set64(48, 32);                // sample precision
  set64(80, P);                 // parameter count
  set64(96, 0); set64(112, 0);  // no parameter changes, no events
  // channel pointer tables: in = [inB], out = [outB]
  const inTab = Number(dv.getBigInt64(ctx + 32, true)), outTab = Number(dv.getBigInt64(ctx + 40, true));
  dv.setBigInt64(inTab, BigInt(inB), true);
  dv.setBigInt64(outTab, BigInt(outB), true);
  const out = new Float32Array(frames);
  const blocks = Math.ceil(frames / block);
  const t0 = process.hrtime.bigint();
  for (let b = 0, off = 0; b < blocks; ++b, off += block) {
    const n = Math.min(block, frames - off);
    new Float32Array(mem.buffer, inB, n).set(input.subarray(off, off + n));
    new Float32Array(mem.buffer, pB, P).set(params.subarray(b * P, (b + 1) * P));
    ex.ember_block(n);
    out.set(new Float32Array(mem.buffer, outB, n), off);
  }
  const ns = Number(process.hrtime.bigint() - t0);
  return { out, div, first, cursors, ns };
}

function compareOut(a, b) {
  let diff = 0, maxAbs = 0, maxUlp = 0, firstAt = -1;
  const ua = new Uint32Array(a.buffer, a.byteOffset, a.length), ub = new Uint32Array(b.buffer, b.byteOffset, b.length);
  for (let i = 0; i < a.length; ++i) {
    if (ua[i] !== ub[i]) {
      ++diff; if (firstAt < 0) firstAt = i;
      const d = Math.abs(a[i] - b[i]); if (!(d <= maxAbs)) maxAbs = d;   // NaN-safe: a NaN difference counts as the maximum
      const u = Number.isFinite(a[i]) && Number.isFinite(b[i]) ? ulp32(a[i], b[i]) : Infinity;
      if (u > maxUlp) maxUlp = u;
    }
  }
  return { diff, maxAbs, maxUlp, firstAt };
}

// Timing: the whole scene over and over on one instance (warm: the first pass is dropped), ns per sample per block, median and p99.
function timeRun(mod, meta, params, input, passes) {
  const imports = { ember: {} };
  for (const imp of WebAssembly.Module.imports(mod)) imports.ember[imp.name] = MATH[NAMES.indexOf(imp.name)];
  const ex = new WebAssembly.Instance(mod, imports).exports;
  const mem = ex.memory, dv = new DataView(mem.buffer);
  const ctx = ex.ember_ctx.value, inB = ex.ember_in.value, outB = ex.ember_out.value, pB = ex.ember_params.value;
  const P = meta.params, block = meta.block, frames = meta.frames;
  const set64 = (off, v) => dv.setBigInt64(ctx + off, BigInt(v), true);
  set64(0, meta.rate); set64(16, 1); set64(24, 1); set64(48, 32); set64(80, P); set64(96, 0); set64(112, 0);
  dv.setBigInt64(Number(dv.getBigInt64(ctx + 32, true)), BigInt(inB), true);
  dv.setBigInt64(Number(dv.getBigInt64(ctx + 40, true)), BigInt(outB), true);
  const blocks = Math.ceil(frames / block);
  const per = [];
  for (let pass = 0; pass < passes; ++pass) {
    for (let b = 0, off = 0; b < blocks; ++b, off += block) {
      const n = Math.min(block, frames - off);
      new Float32Array(mem.buffer, inB, n).set(input.subarray(off, off + n));
      new Float32Array(mem.buffer, pB, P).set(params.subarray(b * P, (b + 1) * P));
      const t0 = process.hrtime.bigint();
      ex.ember_block(n);
      const dt = Number(process.hrtime.bigint() - t0);
      if (pass > 0 && n === block) per.push(dt / n);
    }
  }
  per.sort((a, b) => a - b);
  return { median: per[per.length >> 1], p99: per[Math.floor(per.length * 0.99)], n: per.length };
}

if (require.main === module) {
  const args = process.argv.slice(2);
  const wasmPath = args[0], prefix = args[1];
  const flags = new Set(args.slice(2));
  const meta = JSON.parse(fs.readFileSync(prefix + '.json', 'utf8'));
  const input = readF32(prefix + '.in'), params = readF32(prefix + '.params'), ref = readF32(prefix + '.out');
  const libm = readLibm(prefix + '.libm'), per = splitLibm(libm);
  const mod = new WebAssembly.Module(fs.readFileSync(wasmPath));
  const used = WebAssembly.Module.imports(mod).map((i) => i.name);
  if (flags.has('--time')) {
    const t = timeRun(mod, meta, params, input, 6);
    console.log(`wasm under node ${process.version}: ${t.median.toFixed(1)} ns/sample median, ${t.p99.toFixed(1)} p99 (${t.n} blocks of ${meta.block})`);
    process.exit(0);
  }
  const report = {};
  const show = (label, r) => {
    const c = compareOut(r.out, ref);
    console.log(`${label}: ${c.diff} of ${ref.length} samples differ, max |diff| ${c.maxAbs}, max ${c.maxUlp} f32 ulp` + (c.firstAt >= 0 ? `, first at ${c.firstAt}` : '') +
                `; replay divergences tan/exp/log ${r.div.join('/')}`);
    return c;
  };
  // 1. everything but libm, proven by replay
  const rep = runOnce(mod, ref, meta, params, input, libm, per, ['replay', 'replay', 'replay']);
  report.replay = show('replay (libm results and arguments from the native run)', rep);
  report.replay_div = rep.div;
  // 2. Math.*
  const mth = runOnce(mod, ref, meta, params, input, libm, per, ['math', 'math', 'math']);
  report.math = show('Math.tan/exp/log', mth);
  // 3. one import at a time
  for (let id = 0; id < 3; ++id) {
    if (!used.includes(NAMES[id])) continue;
    const mode = ['replay', 'replay', 'replay']; mode[id] = 'math';
    const r = runOnce(mod, ref, meta, params, input, libm, per, mode);
    report['only_' + NAMES[id]] = show(`only ${NAMES[id]} from Math`, r);
  }
  // 4. the libm functions themselves: how often Math differs from the native library on the arguments the filter used
  for (let id = 0; id < 3; ++id) {
    let n = 0, d = 0, maxU = 0n;
    for (const r of per[id]) {
      ++n;
      const got = bitsOf(MATH[id](fromBits(libm.arg[r])));
      if (got !== libm.res[r]) { ++d; const u = got > libm.res[r] ? got - libm.res[r] : libm.res[r] - got; if (u > maxU) maxU = u; }
    }
    console.log(`${NAMES[id]}: ${n} calls, Math differs from the native library on ${d} (max ${maxU} ulp)`);
  }
  if (flags.has('--check')) process.exit(report.replay.diff === 0 && rep.div.every((x) => x === 0) ? 0 : 1);
}
module.exports = { readF32, readLibm, splitLibm, runOnce, compareOut };
