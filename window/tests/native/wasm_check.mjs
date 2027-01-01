// wasm_check.mjs - the native tests' vectors, run on the built module: `node wasm_check.mjs ember_window.wasm [WINDOW_DIR]`.
// It is a loader of its own (written for this check; ember_window.mjs of package B is the real one) and needs nothing but Node.
// What it looks at: the imports (exactly those of the plan), the exports, the engine mark (once in the file), then the vectors of
// window/tests/contract (random numbers, good logs with results, hash and picture, the bad logs) and the type table of tests/native/types.txt.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const wasmPath = process.argv[2];
const windowDir = process.argv[3] || path.join(here, '..', '..');
if (!wasmPath) { console.error('usage: node wasm_check.mjs ember_window.wasm [WINDOW_DIR]'); process.exit(2); }
const bytes = fs.readFileSync(wasmPath);
const module = new WebAssembly.Module(bytes);
let checks = 0, fails = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } };

// ---- the shape of the module
const PLAN_IMPORTS = ['ember_window.game_call', 'env.emscripten_notify_memory_growth', 'wasi_snapshot_preview1.environ_get', 'wasi_snapshot_preview1.environ_sizes_get',
  'wasi_snapshot_preview1.fd_close', 'wasi_snapshot_preview1.fd_seek', 'wasi_snapshot_preview1.fd_write'];
const imports = WebAssembly.Module.imports(module).map((i) => i.module + '.' + i.name).sort();
check(JSON.stringify(imports) === JSON.stringify(PLAN_IMPORTS), 'imports are those of the plan, got ' + imports.join(', '));
const EW_API = ['ew_abi_version', 'ew_engine_hash', 'ew_font', 'ew_alloc', 'ew_free', 'ew_start', 'ew_destroy', 'ew_status', 'ew_input', 'ew_step', 'ew_steps', 'ew_units',
  'ew_units_run', 'ew_results', 'ew_finish_reason', 'ew_state_hash', 'ew_diag', 'ew_trace', 'ew_trace_clear', 'ew_log', 'ew_replay', 'ew_reason', 'ew_draw', 'ew_draw_list',
  'ew_draw_cut', 'ew_view', 'ew_sprite', 'ew_sounds', 'ew_sound_filters', 'ew_sound_mix', 'ew_game_places', 'ew_native', 'ew_game', 'ew_game_free', 'ew_game_misfit',
  'ew_start_game', 'ew_replay_game'];
const exports = WebAssembly.Module.exports(module).map((e) => e.name);
for (const n of EW_API) check(exports.includes(n), 'export ' + n);
for (const n of exports) check(EW_API.includes(n) || n === 'memory' || n === '_initialize' || n.startsWith('__'), 'unexpected export ' + n);
const mark = Buffer.from('EMBER-WINDOW-ENGINE-HASH-FOLLOWS');
let marks = 0; for (let at = bytes.indexOf(mark); at >= 0; at = bytes.indexOf(mark, at + 1)) marks++;
check(marks === 1, 'the engine mark stands once in the file, found ' + marks);

