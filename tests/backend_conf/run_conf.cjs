// run_conf.cjs - the backend conformance driver (docs/planning/plan_WASM_BACKEND.md section 8).
//
// For every script it runs backend_conf_runner (the ThinIR interpreter and the host JIT; the same runner under qemu-aarch64 gives the ARM64
// JIT) and compares their one-line-per-case output with the same cases run on the WebAssembly module the emitter made, under node. All
// backends must print the same text: the result bits or the trap (reason, line, column, operands), the budget units used and a hash of
// the globals block. NaNs never appear in the text, so they need no special case.
//
// Skips are explicit. allowlist.txt names every script the wasm emitter refuses, with the sorted list of constructs it refuses; a refusal
// that is not listed fails, a listed script that now compiles fails, and the number of scripts compared must reach --floor.
'use strict';
const fs = require('fs');
const path = require('path');
const cp = require('child_process');
const { load, runCase, runCaseImported } = require('./run_wasm.cjs');
const tidy = require('../../tools/test_tmp/tidy.cjs');

function parseArgs(argv) {
  const o = { dirs: [], files: [], globs: [], passes: 'default', jobs: 6, floor: 0, timeout: 300000, runner: null, a64: null, allowlist: null,
              update: false, imported: false, depth: 0, mutant: 0, verbose: false, tmp: null, expectMismatch: false, wasmOnlyAgainst: 'interp' };
  for (let i = 2; i < argv.length; ++i) {
    const a = argv[i];
    const next = () => argv[++i];
    if (a === '--runner') o.runner = next();
    else if (a === '--a64') o.a64 = next();               // a command prefix + runner path, as one string: "qemu-aarch64 -cpu cortex-a35 /path/runner"
    else if (a === '--dir') o.dirs.push(next());           // DIR or DIR:prefix1,prefix2 (only files starting with a prefix)
    else if (a === '--file') o.files.push(next());
    else if (a === '--passes') o.passes = next();
    else if (a === '--jobs') o.jobs = +next();
    else if (a === '--floor') o.floor = +next();
    else if (a === '--allowlist') o.allowlist = next();
    else if (a === '--update-allowlist') o.update = true;
    else if (a === '--mutant') o.mutant = +next();
    else if (a === '--depth') o.depth = +next();           // run every back end at this call-depth limit
    else if (a === '--imported') o.imported = true;      // the imported-memory module (a host with its own memory and natives), not the self-contained one
    else if (a === '--tmp') o.tmp = next();
    else if (a === '--timeout') o.timeout = +next();
    else if (a === '--max-canonical') o.maxCanonical = +next();   // at most so many functions that the interpreter does not decode
    else if (a === '--interp-fault') o.interpFault = next();      // a deliberate fault in its decoder (interp_bc::BcFault)
    else if (a === '--verbose') o.verbose = true;
    else if (a === '--expect-mismatch') o.expectMismatch = true;   // the runner's control: a deliberate difference must be reported
    else throw new Error('unknown argument ' + a);
  }
  return o;
}

// The time limit only ends a run that hangs: three scripts keep the optimisation passes busy for 10 to 20 seconds of processor time, which was
// more than a minute on a full machine. When the limit passes while this process is busy itself (it runs the wasm modules), Node throws the
// output of a child away that had ended well in the meantime, and reports no error; that is told here from a runner that printed nothing.
function sh(cmdline, args, timeout) {
  return new Promise((resolve) => {
    const t0 = Date.now();
    cp.execFile(cmdline, args, { timeout, maxBuffer: 64 << 20, encoding: 'utf8' }, (err, stdout, stderr) => {
      resolve({ code: err ? (err.code === undefined ? 1 : err.code) : 0, killed: !!(err && err.killed) || (!stdout && Date.now() - t0 >= timeout), stdout: stdout || '', stderr: stderr || '' });
    });
  });
}

function casesOf(src) {
  const cases = ['main'];
  for (const m of src.matchAll(/^\/\/\s*matrix-case:\s*([A-Za-z_][A-Za-z0-9_]*)/gm)) if (!cases.includes(m[1])) cases.push(m[1]);
  for (const m of src.matchAll(/^\/\/\s*conf-case:\s*([A-Za-z_][A-Za-z0-9_]*)/gm)) if (!cases.includes(m[1])) cases.push(m[1]);
  return cases;
}

