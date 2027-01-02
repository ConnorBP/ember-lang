'use strict';
// cart_wasm_test.cjs <repo root> <module.js> [--quick] [--ticks N] [--drafts DIR]
// Carts compiled to WebAssembly in the browser (docs/planning/plan_WASM_BACKEND.md 12, J1b to J1d): every bundled cart, every
// Market cart and, with --drafts, every draft in DIR is run on two instances of the web module, one on the interpreter and one on
// the compiled back end, with the same seed and the same inputs. After every tick the two must agree on the result code, the
// framebuffer, the display block and light plane, the audio records, the save slots, the log, the diagnostics, the units and the
// trap line. The runs cover
//   - the default limits, then low tick budgets and low call-depth limits (a trap on nearly every tick, resumed each time),
//   - a switch to the compiled back end at a fixed tick, a random back end at every tick, a hot swap, a cold reload, a reset,
//   - the background build (a result that arrives after a hot swap is dropped; a trapped cart is not switched until it resumes),
//   - the fallbacks (the emitter refuses, the browser's compile fails, the link fails): the cart keeps running and says why,
//   - 300 loads in a row leave one compiled cart alive.
// --mutant N (a module built with EMBER_WASM_MUTANTS): asks the module for deliberate fault N in the compiled side; the test is then expected to FAIL.
// Controls: a one-bit change in a snapshot is reported, and a bundled or Market cart that is not on the compiled back end fails.
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const modulePath = path.resolve(process.argv[3] || path.join(root, 'web/console/ember_console.js'));
const quick = process.argv.includes('--quick');
const ticksArg = process.argv.includes('--ticks') ? +process.argv[process.argv.indexOf('--ticks') + 1] : 0;   // a long run: N ticks under the default limits
const mutant = process.argv.includes('--mutant') ? +process.argv[process.argv.indexOf('--mutant') + 1] : 0;
const draftsDir = process.argv.includes('--drafts') ? process.argv[process.argv.indexOf('--drafts') + 1] : null;
const failures = [];
const check = (ok, what) => { if (!ok) { failures.push(what); console.log('  FAIL ' + what); } return ok; };

