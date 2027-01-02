#!/usr/bin/env node
// console_abi_test.cjs <module.js> <REPO> [--golden PATH]
// Node ABI test of the shipped Ember Pocket module (docs/planning/plan_RETRO_CONSOLE.md 5.3).
// It loads the module exactly the way app.js does (`const M = await factory()`, only the pinned 2.15 calling
// pattern, views re-derived after every call) and works for both ember_console.js (wasm EH) and
// ember_console_js.js (wasm2js). Cart mode (this deviates from plan 2.21, which also had a frozen mode): the
// golden file is required; with it absent the test fails and asks for the native console_headless_test
// --write-golden. The embedded live carts gate. HOMEFIRE (the third cart) gates only when the golden has
// `homefire` lines (plan_CART2_LIFESIM 2.7); until then its checks print `LIVE (info): homefire: ...` and
// never fail.
// This test never writes a golden.
'use strict';
const fs = require('fs');
const path = require('path');
const CT = require('./cart_text.cjs');

const args = process.argv.slice(2);
if (args.length < 2) {
  console.error('usage: console_abi_test.cjs <module.js> <REPO> [--golden PATH]');
  process.exit(2);
}
const modulePath = path.resolve(args[0]);
const repo = path.resolve(args[1]);
let goldenPath = path.join(repo, 'console', 'tests', 'golden.txt');
for (let i = 2; i < args.length; i++) {
  if (args[i] === '--golden' && i + 1 < args.length) goldenPath = path.resolve(args[++i]);
  else { console.error('unknown argument ' + args[i]); process.exit(2); }
}

let failures = 0;
let infoMode = false;
let checks = 0;
function check(ok, what) {
  checks++;
  if (ok) return;
  if (infoMode) { console.log('LIVE (info): ' + what); return; }
  console.log('FAIL ' + what);
  failures++;
}

// ---- pinned helpers (2.14, 2.15) ----
function parseDiag(text) {
  const out = [];
  for (const row of text.split('\n')) {
    if (!row) continue;
    const a = row.split('\t');
    out.push({ kind: a[0], line: (+a[1]) || 0, col: (+a[2]) || 0, msg: a.slice(3).join(' ') });
  }
  return out;
}
const ERROR_KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal']);
const enc = new TextEncoder();

// ---- pinned scripted inputs (2.20) ----
function stdScript() {
  const m = new Array(3601).fill(0);
  const set = (from, mask) => { for (let t = from; t <= 3600; t++) m[t] = mask; };
  set(30, 64); set(31, 0);
  for (let t = 100; t <= 1450; t += 50) { set(t, 16); set(t + 12, 0); }
  set(2400, 16); set(2412, 0);
  for (let t = 2450; t <= 3550; t += 50) { set(t, 16); set(t + 12, 0); }
  return m;
}
function helloScript() {
  const m = new Array(121).fill(0);
  const set = (from, mask) => { for (let t = from; t <= 120; t++) m[t] = mask; };
  set(10, 2); set(40, 0); set(50, 16); set(51, 0); set(60, 32); set(61, 0);
  return m;
}

// ---- HOMEFIRE helpers (plan_CART2_LIFESIM 2.6, 2.9, 2.11) ----
// The block between the BEGIN and END markers behaves exactly like the helpers of console_headless_test.cpp
// (home_script, checksum, decode_save, patch_pinned); the cross-language probe of the H2 work compares them.
// BEGIN homefire helpers
function homeScript() {   // mask for ticks 1..3600 (2.6: 1-tick taps followed by a release tick)
  const m = new Array(3601).fill(0);
  const taps = [[30, 64], [90, 16], [100, 16], [400, 16], [430, 16], [460, 16], [490, 16], [520, 16], [550, 16],
    [580, 16], [640, 32], [700, 128], [720, 32], [740, 16], [760, 16], [780, 8], [800, 8], [820, 16], [840, 128]];
  for (const [t, mask] of taps) { m[t] = mask; m[t + 1] = 0; }
  return m;
}
// 2.9: checksum of slots 0..37 (a missing slot counts as 0).
function checksum(w) {
  let c = 0;
  for (let i = 0; i < 38; i++) c = (c * 31 + (i < w.length ? w[i] : 0)) & 0x7fffffff;
  return c;
}
// 2.9 decode of the raw words, without the load-time validation (no item is dropped); items in array order, no gaps.
function decodeSave(w) {
  const W = (i) => (i < w.length ? w[i] : 0);
  const v = {
    valid: W(0) === 1212547072 + 1 && W(63) === checksum(w),
    day: W(1) & 0xffff, hour: (W(1) >> 16) & 31, goals: (W(1) >> 21) & 7, tut: (W(1) >> 24) & 15,
    beads: W(2), xp: W(3),
    house: W(4) & 3, floorStyle: (W(4) >> 2) & 3, wallStyle: (W(4) >> 4) & 3, coal: (W(4) >> 6) & 1, berries: (W(4) >> 7) & 7,
    need: [(W(5) & 1023) * 10, ((W(5) >> 10) & 1023) * 10, ((W(5) >> 20) & 1023) * 10, (W(6) & 1023) * 10, ((W(6) >> 10) & 1023) * 10],
    obN: 0, obK: [], obX: [], obY: [], obR: [], wallN: 0, wallK: [], wallS: [],
  };
  for (let i = 0; i < 12; i++) {   // item i sits in slot 8 + i % 6, bits 9 * (i / 6) and up (two 9-bit halves)
    const s = (W(8 + (i % 6)) >> (9 * Math.floor(i / 6))) & 511;
    if ((s & 15) === 0) continue;
    v.wallK.push(s & 15); v.wallS.push((s >> 4) & 31); v.wallN++;
  }
  for (let i = 0; i < 24; i++) {
    const s = W(14 + i);
    if ((s & 63) === 0) continue;
    v.obK.push((s & 63) - 1); v.obX.push((s >> 6) & 15); v.obY.push((s >> 10) & 15); v.obR.push((s >> 14) & 1); v.obN++;
  }
  return v;
}
// 2.11: replaces the pinned line `fromLine` with `toLine`. It must occur exactly once, at a line start, alone on its
// line (followed by LF, CR LF or the end of the text). Returns null otherwise.
function patchPinned(src, fromLine, toLine) {
  const at = src.indexOf(fromLine);
  if (at < 0 || src.indexOf(fromLine, at + 1) >= 0) return null;
  if (at !== 0 && src[at - 1] !== '\n') return null;
  const end = at + fromLine.length;
  const alone = end === src.length || src[end] === '\n' || (src[end] === '\r' && end + 1 < src.length && src[end + 1] === '\n');
  if (!alone) return null;
  return src.slice(0, at) + toLine + src.slice(end);
}
// END homefire helpers