function parseLines(text) {
  const per = {};   // backend -> case -> line (without the backend prefix)
  const refused = [];
  let compileError = null, other = [], skip = null;
  const skips = {}, jitFailed = [], canonical = [];
  let functions = 0;
  for (const line of text.split('\n')) {
    if (!line) continue;
    if (line.startsWith('COMPILE-ERROR')) { compileError = line.slice(14); continue; }
    if (line.startsWith('REFUSED ')) { refused.push(line.slice(8).split(' :: ')[0]); continue; }
    if (line === 'wasm-refused') continue;
    if (line.startsWith('NATIVE-SKIP')) { skip = line.slice(12); continue; }
    if (line.startsWith('SKIP ')) { const m2 = /^SKIP (\S+) (.*)$/.exec(line); skips[m2[1]] = m2[2]; continue; }
    if (line.startsWith('INTERP ')) { functions = +line.split(' ')[1]; continue; }
    if (line.startsWith('CANONICAL ')) { canonical.push(line.slice(10)); continue; }
    if (line.startsWith('jit-compile-failed')) { jitFailed.push(line); continue; }
    const m = /^(interp|jit) (\S+) (.*)$/.exec(line);
    if (m) { (per[m[1]] = per[m[1]] || {})[m[2]] = m[3]; continue; }
    other.push(line);
  }
  return { per, refused, compileError, other, skip, skips, jitFailed, functions, canonical };
}

async function runFile(o, file, wasmPath) {
  const src = fs.readFileSync(file, 'utf8');
  const cases = casesOf(src);
  const args = ['--interp-audit', ...(o.interpFault ? ['--interp-fault', o.interpFault] : []), '--passes', o.passes, ...(o.imported ? ['--imported'] : []), ...(o.depth ? ['--depth', String(o.depth)] : []), '--wasm-out', wasmPath, '--cases', cases.join(','), '--mutant', String(o.mutant), file];
  const r = await sh(o.runner, args, o.timeout);
  const res = { file, cases, native: null, a64: null, wasm: null, status: 'ok', notes: [] };
  if (r.killed) { res.status = 'timeout'; return res; }
  const p = parseLines(r.stdout);
  if (p.compileError !== null) { res.status = 'frontend'; res.reason = p.compileError; return res; }
  if (r.code !== 0) { res.status = 'runner-failed'; res.reason = `exit ${r.code}: ` + (r.stderr || r.stdout).slice(-300); return res; }
  res.native = p.per;
  res.functions = p.functions; res.canonical = p.canonical;
  res.skips = p.skips;
  if (p.jitFailed.length) { res.status = 'runner-failed'; res.reason = p.jitFailed[0]; return res; }
  if (p.skip) { res.status = 'native-skip'; res.reason = p.skip; res.constructs = [...new Set(p.refused)].sort(); return res; }
  if (o.a64) {
    const parts = o.a64.split(' ');
    const ra = await sh(parts[0], [...parts.slice(1), '--passes', o.passes, '--cases', cases.join(','), '--mutant', '0', ...(o.imported ? ['--imported'] : []), ...(o.depth ? ['--depth', String(o.depth)] : []), file], o.timeout * 3);
    if (ra.killed) { res.status = 'runner-failed'; res.reason = 'aarch64 runner timed out'; return res; }
    if (ra.code !== 0) { res.status = 'runner-failed'; res.reason = `aarch64 runner exit ${ra.code}: ` + (ra.stderr || ra.stdout).slice(-300); return res; }
    const pa = parseLines(ra.stdout);
    if (pa.jitFailed.length) { res.status = 'runner-failed'; res.reason = 'aarch64: ' + pa.jitFailed[0]; return res; }
    res.a64 = pa.per; res.a64skips = pa.skips;
  }
  if (p.refused.length) { res.status = 'refused'; res.constructs = [...new Set(p.refused)].sort(); return res; }
  // wasm
  const out = {};
  try {
    const { mod, meta } = load(wasmPath);
    let listPlaces = [];
    try { listPlaces = JSON.parse(require('fs').readFileSync(wasmPath + '.lists.json', 'utf8')); } catch (e) { /* no lists in this script */ }
    for (const c of cases) {
      const t0 = Date.now();
      out[c] = (o.imported ? runCaseImported(mod, meta, c, o.depth, listPlaces) : runCase(mod, meta, c, {})).replace(/^wasm \S+ /, '');
      // control: CONF_PERTURB=wasm flips one bit of a result, to prove the driver reports a difference on this back end too
      if (process.env.CONF_PERTURB === 'wasm') out[c] = out[c].replace(/RESULT 0x([0-9a-f]+)/, (m0, h) => 'RESULT 0x' + (h.slice(0, -1) + ((parseInt(h.slice(-1), 16) ^ 1).toString(16))));
      if (Date.now() - t0 > o.timeout) break;
    }
  } catch (e) { res.status = 'wasm-error'; res.reason = String(e && e.message || e).slice(0, 400); return res; }
  res.wasm = out;
  return res;
}