function carts() {
  const out = [];
  const bd = path.join(root, 'console/carts');
  for (const f of fs.readdirSync(bd).sort()) if (f.endsWith('.ember')) out.push({ name: f.slice(0, -6), src: fs.readFileSync(path.join(bd, f)), kind: 'bundled' });
  const md = path.join(root, 'market/carts');
  if (fs.existsSync(md)) for (const d of fs.readdirSync(md).sort()) {
    const f = path.join(md, d, 'cart.ember');
    if (fs.existsSync(f)) out.push({ name: 'market_' + d, src: fs.readFileSync(f), kind: 'market' });
  }
  // the shader examples and the voxel cart: a cart with @shader functions, whose picture is resolved on the CPU through the cart's own back end
  const ed = path.join(root, 'console/examples');
  for (const d of ['', 'shaders']) if (fs.existsSync(path.join(ed, d))) for (const f of fs.readdirSync(path.join(ed, d)).sort()) if (f.endsWith('.ember')) out.push({ name: 'example_' + (d ? d + '_' : '') + f.slice(0, -6), src: fs.readFileSync(path.join(ed, d, f)), kind: 'example' });
  if (draftsDir && fs.existsSync(draftsDir)) for (const f of fs.readdirSync(draftsDir).sort()) if (f.endsWith('.ember')) out.push({ name: 'draft_' + f.slice(0, -6), src: fs.readFileSync(path.join(draftsDir, f)), kind: 'draft' });
  // what no cart does: a recursive function. The compiled back end refuses a recursive cart (it stays on the interpreter) until a
  // measured stack rule exists; these must run on the interpreter, deep and wide, where the compiled code trapped.
  const wide = Array.from({ length: 64 }, (_, i) => '  let v' + i + ': i64 = n * ' + (i + 3) + ' + frame();\n').join('');
  const sum = Array.from({ length: 64 }, (_, i) => 'v' + i).join(' + ');
  out.push({ name: 'fixture_recurse_fat', kind: 'refused', src: Buffer.from(
    'global hits: i64 = 0;\n' +
    'fn fat(n: i64) -> i64 { let mut a: i64[1024]; a[n & 1023] = n; hits = hits + 1; if (n <= 0) { return a[0]; } return fat(n - 1) + a[n & 1023]; }\n' +
    '@on_tick fn tick() { cls(0); tracen(fat(200)); }\n') });
  out.push({ name: 'fixture_recurse_wide', kind: 'refused', src: Buffer.from(
    'fn wide(n: i64) -> i64 {\n' + wide +
    '  if (n <= 0) { rect(0, 0, 160, 144); return text("bottom"); }\n  let r: i64 = wide(n - 1);\n  let acc: i64 = ' + sum + ';\n  return r + (acc & 255);\n}\n' +
    '@on_tick fn tick() { cls(0); tracen(wide(250)); }\n') });
  out.push({ name: 'fixture_recursion', kind: 'refused', src: Buffer.from(
    'global seen: i64 = 0;\n' +
    'fn dive(n: i64) -> i64 { if (n <= 0) { return 0; } return 1 + dive(n - 1); }\n' +
    '@on_tick\nfn tick() { cls(1); let n: i64 = 2 + (frame() % 11); seen = dive(n); color(7); cursor(4, 4); num(seen); pset(seen, 40, 9); }\n') });
  // names the console later made natives (stick, palette, ...): a cart's own function of that name must win, in the global scope and in a
  // namespace (NativeSig::weak), and the native stays reachable next to it; the number on the screen says which function ran
  out.push({ name: 'fixture_palette_clash', kind: 'fixture', src: fs.readFileSync(path.join(root, 'console/tests/fixtures/palette_clash.ember')) });
  // a text of the source inside a structure, an enum's value or a list, written into by a function: every tick sees the text as in the source (the interpreter gives a fresh copy)
  out.push({ name: 'fixture_text_literals_kept', kind: 'fixture', src: fs.readFileSync(path.join(root, 'console/tests/fixtures/text_literals_kept.ember')) });
  out.push({ name: 'fixture_ns_next_to_native', kind: 'fixture', src: Buffer.from(
    'namespace Foo {\n fn stick(a: i64, b: i64) -> i64 { return 77; }\n fn palette(a: i64) -> i64 { return 5; }\n}\nglobal g: i64 = 0;\n' +
    '@on_tick fn tick() { g = Foo::stick(0, 0) * 1000 + Foo::palette(1) + stick(0, 0) + palette("default"); cls(0); color(7); cursor(4, 4); num(g); palette_set(3, 0x112233 + (frame() & 255)); pset(g & 127, 30, 5); }\n') });
  out.push({ name: 'fixture_ns_bare_calls', kind: 'fixture', src: Buffer.from(
    'namespace Foo {\n fn stick(a: i64, b: i64) -> i64 { return 7; }\n fn palette(a: i64) -> i64 { return 50; }\n fn palette_fade(a: i64) -> i64 { return 300; }\n' +
    ' fn palette_set(a: i64) -> i64 { return 2000; }\n fn palette_ui(a: i64, b: i64, c: i64) -> i64 { return 10000; }\n' +
    ' fn use() -> i64 { return stick(0, 0) + palette(1) + palette_fade(1) + palette_set(1) + palette_ui(1, 2, 3); }\n}\n' +
    'global g: i64 = 0;\nglobal o: i64 = 0;\n' +
    '@on_tick fn tick() { g = Foo::use(); o = stick(0, 0) * 100 + palette_ui(5) * 10 + palette("default"); cls(0); color(7); cursor(4, 4); num(g); cursor(4, 20); num(o); }\n') });
  return out.filter((c) => c.kind === 'refused').concat(out.filter((c) => c.kind !== 'refused'));   // the last cart run is a compiled one (the stack check below reads it)
}

