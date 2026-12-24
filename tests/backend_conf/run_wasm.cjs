// run_wasm.cjs - runs the entry points of a module made by `ember_cli emit-wasm --profile script` (or backend_conf_runner) under
// node, printing one line per case in the form backend_conf_runner prints for the native backends:
//   wasm <fn> RESULT <hex> UNITS <n> GHASH <hash>
//   wasm <fn> TRAP <reason> LOC <line>:<col> OPS <a>,<b>|- UNITS <n> GHASH <hash>
// usage: node run_wasm.cjs module.wasm case1 [case2 ...]
'use strict';
const fs = require('fs');

const REASONS = ['none', 'bounds check', 'budget exceeded', 'stack overflow', 'illegal instruction', 'divide by zero', 'bad call target',
                 'unhandled throw', 'keyed dispatch padding', 'null dereference', 'integer overflow', 'division overflow', 'out of memory', 'assertion failed', 'missing return'];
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

// ----- the imported-memory mode (plan_WASM_BACKEND.md 12.12) -----
// The host owns the memory, the budget, the call-depth limit and the trap record, and provides the natives the module imports as
// ember.<name>. The test natives are the JavaScript twins of the ones in backend_conf_runner.cpp: the same functions, so a script
// that calls them gives the same result on every backend.
function makeHost(meta, mem) {
  const dv = () => new DataView(mem.buffer);
  const st = { tab: new Array(16).fill(0n), pending: null };
  const u8 = () => new Uint8Array(mem.buffer);
  const k = (v) => Number(BigInt.asIntN(64, v) & 15n);
  const I = (v) => BigInt.asIntN(64, v);
  const f32 = Math.fround;
  const nat = {
    t_k0: () => 41n,
    t_clear: () => { st.tab.fill(0n); },
    t_get: (a) => st.tab[k(a)],
    t_set1: (v) => { st.tab[0] = v; },
    t_add2: (a, b) => I(a + b * 3n),
    t_set: (a, v) => { st.tab[k(a)] = v; },
    t_add3: (a, b, c) => I(a * 7n + b * 5n + c),
    t_set3: (a, b, c) => { st.tab[k(a)] = I(b * 1000n + c); },
    t_mix4: (a, b, c, d) => I(BigInt.asUintN(64, a) * 1000003n ^ BigInt.asUintN(64, b) * 8191n ^ BigInt.asUintN(64, c) * 131n ^ BigInt.asUintN(64, d)),
    t_note4: (a, b, c, d) => { st.tab[k(a)] = I(st.tab[k(a)] + b + c * 2n + d * 3n); },
    t_sum: (p, n) => { let s = 0n; const m = u8(); for (let i = 0n; i < n; ++i) s += BigInt(m[p + Number(i)]); return s; },
    t_note_slice: (p, n) => { st.tab[1] = I(st.tab[1] + (n !== 0n ? BigInt(u8()[p]) : -1n)); },
    t_at: (p, n, i) => (i >= 0n && i < n ? BigInt(u8()[p + Number(i)]) : -1n),
    t_fill: (p, n, v) => { const m = u8(); for (let i = 0n; i < n; ++i) m[p + Number(i)] = Number(BigInt.asUintN(8, v)); return n; },
    t_charge: (n) => { const d = dv(); let b = d.getBigInt64(meta.budget_addr, true) - n; const out = b; if (b < 0n) b = 0n; d.setBigInt64(meta.budget_addr, b, true); return out; },
    t_pend: () => { if (st.pending === null) { st.pending = 'out of memory'; dv().setBigInt64(meta.budget_addr, 0n, true); } },
    t_fz: () => 1.5,
    t_f1: (x) => f32(f32(x * 2) + 0.25),
    t_f2: (x, y) => f32(x - f32(y * 0.5)),
    t_f3: (x, y, z) => f32(f32(x * y) + z),
    t_d1: (x) => x * 3 - 1,
    $fmod: (a, b) => a % b,
  };
  return { st, nat };
}

function runCaseImported(mod, meta, name, limit) {
  // The call-depth limit is the host's, set at run time. A module without depth checks is correct only from meta.min_call_depth up:
  // below that it must not run (the console runs that call on the interpreter), so a lower limit is a case this back end does not take.
  if (limit && limit < meta.min_call_depth) return `wasm ${name} SKIPPED`;
  const mem = new WebAssembly.Memory({ initial: meta.pages });
  const host = makeHost(meta, mem);
  const imp = { env: { memory: mem }, ember: {} };
  for (const i of WebAssembly.Module.imports(mod)) {
    if (i.module !== 'ember') continue;
    if (!host.nat[i.name]) throw new Error('no host native ' + i.name);
    imp.ember[i.name] = host.nat[i.name];
  }
  const dv = new DataView(mem.buffer);
  dv.setBigInt64(meta.budget_addr, BUDGET, true);
  dv.setInt32(meta.depth_limit_addr, limit || meta.max_call_depth, true);
  const inst = new WebAssembly.Instance(mod, imp);
  const ex = inst.exports[name];
  if (typeof ex !== 'function') return `wasm ${name} TRAP illegal instruction LOC 0:0 OPS - UNITS 0 GHASH ${'0'.repeat(16)}`;
  const gslice = () => new Uint8Array(mem.buffer, meta.globals_base, meta.globals_size);
  const units = () => BUDGET - new DataView(mem.buffer).getBigInt64(meta.budget_addr, true);
  try {
    const r = ex();
    const bits = r === undefined ? 0n : BigInt.asUintN(64, r);
    return `wasm ${name} RESULT 0x${bits.toString(16).padStart(16, '0')} UNITS ${units()} GHASH ${fnv(gslice())}`;
  } catch (e) {
    if (!(e instanceof WebAssembly.RuntimeError)) throw e;
    const d = new DataView(mem.buffer);
    const site = d.getUint32(meta.trap_record, true);
    let reason = 'illegal instruction', line = 0, col = 0, ops = '-';
    if (site >= 1 && site <= meta.sites.length) {
      const s = meta.sites[site - 1];
      reason = REASONS[s[0]] || 'unknown'; line = s[3]; col = s[4];
      if (s[5]) ops = `${d.getBigInt64(meta.trap_record + 8, true)},${d.getBigInt64(meta.trap_record + 16, true)}`;
      if (host.st.pending !== null && reason === 'budget exceeded') reason = host.st.pending;   // a pending trap saturated the budget: its reason wins
    }
    return `wasm ${name} TRAP ${reason} LOC ${line}:${col} OPS ${ops} UNITS ${units()} GHASH ${fnv(gslice())}`;
  }
}

if (require.main === module) {
  const [, , path, ...cases] = process.argv;
  if (!path) { console.error('usage: node run_wasm.cjs module.wasm case...'); process.exit(2); }
  const { mod, meta } = load(path);
  for (const c of cases) console.log(runCase(mod, meta, c));
}
module.exports = { load, runCase, runCaseImported, fnv, REASONS };