// Every backend that should have run must have printed a line for every case; a missing line is a failure, not a skip. The only
// skips are the ones the runner prints itself (SKIP <backend> <reason>), and each one is counted.
function compare(res, counts, ignoreGhash) {
  const diffs = [];
  const ref = (res.native || {}).interp || {};
  const named = { jit: [(res.native || {}).jit, (res.skips || {}).jit], wasm: [res.wasm, undefined] };
  if (res.a64) { named['a64-interp'] = [res.a64.interp, undefined]; named['a64-jit'] = [res.a64.jit, (res.a64skips || {}).jit]; }
  for (const c of res.cases) {
    const base = ref[c];
    if (base === undefined) { diffs.push(`${c}: the interpreter printed no line`); continue; }
    if (counts) counts.interp = (counts.interp || 0) + 1;
    for (const [name, [got, skipped]] of Object.entries(named)) {
      if (res.wasm === null && name === 'wasm') continue;   // refused scripts have no module: only the native backends are compared
      if (skipped !== undefined && !got) { if (counts) counts[name + '-skipped'] = (counts[name + '-skipped'] || 0) + 1; continue; }
      if (!got || got[c] === undefined) { diffs.push(`${c}: ${name} printed no line`); continue; }
      if (got[c] === 'SKIPPED') { if (counts) counts[name + '-skipped'] = (counts[name + '-skipped'] || 0) + 1; continue; }   // below the module's smallest safe call-depth limit
      if (counts) counts[name] = (counts[name] || 0) + 1;
      const strip = (x) => (ignoreGhash ? x.replace(/ GHASH [0-9a-f]+/, '') : x);
      if (strip(got[c]) !== strip(base)) diffs.push(`${c}: interp=[${base}] ${name}=[${got[c]}]`);
    }
  }
  return diffs;
}

function readAllow(p) {
  const m = new Map();
  if (!p || !fs.existsSync(p)) return m;
  for (const line of fs.readFileSync(p, 'utf8').split('\n')) {
    if (!line || line.startsWith('#')) continue;
    const t = line.indexOf('\t');
    m.set(line.slice(0, t), line.slice(t + 1));
  }
  return m;
}