const md5 = (b) => crypto.createHash('md5').update(b).digest('hex').slice(0, 12);
const mask = (i) => (i % 120 < 3 ? 64 : 0) | (i % 97 < 40 ? 2 : 0) | (i % 53 < 8 ? 16 : 0) | (i % 211 < 20 ? 1 : 0) | (i % 71 < 9 ? 4 : 0) | (i % 43 < 6 ? 32 : 0);
const axes = (i) => [((i * 7) % 255) - 127, ((i * 13) % 255) - 127, 0, (i % 40) < 20 ? 90 : -90];
function rng(seed) { let s = seed >>> 0; return () => { s = (s + 0x6D2B79F5) >>> 0; let t = s; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }

// Everything the page could see after a call, as one string of per-field digests (so a difference names the field).
function snap(M, rc) {
  const fb = M._ec_framebuffer(), disp = M._ec_display();
  const d = M.HEAPU8.subarray(disp, disp + 16);
  const lp = d[2] ? md5(M.HEAPU8.subarray(M._ec_light_plane(), M._ec_light_plane() + 23040)) : '-';
  const n = M._ec_audio_count(), ap = M._ec_audio_ptr() >> 2;
  const sv = M._ec_saves() >> 2;
  const stats = [];
  for (const k of [0, 1, 2, 4, 5, 6, 7, 8, 9, 11, 12, 13, 14, 15, 17]) stats.push(M._ec_stat(k));
  // what a GPU host reads of the `shade` calls of this tick: each call's rectangle, camera, light, palette, uniform words and picture
  // snapshots, and the live bytes of every u8 array a shader reads (the globals the cart holds now)
  let gpu = '-';
  if (typeof M._ec_shade_count === 'function' && M._ec_shade_count() > 0) {
    const parts = [];
    for (let i = 0; i < M._ec_shade_count(); i++) {
      const info = []; for (let w = 0; w <= 13; w++) info.push(M._ec_shade_info(i, w));
      const up = M._ec_shade_uniforms(i), un = info[13];
      const sf = M._ec_shade_snap_fb(i), sl = M._ec_shade_snap_lp(i);
      parts.push(info.join(',') + ':' + (un ? md5(Buffer.from(M.HEAPU8.buffer, M.HEAPU8.byteOffset + up, un * 4)) : '-') + ':' + (sf ? md5(M.HEAPU8.subarray(sf, sf + 23040)) : '-') + ':' + (sl ? md5(M.HEAPU8.subarray(sl, sl + 23040)) : '-'));
    }
    for (let k = 0; k < M._ec_shader_count(); k++) for (let a = 0; a < M._ec_shader_array_count(k); a++) {
      const d = M._ec_shader_array_data(k, a); parts.push('a' + k + '.' + a + ':' + (d ? md5(M.HEAPU8.subarray(d, d + M._ec_shader_array_len(k, a))) : '-'));
    }
    gpu = md5(Buffer.from(parts.join('|')));
  }
  return {
    gpu, rc, fb: md5(M.HEAPU8.subarray(fb, fb + 23040)), disp: md5(d), lp,
    audio: n + ':' + M._ec_audio_music() + ':' + md5(Buffer.from(M.HEAP32.buffer, M.HEAP32.byteOffset + ap * 4, n * 5 * 4)),
    saves: md5(Buffer.from(M.HEAP32.buffer, M.HEAP32.byteOffset + sv * 4, M._ec_save_count() * 4)) + ':' + M._ec_saves_dirty(),
    log: md5(Buffer.from(M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()))),
    diag: md5(Buffer.from(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()))),
    stats: stats.join(','),
  };
}
function diff(a, b) {
  if (!a || !b) return a === b ? null : 'missing';
  const bad = [];
  for (const k of Object.keys(a)) if (a[k] !== b[k]) bad.push(k + ' ' + a[k] + ' vs ' + b[k]);
  return bad.length ? bad.join('; ') : null;
}
const stringsOf = (M) => ({ diag: M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()), log: M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()) });

function clearSaves(M) { const sv = M._ec_saves() >> 2; M.HEAP32.fill(0, sv, sv + M._ec_save_count()); }
function load(M, src, flags) {
  const b = Buffer.isBuffer(src) ? src : Buffer.from(src);
  M.HEAPU8.set(b, M._ec_src_buffer(b.length));
  return M._ec_load(b.length, flags);
}
function fresh(M, backend, lim) {
  M._ec_set_backend(backend);
  M._ec_set_seed(1);
  clearSaves(M);
  M._ec_set_limits(lim.tick, lim.setup, lim.depth);
}
const backendOf = (M) => M._ec_stat(16);
const why = (M) => M.UTF8ToString(M._ec_backend_reason());