// ---- the loader
let inst, err = '';
const u8 = () => new Uint8Array(inst.exports.memory.buffer);
const dv = () => new DataView(inst.exports.memory.buffer);
const env = {
  env: { emscripten_notify_memory_growth() {} }, ember_window: { game_call() { return 2; } },
  wasi_snapshot_preview1: {
    environ_sizes_get(a, b) { dv().setUint32(a, 0, true); dv().setUint32(b, 0, true); return 0; }, environ_get() { return 0; }, fd_close() { return 8; }, fd_seek() { return 8; },
    fd_write(fd, iov, n, out) { let t = 0; for (let i = 0; i < n; i++) { const p = dv().getUint32(iov + i * 8, true), l = dv().getUint32(iov + i * 8 + 4, true); err += Buffer.from(u8().subarray(p, p + l)).toString(); t += l; } dv().setUint32(out, t, true); return 0; },
  },
};
inst = new WebAssembly.Instance(module, env);
const x = inst.exports;
x._initialize();
const put = (b) => { const p = x.ew_alloc(b.length); u8().set(b, p); return p; };
const enc = new TextEncoder(), dec = new TextDecoder();
const hexOf = (a) => Buffer.from(a).toString('hex');
const hashText = (h) => 'ew1:' + BigInt.asUintN(64, h).toString(16).padStart(16, '0');
const results = (r) => { const p = x.ew_results(r); return Array.from({ length: 16 }, (_, i) => dv().getBigInt64(p + 8 * i, true).toString()); };
const diag = (r) => { const q = x.ew_alloc(4); const p = x.ew_diag(r, q); const n = dv().getUint32(q, true); x.ew_free(q); return dec.decode(u8().slice(p, p + n)); };
const readDraw = (r) => { const q = x.ew_alloc(4); const p = x.ew_draw_list(r, q); const n = dv().getUint32(q, true); x.ew_free(q); return hexOf(u8().slice(p, p + n * 4)); };
function start(src, seed, flags = 0) { const s = put(enc.encode(src)); const r = x.ew_start(s, src.length, seed, 0, flags); x.ew_free(s); return r; }
function replay(src, seed, log, flags = 0) {
  const s = put(enc.encode(src)), l = put(log.length ? log : new Uint8Array(1));
  const r = x.ew_replay(s, enc.encode(src).length, seed, 0, l, log.length, flags); x.ew_free(s); x.ew_free(l); return r;
}
function decode(log) {            // one 24-byte EwInput per step
  const out = []; let cur = new Uint8Array(24), at = 100;
  const d = () => new DataView(cur.buffer);
  const varint = () => { let v = 0, m = 1; for (;;) { const b = log[at++]; v += (b & 127) * m; if (b < 128) return v; m *= 128; } };
  const unzig = (v) => (v % 2 ? -(v + 1) / 2 : v / 2);
  while (at < log.length) {
    const op = log[at++];
    if (op & 128) { const n = op === 255 ? 128 + varint() : (op & 127) + 1; for (let i = 0; i < n; i++) out.push(cur.slice()); continue; }
    cur = cur.slice();
    if (op & 1) { const a = unzig(varint()), b = unzig(varint()); d().setInt16(16, d().getInt16(16, true) + a, true); d().setInt16(18, d().getInt16(18, true) + b, true); }
    if (op & 2) { const n = log[at++]; for (let i = 0; i < n; i++) { const k = log[at++]; cur[k >> 3] ^= 1 << (k & 7); } }
    if (op & 4) cur[20] = log[at++];
    if (op & 8) cur[22] = log[at++];
    if (op & 16) cur[21] = log[at++];
    out.push(cur.slice());
  }
  return out;
}

// ---- speed: `node wasm_check.mjs ember_window.wasm WINDOW_DIR --bench game.ember [steps]` prints ms per step and the hash (the native bench prints the same hash)
const bi = process.argv.indexOf('--bench');
if (bi > 0) {
  const src = fs.readFileSync(process.argv[bi + 1], 'utf8'), n = Number(process.argv[bi + 2] || 600);
  const r = start(src, 1);
  if (x.ew_status(r) !== 0) { console.log('does not start: ' + diag(r)); process.exit(1); }
  for (let i = 0; i < 30; i++) x.ew_step(r);
  const t0 = process.hrtime.bigint();
  for (let i = 0; i < n; i++) x.ew_step(r);
  const ms = Number(process.hrtime.bigint() - t0) / 1e6 / n;
  console.log(`${process.argv[bi + 1]}: ${ms.toFixed(4)} ms per step over ${n} steps (status ${x.ew_status(r)}, hash ${hashText(x.ew_state_hash(r))})`);
  process.exit(0);
}