async function main() {
  const o = parseArgs(process.argv);
  if (!o.runner) throw new Error('--runner is required');
  const tmp = o.tmp || tidy.mk('conf-');
  fs.mkdirSync(tmp, { recursive: true });
  let files = [...o.files];
  for (const spec of o.dirs) {
    const [d, pf] = spec.split(':');
    const prefixes = pf ? pf.split(',') : [''];
    for (const f of fs.readdirSync(d).sort()) {
      if (!f.endsWith('.ember')) continue;
      if (prefixes.some((p) => f.startsWith(p))) files.push(path.join(d, f));
    }
  }
  if (files.length === 0) { console.error('conformance: the corpus is empty'); process.exit(1); }
  const allow = readAllow(o.allowlist);
  const results = [];
  let next = 0;
  async function worker(id) {
    while (next < files.length) {
      const i = next++;
      const f = files[i];
      const wasm = path.join(tmp, `w${id}_${path.basename(f)}.wasm`);
      results[i] = await runFile(o, f, wasm);
      try { fs.unlinkSync(wasm); } catch (e) { /* not written */ }
    }
  }
  await Promise.all(Array.from({ length: o.jobs }, (_, k) => worker(k)));

  let compared = 0, failures = 0, mismatches = 0, nativeOnly = 0, gcSkipped = 0;
  const newAllow = [];
  const counts = { frontend: 0, refused: 0, timeout: 0 };   // also the per-backend case counts of the compared scripts
  const byConstruct = {};
  const failLines = [];
  let functions = 0, canonical = 0;
  for (const r of results) {
    const base = path.basename(r.file);
    functions += r.functions || 0;
    for (const c of r.canonical || []) if (++canonical <= 20 && o.maxCanonical !== undefined) failLines.push(`NOTE ${base}: the interpreter does not decode ${c}`);
    if (r.status === 'frontend') {
      counts.frontend++; newAllow.push(`${base}\tfrontend`);
      const al = allow.get(base);
      if (o.allowlist && !o.update && al !== 'frontend') { failures++; failLines.push(`FAIL ${base}: front end rejected it (${r.reason}) and it is not in the allowlist`); }
      continue;
    }
    if (r.status === 'native-skip') {
      gcSkipped++; newAllow.push(`${base}\tnative-skip:${r.reason}`);
      const al = allow.get(base);
      if (o.allowlist && !o.update && al !== `native-skip:${r.reason}`) { failures++; failLines.push(`FAIL ${base}: skipped (${r.reason}) but the allowlist says ${al === undefined ? 'nothing' : al}`); }
      continue;
    }
    if (r.status === 'timeout') { counts.timeout++; failures++; failLines.push(`FAIL ${base}: timed out`); continue; }
    if (r.status === 'runner-failed' || r.status === 'wasm-error') { failures++; failLines.push(`FAIL ${base}: ${r.status}: ${r.reason}`); continue; }
    if (r.status === 'refused') {
      counts.refused++;
      const key = 'refused:' + r.constructs.join(',');
      for (const c of r.constructs) byConstruct[c] = (byConstruct[c] || 0) + 1;
      newAllow.push(`${base}\t${key}`);
      // the native backends must still agree with each other
      const d = compare({ ...r, wasm: null }, null);
      if (d.length) { nativeOnly++; failLines.push(`NOTE ${base}: interpreter and native JIT disagree (wasm refused it, so not a wasm matter): ${d[0]}`); }
      const al = allow.get(base);
      if (o.allowlist && !o.update && al !== key) { failures++; failLines.push(`FAIL ${base}: refused (${r.constructs.join(', ')}) but the allowlist says ${al === undefined ? 'nothing' : al}`); }
      continue;
    }
    // compiled to wasm
    const al = allow.get(base);
    // a script that keeps an address in its globals (a slice inside a global struct is stored absolute): the globals hash holds the
    // host's address on the native backends and the module's on wasm, so it cannot be compared. Result and units still are.
    const addrGlobals = al !== undefined && al.startsWith('compiled:globals-hold-addresses');
    if (addrGlobals) newAllow.push(`${base}\t${al}`);
    else if (o.allowlist && !o.update && al !== undefined) { failures++; failLines.push(`FAIL ${base}: listed in the allowlist (${al}) but it now compiles to wasm`); }
    compared++;
    const d = compare(r, counts, addrGlobals);
    if (d.length) {
      mismatches++; failures++;
      failLines.push(`MISMATCH ${base}:`); for (const x of d.slice(0, 4)) failLines.push('    ' + x);
    }
    for (const n of r.notes) failLines.push(`NOTE ${base}: ${n}`);
  }
  if (o.update && o.allowlist) {
    newAllow.sort();
    fs.writeFileSync(o.allowlist, '# Scripts that backend_conf does not compare on wasm, with the reason (generated by run_conf.cjs --update-allowlist).\n' + newAllow.join('\n') + '\n');
  }
  for (const l of failLines) console.log(l);
  console.log(`backend_conf: ${results.length} scripts, ${compared} compared on every backend, ${counts.refused} refused by the wasm emitter (listed), ${counts.frontend} rejected by the front end (listed), ${gcSkipped} on the GC heap (not run), ${nativeOnly} interp/JIT-only disagreements on refused scripts (noted), ${mismatches} mismatched, ${failures} failure(s); passes=${o.passes}`);
  console.log('cases compared per backend: ' + ['interp', 'jit', 'wasm', 'a64-interp', 'a64-jit'].map((k) => `${k}=${counts[k] || 0}` + (counts[k + '-skipped'] ? ` (+${counts[k + '-skipped']} skipped by the runner)` : '')).join(' '));
  if (Object.keys(byConstruct).length) {
    const top = Object.entries(byConstruct).sort((a, b) => b[1] - a[1]);
    console.log('refusals by construct: ' + top.map(([k, v]) => `${k}=${v}`).join(' '));
  }
  console.log(`the interpreter decodes ${functions - canonical} of ${functions} functions`);
  if (o.maxCanonical !== undefined && (canonical > o.maxCanonical || functions === 0)) { console.log(`FAIL: ${canonical} functions run on its general handlers, several times slower; at most ${o.maxCanonical} may (docs/planning/plan_INTERP_SPEED.md, 2)`); failures++; }
  if (o.floor && compared < o.floor) { console.log(`FAIL: only ${compared} scripts compared, the floor is ${o.floor}`); failures++; }
  if (o.expectMismatch) { process.exit(mismatches > 0 ? 0 : 1); }
  process.exit(failures ? 1 : 0);
}
main().catch((e) => { console.error(e); process.exit(2); });