// Runs `ticks` ticks of `cart` on M and returns the per-tick snapshots. `hook(i)` runs before tick i.
function run(M, ticks, hook, start, afterResume) {
  const out = [];
  const s0 = start || 0;
  for (let i = 0; i < ticks; i++) {
    if (hook) hook(i);
    const a = axes(s0 + i);
    const rc = M._ec_tick_ex(mask(s0 + i), a[0], a[1], a[2], a[3]);
    out.push(snap(M, rc));
    if (rc === 1) {
      out.push({ resume: M._ec_resume() });
      if (afterResume) afterResume();
      out.push(snap(M, 'r'));
    }
  }
  return out;
}
function compareRuns(label, ra, rb, quiet) {
  let ok = true;
  if (quiet) {
    for (let i = 0; i < ra.length && i < rb.length; i++) if (ra[i].resume === undefined ? diff(ra[i], rb[i]) : ra[i].resume !== rb[i].resume) return false;
    return ra.length === rb.length;
  }
  if (ra.length !== rb.length) { check(false, label + ': ' + ra.length + ' records against ' + rb.length); return false; }
  for (let i = 0; i < ra.length; i++) {
    const d = ra[i].resume !== undefined ? (ra[i].resume === rb[i].resume ? null : 'resume ' + ra[i].resume + ' vs ' + rb[i].resume) : diff(ra[i], rb[i]);
    if (d) { check(false, label + ': record ' + i + ' differs: ' + d); ok = false; break; }
  }
  return ok;
}

// the five showcase games and room_404 shade the whole screen on the CPU every tick (23,040 pixels): 150 ticks at the default limit, 40 at the others
const SHADER_HEAVY = new Set(['wyrm_grid', 'lantern_cross', 'kiln_stack', 'drift_rock', 'prism_break', 'room_404']);
const LIMITS = {
  default: { tick: 2000000, setup: 10000000, depth: 256 },   // ember_console.hpp: kDefaultTickBudget, kDefaultSetupBudget, kDefaultMaxDepth
  b60k: { tick: 60000, setup: 10000000, depth: 256 },
  b20k: { tick: 20000, setup: 10000000, depth: 256 },
  b7001: { tick: 7001, setup: 10000000, depth: 256 },
  b1500: { tick: 1500, setup: 10000000, depth: 256 },
  d6: { tick: 2000000, setup: 10000000, depth: 6 },
  d3: { tick: 2000000, setup: 10000000, depth: 3 },
};