// ---- the vectors of the contract
const source = fs.readFileSync(path.join(windowDir, 'tests/contract/contract_game.ember'), 'utf8');
const lines = fs.readFileSync(path.join(windowDir, 'tests/contract/vectors.txt'), 'utf8').split('\n').filter(Boolean).map((l) => l.split('\t'));
const ABI = x.ew_abi_version();
check(ABI === 2, 'abi version ' + ABI);
let nRandom = 0, nGood = 0, nBad = 0;
for (const l of lines) {
  if (l[0] === 'random') {
    const r = start('@on_step fn t() { result(0, rnd(6)); result(1, rnd(1000)); result(2, rnd(4294967296)); result(3, rnd(1)); result(4, rnd(9007199254740991)); finish(0); }', Number(l[1]));
    x.ew_step(r); const res = results(r); for (let i = 0; i < 5; i++) check(res[i] === l[2 + i], 'random ' + l[1] + ' #' + i + ' ' + res[i] + ' vs ' + l[2 + i]);
    x.ew_destroy(r); nRandom++;
  } else if (l[0] === 'good') {
    const [, name, seed, hex, steps, reason, hash] = l; const log = Buffer.from(hex, 'hex');
    for (const flags of [0, 4 /* EW_ANY_ENGINE */, 1 | 4]) {
      const r = replay(source, Number(seed), log, flags);
      check(x.ew_reason(r) === 0 && x.ew_status(r) === 1, name + ' replay flags ' + flags + ' reason ' + x.ew_reason(r));
      check(String(x.ew_steps(r)) === steps && String(x.ew_finish_reason(r)) === reason, name + ' steps and reason');
      check(hashText(x.ew_state_hash(r)) === hash, name + ' hash ' + hashText(x.ew_state_hash(r)) + ' vs ' + hash);
      check(results(r).join() === l.slice(7, 23).join(), name + ' results');
      if (flags & 1) { const q = x.ew_alloc(4); const p = x.ew_log(r, q); const n = dv().getUint32(q, true); x.ew_free(q); const w = Buffer.from(u8().slice(p, p + n)); const a = Buffer.from(w), b = Buffer.from(log); a.fill(0, 32, 64); b.fill(0, 32, 64); check(a.equals(b), name + ': the log is written again byte for byte'); }
      x.ew_destroy(r);
    }
    const r = start(source, Number(seed), 1); const inp = x.ew_input(r);
    for (const rec of decode(log)) { u8().set(rec, inp); x.ew_step(r); }
    check(hashText(x.ew_state_hash(r)) === hash && x.ew_status(r) === 1, name + ' live hash');
    const pic = lines.find((q) => q[0] === 'picture' && q[1] === name);
    check(x.ew_draw(r, 0, 320, 180) === 0 && readDraw(r) === pic[2], name + ' picture ' + readDraw(r));
    check(hashText(x.ew_state_hash(r)) === hash, name + ' hash after drawing');
    x.ew_destroy(r); nGood++;
  } else if (l[0] === 'bad') {
    const r = replay(source, 12345, l[3] === '-' ? new Uint8Array(0) : Buffer.from(l[3], 'hex'), 4);
    check(x.ew_reason(r) === Number(l[2]), 'bad log "' + l[1] + '": reason ' + x.ew_reason(r) + ', wanted ' + l[2]);
    x.ew_destroy(r); nBad++;
  }
}
check(nRandom === 4 && nGood === 2 && nBad >= 46, 'the vectors were all there');

// ---- the type table: a game per line of types.txt: TAB name TAB seed TAB steps TAB hash TAB source (with \n written as the two letters \n)
const typesFile = path.join(windowDir, 'tests/native/types.txt');
let nTypes = 0;
if (fs.existsSync(typesFile)) {
  for (const l of fs.readFileSync(typesFile, 'utf8').split('\n').filter(Boolean).map((q) => q.split('\t'))) {
    const [name, seed, steps, hash, src] = l; const r = start(src.replace(/\\n/g, '\n'), Number(seed));
    check(x.ew_status(r) === 0, 'types ' + name + ' starts: ' + diag(r));
    for (let i = 0; i < Number(steps); i++) x.ew_step(r);
    check(hashText(x.ew_state_hash(r)) === hash, 'types ' + name + ' hash ' + hashText(x.ew_state_hash(r)) + ' vs ' + hash);
    x.ew_destroy(r); nTypes++;
  }
}
console.log(`${fails ? 'FAIL' : 'PASS'}: ${checks} checks, ${fails} failures (${nRandom} random, ${nGood} good logs, ${nBad} bad logs, ${nTypes} type games)`);
process.exit(fails ? 1 : 0);
