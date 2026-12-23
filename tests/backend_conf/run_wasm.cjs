// run_wasm.cjs - runs the entry points of a module made by `ember_cli emit-wasm --profile script` (or backend_conf_runner) under
// node, printing one line per case in the form backend_conf_runner prints for the native backends:
//   wasm <fn> RESULT <hex> UNITS <n> GHASH <hash>
//   wasm <fn> TRAP <reason> LOC <line>:<col> OPS <a>,<b>|- UNITS <n> GHASH <hash>
// usage: node run_wasm.cjs module.wasm case1 [case2 ...]
'use strict';
const fs = require('fs');

const REASONS = ['none', 'bounds check', 'budget exceeded', 'stack overflow', 'illegal instruction', 'divide by zero', 'bad call target',
                 'unhandled throw', 'keyed dispatch padding', 'null dereference', 'integer overflow', 'division overflow', 'out of memory'];
const BUDGET = 50000000n;   // keep in step with kBudget in backend_conf_runner.cpp

function fnv(bytes) {
  let h = 0xcbf29ce484222325n;
  const mask = 0xffffffffffffffffn;
  for (let i = 0; i < bytes.length; ++i) { h ^= BigInt(bytes[i]); h = (h * 0x100000001b3n) & mask; }
  return h.toString(16).padStart(16, '0');
}

function load(path) {
  const bytes = fs.readFileSync(path);
  const mod = new WebAssembly.Module(bytes);
  const sec = WebAssembly.Module.customSections(mod, 'ember.meta');
  const meta = sec.length ? JSON.parse(Buffer.from(sec[0]).toString('utf8')) : {};
  return { mod, meta };
}

function runCase(mod, meta, name, imports) {
  const inst = new WebAssembly.Instance(mod, imports || {});
  const mem = inst.exports.memory;
  const ex = inst.exports[name];
  inst.exports.ember_budget.value = BUDGET;
  let out;
  if (typeof ex !== 'function') return `wasm ${name} TRAP illegal instruction LOC 0:0 OPS - UNITS 0 GHASH ${'0'.repeat(16)}`;
  const gslice = () => new Uint8Array(mem.buffer, meta.globals_base, meta.globals_size);
  try {
    const r = ex();
    const bits = r === undefined ? 0n : BigInt.asUintN(64, r);
    const units = BUDGET - inst.exports.ember_budget.value;
    out = `wasm ${name} RESULT 0x${bits.toString(16).padStart(16, '0')} UNITS ${units} GHASH ${fnv(gslice())}`;
  } catch (e) {
    if (!(e instanceof WebAssembly.RuntimeError)) throw e;
    const dv = new DataView(mem.buffer);
    const site = dv.getUint32(meta.trap_record, true);
    const units = BUDGET - inst.exports.ember_budget.value;
    let reason = 'illegal instruction', line = 0, col = 0, ops = '-';
    if (site >= 1 && site <= meta.sites.length) {
      const s = meta.sites[site - 1];
      reason = REASONS[s[0]] || 'unknown'; line = s[3]; col = s[4];
      if (s[5]) ops = `${dv.getBigInt64(meta.trap_record + 8, true)},${dv.getBigInt64(meta.trap_record + 16, true)}`;
    } else {
      // not one of our checks: the engine's own trap (out-of-bounds memory access and so on)
      reason = 'illegal instruction';
    }
    out = `wasm ${name} TRAP ${reason} LOC ${line}:${col} OPS ${ops} UNITS ${units} GHASH ${fnv(gslice())}`;
  }
  return out;
}

if (require.main === module) {
  const [, , path, ...cases] = process.argv;
  if (!path) { console.error('usage: node run_wasm.cjs module.wasm case...'); process.exit(2); }
  const { mod, meta } = load(path);
  for (const c of cases) console.log(runCase(mod, meta, c));
}
module.exports = { load, runCase, fnv, REASONS };