(async () => {
  const make = require(modulePath);
  const A = await make(), B = await make();
  if (mutant) B.ecwMutant = mutant;
  const all = carts().filter((c) => !process.env.CART_ONLY || new RegExp(process.env.CART_ONLY).test(c.name));   // CART_ONLY=regex: a development filter (the gate sets nothing)
  console.log('cart_wasm_test: ' + all.length + ' carts' + (quick ? ' (quick)' : '') + ', module ' + path.basename(modulePath));
  if (typeof B._ec_wasm_step !== 'function') { console.log('cart_wasm_test: SKIP (this module has no compiled back end)'); process.exit(0); }
  const nTicks = ticksArg || (quick ? 60 : 400), nLow = quick ? 40 : 200;
  const stats = { compiled: 0, refused: 0, runs: 0, traps: 0, emitMs: 0, compileMs: 0, bytes: 0 };

  // ---- 1. every cart under every limit --------------------------------------------------------------------------------------
  for (const c of all) {
    const t0 = Date.now();
    let base = null;
    for (const [lname, lim] of Object.entries(LIMITS)) {
      if (quick && !['default', 'b1500', 'd3'].includes(lname)) continue;
      if (c.kind === 'example' && lname !== 'default') continue;   // a shader cart resolves 23,040 pixels a tick on the CPU: one limit, few ticks
      if (SHADER_HEAVY.has(c.name) && !['default', 'b1500', 'd3'].includes(lname)) continue;   // the showcase games: the CPU shader costs 20 to 50 ms a tick, so three limits
      const n = c.kind === 'example' ? (quick ? 6 : 24) : SHADER_HEAVY.has(c.name) ? (lname === 'default' ? Math.min(nTicks, 150) : 40) : lname === 'default' ? nTicks : nLow;
      fresh(A, 1, lim); const rcA = load(A, c.src, 1); const ra = run(A, n);
      fresh(B, 0, lim); const rcB = load(B, c.src, 1); const st = B._ec_wasm_step(-1); const rb = run(B, n, null, 0, () => { B._ec_wasm_step(-1); });
      if (lname === 'default') {
        if (st !== 2) {
          const msg = c.name + ': not compiled (state ' + st + '): ' + why(B);
          if (c.kind === 'draft') console.log('  note ' + msg); else if (c.kind === 'refused') check(/recurs/i.test(why(B)), c.name + ': refused for another reason: ' + why(B)); else check(false, msg);
          stats.refused++;
        } else { if (c.kind === 'refused') check(false, c.name + ': a recursive cart was compiled'); stats.compiled++; stats.emitMs += B._ec_wasm_stat(2) / 1000; stats.compileMs += B._ec_wasm_stat(3) / 1000; stats.bytes += B._ec_wasm_stat(1); }
      }
      if (st === 2) check(backendOf(B) === 3, c.name + '/' + lname + ': stat(16) is ' + backendOf(B) + ', not 3');
      check(rcA === rcB, c.name + '/' + lname + ': load rc ' + rcA + ' vs ' + rcB);
      compareRuns(c.name + '/' + lname, ra, rb);
      stats.runs++; stats.traps += ra.filter((r) => r.rc === 1).length;
      if (lname === 'default') base = ra;
    }
    if (c.kind === 'example' && c.src.includes('@shader') && typeof A._ec_shade_host === 'function') {   // the GPU host's view: the cart draws no shader pixels itself, the calls are handed over
      const nG = quick ? 40 : 160;
      A._ec_shade_host(1); B._ec_shade_host(1);
      fresh(A, 1, LIMITS.default); load(A, c.src, 1); const ga = run(A, nG);
      fresh(B, 0, LIMITS.default); load(B, c.src, 1); B._ec_wasm_step(-1); const gb = run(B, nG, null, 0, () => { B._ec_wasm_step(-1); });
      A._ec_shade_host(0); B._ec_shade_host(0);
      check(ga.some((r) => r.gpu && r.gpu !== '-'), c.name + ': the cart made no shade calls: the GPU view tests nothing');
      check(backendOf(B) === 3, c.name + '/gpu: not on WebAssembly');
      compareRuns(c.name + '/gpu', ga, gb);
    }
    console.log('  ' + c.name.padEnd(24) + (B._ec_wasm_stat(0) === 3 ? 'compiled' : 'interpreter') + '  ' + (Date.now() - t0) + ' ms');
  }
  check(stats.compiled >= all.filter((c) => c.kind !== 'draft' && c.kind !== 'refused').length, 'only ' + stats.compiled + ' carts compiled');
  check(stats.traps > 0, 'the low-limit runs trapped nowhere: they test nothing');
  {   // the shadow stack and the call-depth counter are put back after a trap (nothing else would notice a slow leak in 1 MiB of stack)
    const live = Object.values(B.ecw || {}).filter((e) => e && e.inst);
    check(live.length === 1 && live[0].sp.value === live[0].sp0 && live[0].depth.value === 0, 'ember_sp and ember_depth are back at their start after the traps');
  }
  console.log('ok limits: ' + stats.runs + ' runs, ' + stats.traps + ' trapped ticks resumed, ' + stats.compiled + ' compiled (' + stats.refused + ' refused), emit ' + stats.emitMs.toFixed(0) + ' ms, browser compile ' + stats.compileMs.toFixed(0) + ' ms, ' + (stats.bytes >> 10) + ' KiB of modules');

  // ---- 2. switching ---------------------------------------------------------------------------------------------------------
  const sw = all.filter((c) => c.kind === 'bundled' && ['ridge_run', 'mosskeep', 'steamworks', 'homefire', 'cinder_run', 'sunward', 'hello'].includes(c.name));
  const lim0 = LIMITS.default;
  for (const c of sw) {
    const n = quick ? 120 : 600;
    fresh(A, 1, lim0); load(A, c.src, 1); const ra = run(A, n);
    // a switch at tick 300 (60 when quick)
    const at = quick ? 60 : 300;
    fresh(B, 1, lim0); load(B, c.src, 1);
    let rb = run(B, at);
    check(backendOf(B) === 0, c.name + ': on the interpreter before the switch');
    B._ec_set_backend(0); check(B._ec_wasm_step(-1) === 2, c.name + ': the switch built');
    rb = rb.concat(run(B, n - at, (i) => { if (i === 0) check(backendOf(B) === 3, c.name + ': compiled after the switch'); }, at));
    compareRuns(c.name + '/switch@' + at, ra, rb);
    // a random back end at every tick
    fresh(B, 0, lim0); load(B, c.src, 1); B._ec_wasm_step(-1);
    const rnd = rng(12345 + c.name.length); const used = [0, 0];
    rb = run(B, n, () => { const w = rnd() < 0.5 ? 0 : 1; used[w]++; B._ec_set_backend(w); });
    compareRuns(c.name + '/random', ra, rb);
    check(used[0] > n / 4 && used[1] > n / 4, c.name + ': the random switch used both back ends (' + used + ')');
    // a hot swap: the same program with a comment added, globals kept; the new module starts on the interpreter
    const src2 = Buffer.concat([Buffer.from(c.src), Buffer.from('\n// hot swap\n')]);
    const half = quick ? 40 : 150;
    fresh(A, 1, lim0); load(A, c.src, 1);
    let ha = run(A, half); const hrA = load(A, src2, 0); ha = ha.concat([{ resume: hrA }]).concat(run(A, half));
    fresh(B, 0, lim0); load(B, c.src, 1); B._ec_wasm_step(-1);
    let hb = run(B, half); const hrB = load(B, src2, 0);
    check(backendOf(B) === 0, c.name + ': a hot swap starts on the interpreter');
    hb = hb.concat([{ resume: hrB }]);
    hb = hb.concat(run(B, half, (i) => { if (i === 5) { check(B._ec_wasm_step(-1) === 2, c.name + ': rebuilt after the hot swap'); } }));
    compareRuns(c.name + '/hotswap', ha, hb);
    // a reset with the compiled module in use, then a cold reload
    fresh(A, 1, lim0); load(A, c.src, 1); let xa = run(A, half); A._ec_reset(); xa = xa.concat(run(A, half)); load(A, c.src, 1); xa = xa.concat(run(A, half));
    fresh(B, 0, lim0); load(B, c.src, 1); B._ec_wasm_step(-1); let xb = run(B, half); B._ec_reset();
    check(backendOf(B) === 3, c.name + ': a reset keeps the compiled module');
    xb = xb.concat(run(B, half)); load(B, c.src, 1); B._ec_wasm_step(-1); xb = xb.concat(run(B, half));
    compareRuns(c.name + '/reset+reload', xa, xb);
  }
  console.log('ok switching: fixed tick, random every tick, hot swap, reset, reload on ' + sw.length + ' carts');

  // ---- 3. a trapped cart is not switched until it resumes -------------------------------------------------------------------
  {
    const c = all.find((x) => x.name === 'ridge_run');
    fresh(B, 1, LIMITS.b1500); load(B, c.src, 1);
    check(B._ec_tick(0) === 1, 'ridge_run traps on a budget of 1500');
    B._ec_set_backend(0);
    check(B._ec_wasm_step(-1) === 1 && backendOf(B) === 0, 'a trapped cart is not switched');
    B._ec_resume(); check(B._ec_wasm_step(-1) === 2 && backendOf(B) === 3, 'it is switched after the resume');
    console.log('ok a trapped cart waits for its resume');
  }

  // ---- 4. the background build: ticks and slices interleaved, with a yield between ------------------------------------------
  {
    const c = all.find((x) => x.name === 'mosskeep');
    const n = 400;
    fresh(A, 1, lim0); load(A, c.src, 1); const ra = run(A, n);
    fresh(B, 0, lim0); load(B, c.src, 1);
    const rb = []; let steps = 0, switched = -1;
    for (let i = 0; i < n; i++) {
      const a = axes(i); const rc = B._ec_tick_ex(mask(i), a[0], a[1], a[2], a[3]); rb.push(snap(B, rc));
      if (rc === 1) { rb.push({ resume: B._ec_resume() }); rb.push(snap(B, 'r')); }
      const st = B._ec_wasm_step(2); steps++;
      if (st === 2 && switched < 0) switched = i;
      await new Promise((r) => setImmediate(r));
    }
    compareRuns('mosskeep/background', ra, rb);
    check(switched >= 30 && switched < n - 5, 'the background build did not finish in time (tick ' + switched + ')');
    check(backendOf(B) === 3, 'the background build ended compiled');
    console.log('ok background build: switched at tick ' + switched + ' of ' + n + ', ' + steps + ' slices');

    // a result that arrives after a hot swap is dropped
    fresh(B, 0, lim0); load(B, c.src, 1);
    for (let i = 0; i < 40; i++) B._ec_tick(0);
    for (let i = 0; i < 1000 && B._ec_wasm_stat(1) === 0; i++) B._ec_wasm_step(50);   // emits, in as many slices as it takes, and hands the module to the browser's compiler
    check(B._ec_wasm_stat(7) === 1, 'one compiled cart is alive while the compile runs');
    load(B, c.src, 0);                                    // a hot swap before the result arrives
    check(B._ec_wasm_stat(7) === 0, 'the swap freed the old build');
    await new Promise((r) => setTimeout(r, 120));
    check(Object.keys(B.ecw || {}).length === 0, 'a late result left a build behind');
    check(B._ec_wasm_step(1) <= 1 && backendOf(B) === 0, 'the new module starts again on the interpreter');
    console.log('ok a late result is dropped');
  }

  // ---- 4b. the module is made in slices: cut anywhere, it ends the same; a hot swap in the middle takes the half-made one away ----------------------------------
  for (const name of ['cairnlight', 'mosskeep', 'hello']) {
    const c = all.find((x) => x.name === name); if (!c) continue;
    const n = 90;
    fresh(A, 1, lim0); load(A, c.src, 1); const ra = run(A, n);
    const inUse = async () => { for (let i = 0; i < 6000 && B._ec_wasm_step(-1) !== 2; i++) await new Promise((r) => setTimeout(r, 5)); };   // the browser's compiler has it meanwhile
    const settle = () => { fresh(B, 0, lim0); load(B, c.src, 1); return run(B, 32); };
    let rb = settle(), slices = 0, half = false;
    for (; slices < 100000 && B._ec_wasm_stat(1) === 0; slices++) { const st = B._ec_wasm_step(0); half = half || (st === 1 && B._ec_wasm_stat(0) === 1 && B._ec_wasm_stat(1) === 0); }
    check(half || name === 'hello', name + ': a slice that is not the last leaves the module half made, and the meter says so');
    check(slices >= (name === 'cairnlight' ? 10 : 1), name + ': made in ' + slices + ' slices');
    const st = B._ec_wasm_step(-1);
    check(st === 1 || st === 2, name + ': and goes on to the end (' + st + ')');
    await inUse();
    check(backendOf(B) === 3, name + ': made in slices, it is in use');
    rb = rb.concat(run(B, n - 32, null, 32)); compareRuns(name + '/in slices', ra, rb);
    rb = settle(); B._ec_wasm_step(0); B._ec_wasm_step(0);
    check(B._ec_wasm_stat(7) === 1, name + ': one is being made');
    fresh(B, 0, lim0); load(B, c.src, 1);
    check(B._ec_wasm_stat(7) === 0 && B._ec_wasm_stat(0) === 0, name + ': a game loaded in the middle takes it away');
    compareRuns(name + '/after a cut', ra, run(B, n));
    fresh(B, 0, lim0); load(B, c.src, 1); rb = run(B, 32); B._ec_wasm_step(0); B._ec_wasm_step(-1); await inUse();
    check(backendOf(B) === 3, name + ': begun in slices and finished at once');
    rb = rb.concat(run(B, n - 32, null, 32)); compareRuns(name + '/begun in slices', ra, rb);
  }
  console.log('ok made in slices');

  // ---- 5. fallbacks ---------------------------------------------------------------------------------------------------------
  {
    const c = all.find((x) => x.name === 'hello');
    const n = 60;
    fresh(A, 1, lim0); load(A, c.src, 1); const ra = run(A, n);
    const tryCart = 'global g: i64 = 0;\n@on_tick fn tick() { try { throw 7; } catch (e) { g = e; } pset(g, 3, 5); }\n';
    const cases = [
      ['the emitter refuses', () => { }, Buffer.from(tryCart), /refus/i],
      ['the browser cannot compile', () => { WebAssembly.__c = WebAssembly.Module; WebAssembly.Module = function () { throw new Error('injected compile failure'); }; }, c.src, /compile/i],
      ['the link fails', () => { WebAssembly.__i = WebAssembly.Instance; WebAssembly.Instance = function () { throw new Error('injected link failure'); }; }, c.src, /link/i],
    ];
    for (const [label, arm, src, re] of cases) {
      fresh(B, 0, lim0);
      arm();
      try {
        load(B, src, 1);
        const st = B._ec_wasm_step(-1);
        check(st === 3, label + ': the step reports a refusal (' + st + ')');
        check(re.test(why(B)), label + ': the reason says why: "' + why(B) + '"');
        check(backendOf(B) === 0, label + ': the cart stays on the interpreter');
        if (src === c.src) compareRuns('fallback/' + label, ra, run(B, n));
        else for (let i = 0; i < 10; i++) B._ec_tick(0);
      } finally {
        if (WebAssembly.__c) { WebAssembly.Module = WebAssembly.__c; delete WebAssembly.__c; }
        if (WebAssembly.__i) { WebAssembly.Instance = WebAssembly.__i; delete WebAssembly.__i; }
      }
    }
    console.log('ok fallbacks: the emitter, the compile and the link');
  }

  // ---- 6. 300 loads leave one compiled cart ---------------------------------------------------------------------------------
  {
    const c = all.find((x) => x.name === 'hello');
    fresh(B, 0, lim0);
    const mem0 = B.HEAPU8.length;
    for (let i = 0; i < 300; i++) { load(B, c.src, 1); B._ec_wasm_step(-1); B._ec_tick(0); }
    check(B._ec_wasm_stat(7) === 1, 'live compiled carts after 300 loads: ' + B._ec_wasm_stat(7));
    check(Object.keys(B.ecw || {}).length === 1, 'builds in the page glue after 300 loads: ' + Object.keys(B.ecw || {}).length);
    check(B.HEAPU8.length - mem0 <= (8 << 20), 'memory grew by ' + ((B.HEAPU8.length - mem0) >> 10) + ' KiB over 300 loads');
    console.log('ok 300 loads: one live compiled cart, memory +' + ((B.HEAPU8.length - mem0) >> 10) + ' KiB');
  }

  // ---- 7. controls ----------------------------------------------------------------------------------------------------------
  {
    const c = all.find((x) => x.name === 'hello');
    fresh(A, 1, lim0); load(A, c.src, 1); const r1 = run(A, 5);
    const r2 = JSON.parse(JSON.stringify(r1));
    check(diff(r1[2], r2[2]) === null, 'control: equal snapshots compare equal');
    r2[2].fb = r2[2].fb.slice(0, -1) + (r2[2].fb.endsWith('0') ? '1' : '0');   // one digit of the framebuffer digest
    check(diff(r1[2], r2[2]) !== null, 'control: a changed snapshot is reported');
    const mis = JSON.parse(JSON.stringify(r1)); mis[3].saves = 'x';
    check(compareRuns('control', r1, mis, true) === false, 'control: compareRuns reports a mismatch');
    check(compareRuns('control', r1, JSON.parse(JSON.stringify(r1)), true) === true, 'control: compareRuns accepts equal runs');
    fresh(B, 1, lim0); load(B, c.src, 1);
    check(backendOf(B) !== 3, 'control: a module asked for the interpreter is not on the compiled back end');
    console.log('ok controls');
  }

  if (failures.length) { console.log('cart_wasm_test: FAIL (' + failures.length + ')'); process.exit(1); }
  console.log('cart_wasm_test: PASS');
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