function fnv1a(bytes) {
  let h = 2166136261 >>> 0;
  for (let i = 0; i < bytes.length; i++) { h ^= bytes[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}
const hex8 = (v) => (v >>> 0).toString(16).padStart(8, '0');

function readGolden() {
  if (!fs.existsSync(goldenPath)) return null;
  const g = {};
  for (const row of fs.readFileSync(goldenPath, 'utf8').split(/\r?\n/)) {
    if (!row || row[0] === '#') continue;
    const m = /^(\S+) seed=(\d+) input=(\S+) tick=(\d+) fnv=([0-9a-f]{8})$/.exec(row);
    if (!m) return { error: 'cannot parse golden row: ' + row };
    g[m[1] + '@' + m[4]] = m[5];
  }
  return g;
}

function nonAsciiCount(file) {
  const b = fs.readFileSync(file);
  let bad = 0;
  for (let i = 0; i < b.length; i++) {
    const c = b[i];
    if (c === 9 || c === 10 || c === 13 || (c >= 0x20 && c <= 0x7e)) continue;
    bad++;
  }
  return bad;
}

// 2.9 new-game words (the tick-31 check)
const NEW_GAME_WORDS = (() => {
  const w = new Array(64).fill(0);
  w[0] = 1212547073; w[1] = 458753; w[2] = 60; w[5] = 734823200; w[6] = 103300;
  w[14] = 2; w[15] = 67; w[16] = 19457; w[63] = 1847381472;
  return w;
})();

// 2.7: HOMEFIRE checks are information only until the golden has homefire lines.
let homeGates = false;
function hcheck(ok, what) {
  const prev = infoMode;
  if (!homeGates) infoMode = true;
  check(ok, 'homefire: ' + what);
  infoMode = prev;
}
function failHard(what) { checks++; console.log('FAIL ' + what); failures++; }

async function main() {
  const golden = readGolden();
  const live = golden !== null;
  homeGates = live && !golden.error && Object.keys(golden).some((k) => k.startsWith('homefire@'));
  if (live) console.log(homeGates ? 'carts: live' : 'carts: live (homefire: info until golden)');
  if (live && golden.error) { console.log('FAIL ' + golden.error); return 1; }

  const isFallback = /_js\.js$/.test(modulePath);
  const factory = require(modulePath);
  const M = await factory();

  // ---- the pinned calling pattern (2.15) ----
  function load(src, flags) {
    const bytes = enc.encode(src);
    const p = M._ec_src_buffer(bytes.length);
    if (!p) return { rc: -1, diag: parseDiag('load\t0\t0\tsource too large\n') };
    M.HEAPU8.set(bytes, p);
    const rc = M._ec_load(bytes.length, flags);
    return { rc, diag: parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len())) };
  }
  function framebuffer() { const p = M._ec_framebuffer(); return M.HEAPU8.subarray(p, p + 160 * 144); }
  function audio() { const p = M._ec_audio_ptr() >> 2, n = M._ec_audio_count(); return M.HEAP32.slice(p, p + n * 5); }
  // plan_MUSIC_SLIDE 5.1 / T12: bits 0-2 are the wave (0..4); the sequencer's lead records may carry slide flags (bits 3-21), a cart's tone/beep never do
  const FLAG_MASK = ~7 & 0x7fffffff;   // bits 22-23 are the filter lane (lane + 1) of a filtered lane, bits 24-30 the fallback sound of a filtered bass
  function waveOk(w, isMusic) { return (w & 7) <= 4 && w >= 0 && (isMusic ? (w & ~(7 | FLAG_MASK)) === 0 : (w & ~(7 | 256)) === 0); }      // (256: a soft tone of the cart)
  function cartSource(i) { return CT.cartSource(M, i, repo); }   // a lazy module holds the launcher's text only: the others are read from console/carts
  function cartName(i) { return M.UTF8ToString(M._ec_cart_name_ptr(i), M._ec_cart_name_len(i)); }
  function saves() { const p = M._ec_saves() >> 2; return M.HEAP32.slice(p, p + M._ec_save_count()); }
  function clearSaves() { const p = M._ec_saves() >> 2; const n = M._ec_save_count(); for (let i = 0; i < n; i++) M.HEAP32[p + i] = 0; M._ec_saves_dirty(); }
  const diagNow = () => parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
  const errorsOf = (d) => d.filter((r) => ERROR_KINDS.has(r.kind));

  // ---- basics ----
  check(M._ec_abi_version() === 1, 'ec_abi_version() == 1');
  check(M._ec_width() === 160 && M._ec_height() === 144, '160 x 144');
  check(typeof M._ec_save_count === 'function' && M._ec_save_count() === 64, 'ec_save_count() === 64');
  const palPtr = M._ec_palette_rgba();
  const pal = M.HEAPU8.slice(palPtr, palPtr + 64);
  const want = ['0b0e14', '151b27', '212a3a', '323e53', '4b5a70', '71819a', 'a5b2c4', 'dde5ee',
    '3e1316', '8e1d19', 'd4401c', 'f47b1b', 'ffb53d', 'ffe38b', 'fff8e7', '4b9bc9'];
  let palOk = pal.length === 64;
  for (let i = 0; i < 16 && palOk; i++) {
    const h = hex8((pal[4 * i] << 16) | (pal[4 * i + 1] << 8) | pal[4 * i + 2]).slice(2);
    palOk = h === want[i] && pal[4 * i + 3] === 255;
  }
  check(palOk, 'the palette bytes equal 2.2');
  check(typeof M.HEAPU8 === 'object' && typeof M.HEAP32 === 'object' && typeof M.UTF8ToString === 'function',
    'HEAPU8, HEAP32 and UTF8ToString are exported');

  // ---- carts (always gating) ----
  const shipped = [
    'last_ember', 'hello', 'homefire', 'warmlings', 'ridge_run', 'mosskeep', 'iron_crater',
    'ember_pong', 'cinder_run', 'ember_pinball', 'blaze_maze', 'steamworks', 'tidewatch', 'sunward', 'updraft', 'cairnlight', 'glasskey_hall', 'lantern_wall', 'spire_flight', 'romis_castle', 'wyrm_grid', 'lantern_cross', 'kiln_stack', 'drift_rock', 'prism_break', 'room_404', 'wildfire_karts', 'ember_brawl', 'launcher'
  ];
  check(M._ec_cart_count() === shipped.length, 'ec_cart_count() == ' + shipped.length);
  check(shipped.every((nm, i) => cartName(i) === nm), 'cart names ' + shipped.join(', '));
  check(cartName(shipped.length) === '' && cartName(-1) === '' && M._ec_cart_src_len(99) === 0, 'out-of-range cart index gives an empty string');
  const liveEmber = cartSource(0), liveHello = cartSource(1), liveHome = cartSource(2);
  for (let i = 0; i < shipped.length; i++) {
    const nm = shipped[i];
    const f = path.join(repo, 'console', 'carts', nm + '.ember');
    // informational only: C may publish a cart between the build and this run (the headless test gates on this)
    if (M._ec_cart_src_len(i) === 0) continue;   // a game the page fetches: carts/index.json is checked below
    if (!(fs.existsSync(f) && fs.readFileSync(f, 'utf8') === cartSource(i)))
      console.log('note: embedded ' + nm + ' differs from console/carts/' + nm + '.ember (stale embed? rebuild)');
  }
  // a module that holds the launcher's text only (the web build): every other game is a file the page fetches, and the list that the page checks it
  // against must match what is on disk (tools/build_web_carts.cjs writes both); a module that holds every text needs neither
  const lazyIds = shipped.filter((nm, i) => M._ec_cart_src_len(i) === 0);
  check(lazyIds.length === 0 || lazyIds.length === shipped.length - 1 && M._ec_cart_src_len(shipped.indexOf('launcher')) > 0,
    'the module holds the whole text of the launcher and of no other game, or of every game (' + lazyIds.length + ' games are fetched)');
  if (lazyIds.length) {
    const wc = path.join(repo, 'web', 'console', 'carts');
    const idx = JSON.parse(fs.readFileSync(path.join(wc, 'index.json'), 'utf8'));
    const byId = new Map(idx.carts.map((c) => [c.id, c]));
    const bad = lazyIds.filter((nm) => {
      const e = byId.get(nm), f = path.join(wc, nm + '.ember'), src = path.join(repo, 'console', 'carts', nm + '.ember');
      if (!e || !fs.existsSync(f) || !fs.existsSync(src)) return true;
      const b = fs.readFileSync(f);
      return !b.equals(fs.readFileSync(src)) || b.length !== e.len || require('crypto').createHash('sha256').update(b).digest('hex') !== e.sha256;
    });
    check(bad.length === 0 && idx.carts.length === lazyIds.length, 'web/console/carts holds every fetched game as in console/carts, as carts/index.json says' + (bad.length ? ' (stale: ' + bad.join(', ') + '; run node tools/build_web_carts.cjs)' : ''));
  }

  if (lazyIds.length && typeof M._ec_catalog_baseline_sha === 'function') {
    const put = (name, hex) => { const a = Buffer.from(name + '\0' + hex + '\0'), q = M._ec_market_buffer(a.length); M.HEAPU8.set(a, q); return M._ec_catalog_baseline_sha(q, q + Buffer.byteLength(name) + 1); };
    const good = 'ab'.repeat(32);
    check(put('hello', good) === 1 && put('homefire', good) === 1, 'ec_catalog_baseline_sha takes the hash of a game whose text the page fetches');
    check(put('launcher', good) === 0 && put('nosuchgame', good) === 0, 'it takes none for the launcher (its text is in the module) or for a name that is not a shipped game');
    check(put('hello', 'AB'.repeat(32)) === 0 && put('hello', 'ab'.repeat(31)) === 0 && put('hello', 'zz'.repeat(32)) === 0, 'it refuses a hash that is not 64 lower case hex digits');
  }

  if (!live) {
    console.log('golden absent (' + goldenPath + '): run the native console_headless_test --write-golden to create it');
    return 1;
  }

  // ---- the std run ----
  function stdRun(src, label) {
    const res = { fnv: {}, ok: false, msPerTick: 0 };
    clearSaves();
    M._ec_set_limits(2000000, 10000000, 256);
    M._ec_set_seed(0xC0FFEE);
    const r = load(src, 1);
    check(r.rc === 0, label + ': loads FRESH (rc ' + r.rc + ')');
    check(errorsOf(r.diag).length === 0, label + ': zero error records' + (errorsOf(r.diag).length ? ' ' + JSON.stringify(errorsOf(r.diag)[0]) : ''));
    for (const w of r.diag.filter((x) => x.kind === 'warn')) console.log('  warn ' + label + ' ' + w.line + ':' + w.col + ' ' + w.msg);
    if (r.rc !== 0) return res;
    const mask = stdScript();
    let trapped = false, audioOk = true, audioTotal = 0, fbOk = true;
    const t0 = process.hrtime.bigint();
    for (let t = 1; t <= 3600; t++) {
      const rc = M._ec_tick(mask[t]);
      if (rc !== 0) { check(false, label + ': tick ' + t + ' returned ' + rc + ' ' + JSON.stringify(diagNow().filter((x) => x.kind === 'trap'))); trapped = true; break; }
      const a = audio();   // re-derived after the call
      audioTotal += M._ec_audio_music();
      for (let i = 0; i < a.length; i += 5) {
        const w = a[i], f0 = a[i + 1], f1 = a[i + 2], ms = a[i + 3], v = a[i + 4];
        if (!waveOk(w, i / 5 >= M._ec_audio_music()) || f0 < 20 || f0 > 20000 || f1 < 20 || f1 > 20000 || ms < 1 || ms > 2000 || v < 0 || v > 15) audioOk = false;
      }
      if (M._ec_audio_music() > 32 || a.length / 5 > 40 || M._ec_audio_music() > a.length / 5) audioOk = false;
      if (t === 600 || t === 1800 || t === 3600) {
        const fb = framebuffer();
        for (let i = 0; i < fb.length; i++) if (fb[i] > 15) fbOk = false;
        const h = fnv1a(fb);
        res.fnv[t] = h;
        check((h & 0x7fffffff) === M._ec_stat(3), label + ': JS FNV at tick ' + t + ' equals ec_stat(3)');
      }
    }
    res.msPerTick = Number(process.hrtime.bigint() - t0) / 1e6 / 3600;
    check(!trapped, label + ': no trap in 3600 ticks');
    check(audioOk, label + ': every audio record field is in the 2.8 ranges (at most 32 from the cart and 40 in all per tick)');
    check(audioTotal >= 50, label + ': at least 50 audio events (got ' + audioTotal + ')');
    check(fbOk, label + ': framebuffer bytes <= 15');
    check(saves()[0] > 0, label + ': save slot 0 > 0 via HEAP32 (got ' + saves()[0] + ')');
    check(M._ec_stat(2) <= 500000, label + ': ec_stat(2) <= 500000 (got ' + M._ec_stat(2) + ')');
    check(M._ec_stat(14) > 0, label + ': ec_stat(14) reports code ops');
    console.log('  compiled size ' + label + ': ' + M._ec_stat(14) + ' ops, ' + M._ec_stat(15) + ' literal bytes');
    res.ok = !trapped;
    res.peak = M._ec_stat(2);
    return res;
  }

  const gate = stdRun(liveEmber, 'last_ember');
  const again = stdRun(liveEmber, 'last_ember rerun');
  for (const t of [600, 1800, 3600]) check(gate.fnv[t] === again.fnv[t], 'deterministic: FNV at ' + t + ' matches on a second run');
  for (const t of [600, 1800, 3600]) {
    const want = golden['last_ember@' + t];
    check(want !== undefined && want === hex8(gate.fnv[t]), 'golden last_ember tick ' + t + ': want ' + want + ' got ' + hex8(gate.fnv[t]));
  }

  // ---- hello ----
  clearSaves();
  M._ec_set_seed(0xC0FFEE);
  const hr = load(liveHello, 1);
  check(hr.rc === 0 && errorsOf(hr.diag).length === 0, 'hello loads FRESH with zero error records');
  const hm = helloScript();
  let helloTrap = false;
  for (let t = 1; t <= 120; t++) if (M._ec_tick(hm[t]) !== 0) { helloTrap = true; break; }
  check(!helloTrap, 'hello: 120 ticks, no trap');
  const helloFnv = fnv1a(framebuffer());
  const seen = new Set(framebuffer());
  check(seen.size >= 2, 'hello: at least 2 distinct palette indices');
  {
    const want = golden['hello@120'];
    check(want !== undefined && want === hex8(helloFnv), 'golden hello tick 120: want ' + want + ' got ' + hex8(helloFnv));
  }

  // ---- hot swap and a broken source on the running game ----
  clearSaves();
  M._ec_set_seed(0xC0FFEE);
  check(load(liveEmber, 1).rc === 0, 'game reloaded cold');
  const mask = stdScript();
  for (let t = 1; t <= 200; t++) M._ec_tick(mask[t]);
  const sw = load(liveEmber, 0);
  check(sw.rc === 1, 'reload of the same source returns 1 PRESERVED (got ' + sw.rc + ')');
  check(M._ec_stat(9) === 0, 'ec_stat(9) == 0 after the identical reload');
  check(M._ec_stat(0) === 200, 'frame counter continues across the swap');
  const broken = liveEmber + '\nfn oops( {';
  const br = load(broken, 0);
  check(br.rc === -1, 'a broken source returns -1');
  check(br.diag.length > 0 && br.diag[0].kind === 'parse' && br.diag[0].line > 0, 'the first record is a parseable parse record with line > 0');
  check(M._ec_tick(0) === 0 && M._ec_stat(0) === 201, 'the game keeps ticking after the failed load');
  const trapSrc = '@on_tick\nfn tick() {\n    while (true) { }\n}\n';
  const tr = load(trapSrc, 1);
  check(tr.rc === 0, 'a runaway-loop cart loads');
  const t0 = process.hrtime.bigint();
  check(M._ec_tick(0) === 1, 'the runaway loop traps (tick returns 1)');
  const trapMs = Number(process.hrtime.bigint() - t0) / 1e6;
  const trapRec = diagNow().find((x) => x.kind === 'trap');
  check(!!trapRec && trapRec.line === 3 && /budget exceeded/.test(trapRec.msg), 'the trap record carries the source line (3) and "budget exceeded"');
  check(M._ec_stat(11) === 3 && M._ec_stat(12) === 3, 'ec_stat(11) == 3 and ec_stat(12) == 3');
  console.log('  runaway loop trapped in ' + trapMs.toFixed(1) + ' ms');

  // ---- ec_tick_ex (plan_CONSOLE_STICKS 3, 9.2): the five int arguments, negatives included ----
  {
    check(typeof M._ec_tick_ex === 'function', 'ec_tick_ex is exported');
    const probe = '@on_tick\nfn tick() {\n    save(0, stick(0, 0)); save(1, stick(0, 1)); save(2, stick(1, 0)); save(3, stick(1, 1));\n' +
      '    let mut m: i64 = 0; let mut i: i64 = 8;\n    while (i < 14) { if (btn(i)) { m = m | (1 << i); } i += 1; }\n    save(4, m);\n    if (btn(14)) { save(5, 1); }\n}\n';
    check(load(probe, 1).rc === 0, 'the stick probe loads');
    clearSaves();
    check(M._ec_tick_ex(0, 100, -50, 127, -127) === 0, 'ec_tick_ex ticks');
    let sv = saves();
    check(sv[0] === 100 && sv[1] === -50 && sv[2] === 127 && sv[3] === -127, 'ec_tick_ex axes are exact, negatives included (' + sv.slice(0, 4) + ')');
    M._ec_tick_ex(0, -128, 500, -500, 127);
    sv = saves();
    check(sv[0] === -127 && sv[1] === 127 && sv[2] === -127 && sv[3] === 127, 'ec_tick_ex clamps -128, 500 and -500 to -127, 127 and -127 (' + sv.slice(0, 4) + ')');
    M._ec_tick_ex(0x3F00 | 0x4000 | 0x8000, 0, 0, 0, 0);
    sv = saves();
    check(sv[4] === 0x3F00 && sv[5] === 1, 'buttons 8..13 latch, and bit 14 (a stick click) latches too since Stage A (' + sv[4] + ',' + sv[5] + ')');
    M._ec_tick_ex(0, 60, 60, 60, 60);
    M._ec_tick(0x100 | 16);
    sv = saves();
    check(sv[0] === 0 && sv[1] === 0 && sv[2] === 0 && sv[3] === 0 && sv[4] === 0, 'ec_tick latches buttons & 0xFF and zeroes the axes (' + sv.slice(0, 5) + ')');
    check(M._ec_abi_version() === 1, 'ec_abi_version stays 1');
  }
  // about 0.9 s on a quiet PC; a slow CI runner took 3001 ms (2026-12-23). The bound only has to tell "stops by itself" from "hangs".
  check(trapMs < 15000, 'the runaway loop trap is bounded (' + trapMs.toFixed(0) + ' ms)');

  // ---- per-game palettes (plan_CART_PALETTES 1, 6, 8.2): the same vectors the native test reads ----
  {
    check(typeof M._ec_palette_glow === 'function', 'ec_palette_glow is exported');
    const vec = JSON.parse(fs.readFileSync(path.join(repo, 'console', 'tests', 'palette_vectors.json'), 'utf8'));
    const shown = () => { const p = M._ec_palette_rgba(); const a = M.HEAPU8.slice(p, p + 64); let h = ''; for (let i = 0; i < 16; i++) h += [0, 1, 2].map((c) => ('0' + a[i * 4 + c].toString(16)).slice(-2)).join(''); return { hex: h, a: a }; };
    const glowNow = () => { const q = M._ec_palette_glow(); return Array.from(M.HEAPU8.slice(q, q + 32)); };
    const logNow = () => M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
    const consoleHex = vec.console.rgb.join('');
    const isConsole = () => shown().hex === consoleHex && glowNow().join() === vec.console.glow.concat(vec.console.warm).join();
    const entryCart = (call, text) => '@entry fn boot() -> i64 { save(0, ' + call + '(r"""' + text + '"""));  return 1; }\n@on_tick fn tick() { }\n';
    M._ec_reset();
    load('@on_tick\nfn t() { }\n', 1);
    check(isConsole(), 'a fresh cart shows the console palette and its glow (marks *1..*6 on slots 9..14)');
    let parseBad = 0, parseGood = 0;
    for (const c of vec.parse) {
      clearSaves(); M._ec_log_clear();
      const rr = load(entryCart('palette', c.text), 1);
      const ok = rr.rc === 0 && saves()[0] === c.ok && logNow() === (c.log ? c.log + '\n' : '') &&
        (c.ok ? (shown().hex === c.rgb && glowNow().join() === c.glow.concat(c.warm).join()) : isConsole());
      if (!ok) check(false, 'palette() ' + c.name + ' (got ' + saves()[0] + ', log ' + JSON.stringify(logNow()) + ')');
      c.ok ? parseGood++ : parseBad++;
    }
    check(parseGood >= 10 && parseBad >= 25, 'palette(): ' + parseGood + ' good and ' + parseBad + ' bad texts match the vectors, with the exact log lines');
    for (const f of vec.fade) {
      const src = '@entry fn boot() -> i64 { palette(r"""' + f.base + '"""); return 1; }\n@on_tick fn tick() { save(1, palette_fade(r"""' + f.target + '""", load(0))); }\n';
      check(load(src, 1).rc === 0, 'fade cart loads');
      let allOk = true;
      for (const c of f.cases) {
        M.HEAP32[(M._ec_saves() >> 2)] = c.t; M._ec_tick(0);
        if (shown().hex !== c.rgb || glowNow().join() !== c.glow.concat(c.warm).join() || saves()[1] !== 1) { allOk = false; check(false, 'fade ' + f.base_name + ' -> ' + f.target_name + ' t=' + c.t); }
      }
      check(allOk, 'palette_fade ' + f.base_name + ' -> ' + f.target_name + ': ' + f.cases.length + ' values of t equal the vectors');
    }
    // palette_ui, through a cart, for the six named palettes
    for (const u of vec.ui.slice(0, 6)) {
      const src = '@entry fn boot() -> i64 { palette(r"""' + u.text + '"""); return 1; }\n@on_tick fn tick() { let mut i: i64 = 0; while (i < 16) { save(i, palette_ui(i)); i += 1; } }\n';
      load(src, 1); M._ec_tick(0);
      check(saves().slice(0, 16).join() === u.map.join(), 'palette_ui of ' + u.name + ' equals the vectors');
    }
    load('@on_tick\nfn t() { let mut i: i64 = 0; while (i < 16) { save(i, palette_ui(i)); i += 1; } }\n', 1); M._ec_tick(0);
    check(saves().slice(0, 16).join() === [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15].join(), 'palette_ui is the identity on the console palette');
    // the test cart: sets, fades, resets
    const probe = fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'palette_probe.ember'), 'utf8');
    check(load(probe, 1).rc === 0 && isConsole(), 'palette_probe loads and starts in the console palette');
    let ticks = 0;
    const run = (to) => { while (ticks < to) { M._ec_tick(0); ticks++; } };
    run(59); check(isConsole(), 'probe: console palette until tick 59');
    run(60); check(!isConsole() && shown().a[16] === 0x34 && glowNow()[12] === 80, 'probe tick 60: CAIRNLIGHT (MOSS in slot 4, AMBER *5)');
    run(248); check(shown().a[0] === ((0x0b * 128 + 0x18 * 128 + 128) >> 8), 'probe tick 248: the fade at t = 128');
    run(376); check(shown().hex.slice(0, 6) === '18112b', 'probe tick 376: HEATHLAND');
    run(400); check(shown().a[60] === 0xff && shown().a[61] === 0x4f && shown().a[62] === 0xd8, 'probe tick 400: palette_set(15, 0xff4fd8)');
    run(440); check(isConsole(), 'probe tick 440: palette("default")');
    // reset, cart switch and hot swap
    load(probe, 1); for (let i = 0; i < 70; i++) M._ec_tick(0);
    check(!isConsole(), 'the cart has its own colours at tick 70');
    check(M._ec_reset() === 0 && isConsole(), 'Reset brings the console palette back');
    load(probe, 1); for (let i = 0; i < 70; i++) M._ec_tick(0);
    const kept = shown().hex;
    check(load(probe + '// edited\n', 0).rc === 1 && shown().hex === kept, 'a hot swap keeps the colours');
    check(load('@on_tick\nfn t() { }\n', 0).rc === 1 && isConsole(), 'a hot swap to a source with no palette call brings the console palette back');
    load(probe, 1); for (let i = 0; i < 70; i++) M._ec_tick(0);
    check(load('@on_tick\nfn t() { }\n', 1).rc === 0 && isConsole(), 'a cold load of another cart starts in the console palette');
    // the name rule
    const clash = fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'palette_clash.ember'), 'utf8');
    check(load(clash, 1).rc >= 0, 'a cart with its own palette, palette_fade, palette_set, palette_ui and stick compiles');
    M._ec_tick(0);
    check(isConsole(), 'the clashing cart leaves the console palette alone (its own functions run)');
    const idents = fs.readFileSync(path.join(repo, 'console', 'tests', 'fixtures', 'palette_idents.ember'), 'utf8');
    check(load(idents, 1).rc === 0, 'globals, parameters, locals and fields named like the new natives compile');
    M._ec_tick(0); M._ec_tick(0);
    { const fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040); let h = 2166136261; for (let i = 0; i < fb.length; i++) { h ^= fb[i]; h = Math.imul(h, 16777619) >>> 0; } check(h === 0x56bb83da, 'palette_idents draws what the starting commit drew (' + h.toString(16) + ')'); }
    check(load('fn light(a: i64, b: i64) { }\n@on_tick fn tick() { light(1, 2); }\n', 1).rc === -1, 'a function named like a released native (light) still fails to compile');
    // every shipped cart keeps the console palette for 300 ticks
    const OWN_PALETTE = {
      wyrm_grid:['090d100e18191425261e393a3458566c8c84b5ccc0f2f5e90f664221c7707effb4c48118ffd44730d5fff2433ad16bff', '0,0,0,0,0,0,0,0,16,32,64,32,80,64,64,64,0,0,0,0,0,0,0,0,0,0,0,255,255,0,255,0'],
      lantern_cross:['060a100c14221425371d3a4b2c5b6a25352841653b77a7513a281e6a452d9d714ab7c7d4c93a2bf27b1dffc842fff6cf', '0,0,0,0,0,0,0,0,0,0,0,0,32,64,80,96,0,0,0,0,0,0,0,0,255,255,255,0,255,255,255,255'],
      kiln_stack:['0d0a0c1b14182e22284d3b3f7c625ebfa496fff1dc46a6a8e8b438a8599e60a856d941363f73bfe6732cffcf5cfff7d6', '0,0,0,0,0,0,0,0,32,0,0,16,0,48,80,96,0,0,0,0,255,255,255,0,255,0,0,255,0,255,255,255'],
      drift_rock:['04060d080e1c111b321d2e4e3550705b7d9e9bc0d9eef7ff184e5e28a5bd7ef3ff992820ef4e35f59e24ffe56efffbe6', '0,0,0,0,0,0,0,0,0,32,80,32,64,64,80,96,0,0,0,0,0,0,0,0,0,0,0,255,255,255,255,255'],
      steamworks:['0b0e14151b27212a3a323e534b5a7071819aa5b2c4dde5ee3e13168e1d19d4401cf47b1bffb53dffe38bfff8e73fa6e8', '0,0,0,0,0,0,0,0,0,16,48,64,0,0,0,0,0,0,0,0,0,0,0,0,0,255,255,255,255,255,255,0'],
      prism_break:['07091411162c1c24442f3b6656658f98a8cfc8d4f0f2f6ff441236d92662ff6b2bffce292ee86c19d8ff8d5cffffffff', '0,0,0,0,0,0,0,0,0,32,48,64,48,64,48,96,0,0,0,0,0,0,0,0,0,0,255,255,0,0,0,255'],
      room_404:['0b0d121418221f253330394b49556c6d7a929ea8b8e8ebf02a171c6e2329c84437e87a4af4b24effe3993b5169789bb8', '0,0,0,0,0,0,0,0,0,0,16,32,64,80,0,0,0,0,0,0,0,0,0,0,0,0,255,255,255,255,0,0'],
      wildfire_karts:['0b0e142b2f4220304e38527a565a6c666b7ea3acbff6f3e84a1a227c2a24d9381ef58220ffc8403fae52a45fd856b6e6', '0,0,0,0,0,0,0,0,0,0,32,48,64,0,0,0,0,0,0,0,0,0,0,255,0,255,255,255,255,0,0,0'],
      ember_brawl:['0b0e142b2f421b16303a274856396a4a3a4ea3acbff6f3e88a2f24e0b080d9381ef58220ffc8403fae52a45fd856b6e6', '0,0,0,0,0,0,0,0,0,0,32,32,48,0,0,0,0,0,0,0,0,0,0,255,255,255,255,255,255,0,0,0']};   // name -> [16 colours as hex, 32 glow bytes]
    let allConsole = true;
    for (let i = 0; i < M._ec_cart_count(); i++) {
      load(cartSource(i), 1);
      if (cartName(i) === 'cairnlight') {   // the one shipped cart with its own colours: exactly CAIRNLIGHT, glowing only in FLAME (*2) and AMBER (*5)
        for (let t = 0; t < 300; t++) { if (M._ec_tick(0) === 1) break; }
        const want = '0b0e14151b27212a3a35425a34503a687891a5b2c4dde5ee40261c8e1d19d4401c85552fffb53defd08c83995e4b9bc9';
        const g = glowNow();
        check(shown().hex === want && g.slice(0, 16).join() === [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0, 80, 0, 0, 0].join(), 'cairnlight shows its own CAIRNLIGHT colours and glows only in FLAME and AMBER');
        continue;
      }
      if (OWN_PALETTE[cartName(i)] !== undefined) {   // the five showcase games and room_404: each draws with its own palette from boot, pinned from a real run
        for (let t = 0; t < 300; t++) { if (M._ec_tick(0) === 1) break; }
        const g = glowNow();
        check(shown().hex === OWN_PALETTE[cartName(i)][0] && g.join() === OWN_PALETTE[cartName(i)][1], cartName(i) + ' shows its own palette and glow (' + shown().hex + ' / ' + g.join() + ')');
        continue;
      }
      for (let t = 0; t < 300; t++) { if (M._ec_tick((t * 37) & 0x3FFF) === 1) break; if (!isConsole()) { allConsole = false; check(false, 'cart ' + cartName(i) + ' left the console palette'); break; } }
    }
    check(allConsole, 'all ' + M._ec_cart_count() + ' shipped carts but cairnlight, room_404 and the five showcase games keep the console palette and glow for 300 ticks');
    clearSaves(); M._ec_log_clear();
  }

  // ---- 64 save slots (2.1): slot 63 is readable and writable, load(64) reads 0 ----
  {
    const p = M._ec_saves() >> 2;
    M.HEAP32[p + 63] = 41; M.HEAP32[p + 61] = 9;
    const rr = load('@entry\nfn e() -> i64 { save(62, load(63) + 1); save(61, load(64)); return 1; }\n@on_tick\nfn t() { }\n', 1);
    check(rr.rc === 0, '64-slot round trip cart loads (rc ' + rr.rc + ')');
    const sv = saves();
    check(sv[62] === 42 && sv[61] === 0, '64-slot round trip: slot 62 == 42 and slot 61 == 0 (got ' + sv[62] + ' and ' + sv[61] + ')');
    clearSaves();
  }

  // ---- the display block (docs/planning/plan_DISPLAY.md 2): _ec_display, the backlight native ----
  {
    check(typeof M._ec_display === 'function', '_ec_display is exported');
    const blk = () => { const q = M._ec_display(); return M.HEAPU8.subarray(q, q + 16); };
    M._ec_reset();
    const b0 = blk();
    check(b0[0] === 1 && b0[1] === 100 && b0[2] === 0 && Array.from(b0.subarray(3)).every((v) => v === 0), 'the default display block is {1, 100, 0, 0 ...}');
    const rr = load('@on_tick\nfn t() { backlight(77); }\n', 1);
    check(rr.rc === 0 && M._ec_tick(0) === 0 && blk()[1] === 77, 'a cart calling backlight(77) shows in the block (' + blk()[1] + ')');
    check(M._ec_reset() === 0 && blk()[1] === 100, '_ec_reset() restores the backlight to 100');
    load('@on_tick\nfn t() { backlight(0 - 5); }\n', 1);
    M._ec_tick(0);
    check(blk()[1] === 0, 'backlight(-5) clamps to 0');
    load('@on_tick\nfn t() { }\n', 1);
    check(blk()[1] === 100, 'a cold load restores 100');
    // the light plane (plan_DISPLAY.md 1.2): off until the first light() call, 255 = ambient
    check(typeof M._ec_light_plane === 'function', '_ec_light_plane is exported');
    const plane = () => { const q = M._ec_light_plane(); return M.HEAPU8.subarray(q, q + 23040); };
    check(blk()[2] === 0 && plane().every((v) => v === 255), 'the plane is off and all 255 before any light() call');
    const lr = load('@on_tick\nfn t() { light(10); cls(1); light(77); color(9); rect(10, 10, 30, 20); }\n', 1);
    check(lr.rc === 0 && M._ec_tick(0) === 0 && blk()[2] === 1, 'a cart calling light() turns the plane on');
    const pl = plane();
    check(pl[0] === 10 && pl[12 * 160 + 15] === 77 && pl[12 * 160 + 45] === 10, 'the plane holds the draw light where each pixel was written');
    check(M._ec_reset() === 0 && blk()[2] === 0 && plane().every((v) => v === 255), '_ec_reset() turns the plane off and resets it to 255');
    load('@on_tick\nfn t() { }\n', 1);
    // a FRESH instance (the web crash-reboot path: reboot() calls factory() again): the default block and an all-255
    // plane before any load and after a failed first compile, while this first instance is dirty (spec 11.1)
    load('@on_tick\nfn t() { backlight(12); light(40); cls(2); }\n', 1);
    M._ec_tick(0);
    check(blk()[1] === 12 && blk()[2] === 1, 'the first instance is dirty (backlight 12, plane on)');
    const M2 = await factory();
    const blk2 = () => { const q = M2._ec_display(); return M2.HEAPU8.subarray(q, q + 16); };
    const plane2 = () => { const q = M2._ec_light_plane(); return M2.HEAPU8.subarray(q, q + 23040); };
    const fresh = () => { const b = blk2(); return b[0] === 1 && b[1] === 100 && b[2] === 0 && Array.from(b.subarray(3)).every((v) => v === 0) && plane2().every((v) => v === 255); };
    check(fresh(), 'a fresh second instance reads {1, 100, 0 ...} and an all-255 plane before any load');
    check(blk()[1] === 12, 'and the first instance was not touched');
    const bad = enc.encode('@on_tick\nfn t() { backlight(; }\n');
    M2.HEAPU8.set(bad, M2._ec_src_buffer(bad.length));
    check(M2._ec_load(bad.length, 1) === -1 && fresh(), 'after a failed first compile the fresh instance is still at the default');
  }

  // ---- the music sequencer (plan_MUSIC_KIT 2.3): _ec_audio_music, natives 42-47 ----
  {
    check(typeof M._ec_audio_music === 'function', '_ec_audio_music is exported');
    check(typeof M._ec_audio_filters === 'function', '_ec_audio_filters is exported (the music filter table, 3 rows of 8)');
    M._ec_reset();
    const tune = 'tune a tps 5 lead saw 9\nlead   4...............\nbass   r...............\narp    3...............\ndrums  5...............\nchords 0\n';
    const lit = 'r"""' + tune + '"""';
    const rc0 = load('@entry\nfn e() { music(' + lit + '); }\n@on_tick\nfn t() { tone(440, 440, 50); }\n', 1);
    check(rc0.rc === 0 && M._ec_audio_music() === M._ec_audio_count(), 'a load window holds no music record');
    check(M._ec_tick(0) === 0 && M._ec_audio_music() === 1 && M._ec_audio_count() === 6, 'tick 1: 1 cart record then the 5 music records of step 0 (lead, bass, arp, kick, hat)');
    check(M._ec_tick(0) === 0 && M._ec_audio_music() === 1 && M._ec_audio_count() === 1, 'tick 2: the cart record only');
    const rc1 = load('@on_tick\nfn t() { for (let mut n: i64 = 0; n < 40; n += 1) { tone(300, 300, 20); } }\n', 1);
    check(rc1.rc === 0 && M._ec_tick(0) === 0 && M._ec_audio_music() === 32 && M._ec_audio_count() === 32, '40 tone calls queue 32 and a tick without music has count == music()');
  }

  // ---- ABI bounds ----
  const SOURCE_CAP = 1048576;
  check(M._ec_src_buffer(-1) === 0 && M._ec_src_buffer(SOURCE_CAP + 1) === 0, 'ec_src_buffer refuses negative and over-cap lengths');
  check(M._ec_src_buffer(0) !== 0 && M._ec_src_buffer(SOURCE_CAP) !== 0, 'ec_src_buffer is never null from 0 to the cap');
  M._ec_src_buffer(8);
  check(M._ec_load(9, 0) === -1 && /bad source length/.test(diagNow()[0].msg), 'ec_load with len > buffer gives -1 and "bad source length"');
  check(M._ec_stat(-1) === 0 && M._ec_stat(999) === 0 && M._ec_stat(17) === 0, 'ec_stat of an unknown selector is 0');
  // ec_stat(16) is the backend (docs/planning/plan_CONSOLE_JIT.md 4.8): the web has no JIT, so every module is on the interpreter.
  check(M._ec_stat(16) === 0, 'ec_stat(16) === 0: the web module runs every cart on the interpreter');

  // ---- float parity pin (plan_CONSOLE_JIT.md 4.4, 13): the same 180 traced values (60 per tick, lerp included) as the native interpreter and JIT ----
  {
    const fixDir = path.join(repo, 'console', 'tests', 'fixtures');
    const want = fs.readFileSync(path.join(fixDir, 'float_parity.golden'), 'utf8');
    const lr = load(fs.readFileSync(path.join(fixDir, 'float_parity.ember'), 'utf8'), 1);
    check(lr.rc === 0, 'float_parity loads');
    let got = '';
    for (let t = 1; t <= 3; t++) {
      check(M._ec_tick(0) === 0, 'float_parity tick ' + t + ' runs');
      const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
      for (const row of text.split('\n')) if (row.length) got += 't' + t + ' ' + row + '\n';
      M._ec_log_clear();
    }
    check(got === want, 'float_parity: the 180 traced values equal float_parity.golden (the native interpreter and JIT print the same)');
  }

  // ---- libm parity pin (GA-POCKET-08): 21 transcendental natives, over 100,000 inputs each, the same 21 hashes as the native interpreter and JIT ----
  {
    const fixDir = path.join(repo, 'console', 'tests', 'fixtures');
    const want = fs.readFileSync(path.join(fixDir, 'libm_parity.golden'), 'utf8');
    const lr = load(fs.readFileSync(path.join(fixDir, 'libm_parity.ember'), 'utf8'), 1);
    check(lr.rc === 0, 'libm_parity loads');
    let got = '', bad = 0;
    for (let t = 1; t <= 302; t++) {
      if (M._ec_tick(0) !== 0) bad++;
      const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
      for (const row of text.split('\n')) if (row.length) got += 't' + t + ' ' + row + '\n';
      M._ec_log_clear();
    }
    check(bad === 0, 'libm_parity: 302 ticks run without a trap');
    check(got === want, 'libm_parity: the 21 traced hashes equal libm_parity.golden (the native interpreter and JIT print the same)');
  }

  // ---- HOMEFIRE (5.3): the embedded cart, `home` script, save words, FNV, ec_stat and audio only ----
  function homeRun(src, label, withChecks) {
    const res = { fnv: {}, ok: false, msPerTick: 0, peak: 0, words: [], entryUnits: 0, sumUnits: 0, audioTotal: 0 };
    clearSaves();
    M._ec_set_limits(2000000, 10000000, 256);
    M._ec_set_seed(0xC0FFEE);
    const r = load(src, 1);
    hcheck(r.rc === 0, label + ': loads FRESH (rc ' + r.rc + ')');
    hcheck(errorsOf(r.diag).length === 0, label + ': zero error records' + (errorsOf(r.diag).length ? ' ' + JSON.stringify(errorsOf(r.diag)[0]) : ''));
    for (const w of r.diag.filter((x) => x.kind === 'warn')) console.log('  warn ' + label + ' ' + w.line + ':' + w.col + ' ' + w.msg);
    if (r.rc !== 0) return res;
    M._ec_saves_dirty();
    res.entryUnits = M._ec_stat(13);
    const mask = homeScript();
    let trapped = false, audioOk = true, fbOk = true;
    const t0 = process.hrtime.bigint();
    for (let t = 1; t <= 3600; t++) {
      const rc = M._ec_tick(mask[t]);
      M._ec_saves_dirty();   // drained after every tick, as the page does
      if (rc !== 0) { hcheck(false, label + ': tick ' + t + ' returned ' + rc + ' ' + JSON.stringify(diagNow().filter((x) => x.kind === 'trap'))); trapped = true; break; }
      const a = audio();   // re-derived after the call
      res.audioTotal += M._ec_audio_music();
      res.sumUnits += M._ec_stat(1);
      for (let i = 0; i < a.length; i += 5) {
        const w = a[i], f0 = a[i + 1], f1 = a[i + 2], ms = a[i + 3], v = a[i + 4];
        if (!waveOk(w, i / 5 >= M._ec_audio_music()) || f0 < 20 || f0 > 20000 || f1 < 20 || f1 > 20000 || ms < 1 || ms > 2000 || v < 0 || v > 15) audioOk = false;
      }
      if (M._ec_audio_music() > 32 || a.length / 5 > 40 || M._ec_audio_music() > a.length / 5) audioOk = false;
      if (t === 600 || t === 1800 || t === 3600) {
        const fb = framebuffer();
        for (let i = 0; i < fb.length; i++) if (fb[i] > 15) fbOk = false;
        const h = fnv1a(fb);
        res.fnv[t] = h;
        hcheck((h & 0x7fffffff) === M._ec_stat(3), label + ': JS FNV at tick ' + t + ' equals ec_stat(3)');
      }
      if (!withChecks) continue;
      if (t === 31) {
        const sv = saves();
        let bad = -1;
        for (let i = 0; i < 64 && bad < 0; i++) if (sv[i] !== NEW_GAME_WORDS[i]) bad = i;
        hcheck(bad < 0, label + ': after tick 31 the 64 save words equal the 2.9 new-game words' + (bad < 0 ? '' : ': slot ' + bad + ' want ' + NEW_GAME_WORDS[bad] + ' got ' + sv[bad]));
      }
      if (t === 760) hcheck(M._ec_audio_music() >= 1, label + ': at least one cart audio record in tick 760 (got ' + M._ec_audio_music() + ')');
      if (t === 850) {
        const sv = Array.from(saves());
        hcheck(sv[17] === 2116, label + ': after tick 850 save slot 17 == 2116 (got ' + sv[17] + ')');
        hcheck(sv[63] === checksum(sv), label + ': after tick 850 slot 63 == the checksum of slots 0..37 (got ' + sv[63] + ' want ' + checksum(sv) + ')');
      }
    }
    res.msPerTick = Number(process.hrtime.bigint() - t0) / 1e6 / 3600;
    res.peak = M._ec_stat(2);
    res.words = Array.from(saves());
    if (withChecks && !trapped) {
      hcheck(res.peak <= 500000, label + ': ec_stat(2) <= 500000 (got ' + res.peak + ')');
      hcheck(fbOk, label + ': framebuffer bytes <= 15');
      hcheck(audioOk, label + ': every audio record field is in the 2.8 ranges (at most 32 from the cart and 40 in all per tick)');
      hcheck(res.audioTotal >= 3, label + ': total audio events >= 3 (got ' + res.audioTotal + ')');
    }
    res.ok = !trapped;
    return res;
  }

  // the new-game words must agree with the helper (a self-check of the spec constants)
  if (checksum(NEW_GAME_WORDS) !== NEW_GAME_WORDS[63]) failHard('internal: checksum(new-game words) != 1847381472');
  const homeA = homeRun(liveHome, 'home', true);
  const homeB = homeRun(liveHome, 'home rerun', false);
  for (const t of [600, 1800, 3600])
    hcheck(homeA.fnv[t] !== undefined && homeA.fnv[t] === homeB.fnv[t], 'deterministic: FNV at ' + t + ' matches on a second run');
  {   // compiled size (CART2 2.12): the budget, and a long comment adds nothing
    const plain = load(liveHome, 1);
    const ops = M._ec_stat(14), literalBytes = M._ec_stat(15);
    hcheck(plain.rc === 0 && ops > 0 && ops <= 45000 && literalBytes <= 40000, 'compiled size within 45,000 ops and 40,000 literal bytes (got ' + ops + ' ops, ' + literalBytes + ' literal bytes)');
    const padded = load(liveHome + '\n// ' + 'x'.repeat(100000) + '\n', 1);
    hcheck(padded.rc === 0 && M._ec_stat(14) === ops && M._ec_stat(15) === literalBytes, 'a 100,000-byte comment changes neither figure');
    console.log('homefire compiled size: ' + ops + ' ops, ' + literalBytes + ' literal bytes (' + (isFallback ? 'wasm2js' : 'wasm EH') + ')');
  }
  if (homeGates) {
    for (const t of [600, 1800, 3600]) {
      const want = golden['homefire@' + t];
      hcheck(want !== undefined && homeA.fnv[t] !== undefined && want === hex8(homeA.fnv[t]), 'golden homefire tick ' + t + ': want ' + want + ' got ' + (homeA.fnv[t] === undefined ? 'none' : hex8(homeA.fnv[t])));
    }
  }
  // restore: drain the dirty flag once, then ec_reset with the slots intact
  {
    const again2 = homeRun(liveHome, 'restore run', false);
    M._ec_saves_dirty();
    const before = again2.words;
    const rrc = M._ec_reset();
    hcheck(rrc === 0, 'restore: ec_reset returns 0 (got ' + rrc + ')');
    const after = Array.from(saves());
    hcheck(before.length === 64 && after.length === 64 && before.every((v, i) => v === after[i]), 'restore: the 64 save words are unchanged by ec_reset');
    hcheck(M._ec_saves_dirty() === 0, 'restore: ec_saves_dirty() === 0 after @entry');
  }
  console.log('homefire: ' + homeA.msPerTick.toFixed(3) + ' ms per tick (' + (isFallback ? 'wasm2js' : 'wasm EH') + '), peak ' + homeA.peak + ' units, entry ' + homeA.entryUnits + ' units, avg ' + Math.round(homeA.sumUnits / 3600) + '; fnv @600=' + hex8(homeA.fnv[600] || 0) + ' @1800=' + hex8(homeA.fnv[1800] || 0) + ' @3600=' + hex8(homeA.fnv[3600] || 0) + (homeGates ? ' (gated)' : ' (information only)'));
  if (homeA.msPerTick > (isFallback ? 4 : 1)) console.log('WARNING: homefire ' + homeA.msPerTick.toFixed(3) + ' ms per tick is over ' + (isFallback ? '4 ms (wasm2js)' : '1 ms (wasm EH)'));

  // ---- launcher (bootloader + catalog + launch handoff) ----
  {
    const liveLauncher = cartSource(shipped.indexOf('launcher'));
    check(typeof M._ec_catalog_count === 'function' &&
      typeof M._ec_take_pending_launch === 'function' &&
      typeof M._ec_pending_launch_ptr === 'function' &&
      typeof M._ec_pending_launch_len === 'function',
      'bootloader catalog and launch ABI functions are exported');
    check(M._ec_catalog_count() === shipped.length - 1,
      'ec_catalog_count() excludes launcher (got ' + M._ec_catalog_count() + ')');
    clearSaves();
    M._ec_set_seed(0xC0FFEE);
    const lr = load(liveLauncher, 1);
    check(lr.rc === 0 && errorsOf(lr.diag).length === 0, 'launcher loads FRESH with zero error records');
    let lTrap = false, lAudio = 0;
    for (let t = 1; t <= 20; t++) {
      const mask = (t === 10) ? 2 : (t === 20 ? 16 : 0);   // Right to pick idx 1 (homefire; starter hello is placed last), then A to launch
      if (M._ec_tick(mask) !== 0) { lTrap = true; break; }
      lAudio += M._ec_audio_count();
    }
    check(!lTrap, 'launcher: 20 ticks with Right+A, no trap');
    check(lAudio >= 4, 'launcher: boot chime and nav/launch audio emitted (got ' + lAudio + ')');
    const lSeen = new Set(framebuffer());
    check(lSeen.size >= 6, 'launcher: rendered grid and icons with >= 6 palette colors (got ' + lSeen.size + ')');
    check(M._ec_has_pending_launch() === 1, 'launcher: A sets pending launch');
    const launchIdx = M._ec_take_pending_launch(0, 0);
    const launchName = M.UTF8ToString(M._ec_pending_launch_ptr(), M._ec_pending_launch_len());
    check(launchIdx === 1 && launchName === 'homefire',
      'launcher: pending launch resolves to idx 1 (homefire), got idx=' + launchIdx + ' name=' + launchName);
    check(M._ec_has_pending_launch() === 0, 'launcher: pending launch cleared after take');
    const handoff = load(cartSource(shipped.indexOf(launchName)), 1);
    check(handoff.rc === 0 && M._ec_tick(0) === 0, 'launcher: launched cart boots and ticks cleanly');
  }

  // ---- runtime version & WASM Ed25519 market ABI cross-verification ----
  {
    const MC = require(path.join(repo, 'tools', 'market', 'crypto.cjs'));
    check(typeof M._ec_runtime_version === 'function' && M._ec_runtime_version() === 10300,
      'ec_runtime_version() returns 10300');
    check(M.UTF8ToString(M._ec_runtime_version_ptr(), M._ec_runtime_version_len()) === '1.3.0',
      'ec_runtime_version_ptr() returns 1.3.0');
    check(typeof M._ec_market_buffer === 'function' && typeof M._ec_market_add_entry === 'function' &&
      typeof M._ec_market_verify_download === 'function',
      'cart market ABI functions are exported');

    const kp = MC.ed25519KeypairFromSeed('0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20');
    const pubBytes = Buffer.from(kp.pubkeyHex, 'hex');
    const pubPtr = M._ec_market_buffer(32);
    M.HEAPU8.set(pubBytes, pubPtr);
    M._ec_market_reset();
    M._ec_market_set_dev_pubkey(pubPtr);

    const demoSrc = '// @cart.version: 1.0.0\n// @cart.version_code: 100\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(0); }\n';
    const demoSha = MC.sha256Hex(demoSrc);
    const meta = {
      kind: 'game', slug: 'abi_sig_demo', version: '1.0.0', version_code: 100,
      min_runtime_version: 10000, sha256: demoSha, icon_sha256: 'none'
    };
    const signed = MC.signCartMeta(meta, kp.seedHex);
    const enc = new TextEncoder();
    const strs = [meta.slug, 'ABI Sig Demo', 'NodeSigner', 'ARCADE', meta.version, meta.sha256, 'none', signed.pubkey, signed.signature];
    const bufs = strs.map((s) => enc.encode(s));
    const total = bufs.reduce((a, b) => a + b.length + 1, 0);
    const base = M._ec_market_buffer(total);
    let off = 0;
    const ptrs = bufs.map((b) => {
      const p = base + off;
      M.HEAPU8.set(b, p);
      M.HEAPU8[p + b.length] = 0;
      off += b.length + 1;
      return p;
    });
    const idx = M._ec_market_add_entry(0, ptrs[0], ptrs[1], ptrs[2], ptrs[3], ptrs[4], 100, 10000, Buffer.byteLength(demoSrc), ptrs[5], ptrs[6], ptrs[7], ptrs[8]);
    check(idx === 0 && M._ec_market_entry_official(idx) === 1,
      'WASM ember::ed25519::verify accepts Node crypto.sign(null, ...) Ed25519 signature');

    const srcBytes = enc.encode(demoSrc);
    const sp = M._ec_market_buffer(srcBytes.length);
    M.HEAPU8.set(srcBytes, sp);
    check(M._ec_market_verify_download(idx, sp, srcBytes.length) === 0,
      'WASM ec_market_verify_download passes valid signed cart');
    M._ec_market_set_dev_pubkey(0);
    M._ec_market_reset();
  }

  // ---- pure ASCII module files ----
  const files = [modulePath];
  for (const f of ['ember_console.js', 'ember_console_js.js']) {
    const p = path.join(repo, 'web', 'console', f);
    if (fs.existsSync(p) && !files.includes(p)) files.push(p);
  }
  for (const f of files) check(nonAsciiCount(f) === 0, 'pure ASCII: ' + path.relative(repo, f));

  console.log('last_ember: ' + gate.msPerTick.toFixed(3) + ' ms per tick, peak ' + gate.peak + ' units; fnv @600=' + hex8(gate.fnv[600]) + ' @1800=' + hex8(gate.fnv[1800]) + ' @3600=' + hex8(gate.fnv[3600]) + '; hello @120=' + hex8(helloFnv));
  if (gate.msPerTick > 2) console.log('WARNING: ' + gate.msPerTick.toFixed(3) + ' ms per tick is over 2 ms');
  console.log(checks + ' checks, ' + failures + ' failed');
  console.log('console_abi_test: ' + (failures ? 'FAIL' : 'PASS'));
  return failures ? 1 : 0;
}

main().then((code) => process.exit(code), (e) => { console.log('FAIL exception: ' + (e && e.stack || e)); process.exit(1); });
