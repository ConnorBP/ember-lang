#!/usr/bin/env node
// cart_image_web_test.cjs [REPO] [MODULE.js] [--quick]: the compiled form of a game in the web module (console/core/cart_image.hpp, ec_image_*), which the page keeps from one visit
// to the next (web/console/page_load.js, EP.Load.made).
//   1. every bundled game, Market game and example: started from its image it gives the same messages and, tick by tick on the interpreter and compiled to WebAssembly, the same
//      picture, display block, light, sound, log, saves and units as from its text; the image made in the smallest pieces beside the running game is the one made at once, and
//      the same to the byte when everything lies elsewhere in memory (so no address of one visit is in it);
//   2. a hot swap onto a game that came from its image (the editor) keeps, adds and resets what it does onto one from its text, and runs the same;
//   3. an image is used for one load, for the same text only, and only whole: cut short, longer, a byte changed anywhere, another game's: the text is compiled, and the game runs;
//   4. the reader behind those marks, on images damaged at random whose marks were made to fit: it refuses or starts a game, and the console is alive afterwards;
//   5. controls: an image whose mark of the text is made to fit another text IS taken (so it is the mark that keeps them apart), and one tick's difference is seen.
// Node only. Prints `cart_image_web_test: PASS` or exits 1. SKIP (exit 0) for a module without images.
'use strict';
const fs = require('fs');
const path = require('path');
const quick = process.argv.includes('--quick'), args = process.argv.slice(2).filter((a) => !a.startsWith('--'));
const ROOT = path.resolve(args[0] || path.join(__dirname, '..', '..')), MODULE = path.resolve(args[1] || path.join(ROOT, 'web', 'console', 'ember_console.js'));
let fails = 0, checks = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } return ok; };
const SCREEN = 160 * 144;
const games = [];
for (const [dir, kind] of [['console/carts', 'game'], ['console/examples', 'example'], ['console/examples/shaders', 'example']]) { const d = path.join(ROOT, dir); if (fs.existsSync(d)) for (const f of fs.readdirSync(d).sort()) if (f.endsWith('.ember')) games.push({ name: f.slice(0, -6), kind, src: fs.readFileSync(path.join(d, f)) }); }
{ const d = path.join(ROOT, 'market', 'carts'); if (fs.existsSync(d)) for (const n of fs.readdirSync(d).sort()) { const f = path.join(d, n, 'cart.ember'); if (fs.existsSync(f)) games.push({ name: 'market ' + n, kind: 'game', src: fs.readFileSync(f) }); } }

const mask = (i) => (i % 120 < 3 ? 64 : 0) | (i % 97 < 40 ? 2 : 0) | (i % 53 < 8 ? 16 : 0) | (i % 71 < 9 ? 1 : 0) | (i % 211 < 4 ? 32 : 0);
function hash(h, b) { for (let i = 0; i < b.length; i++) h = Math.imul(h ^ b[i], 16777619); return h >>> 0; }
function snap(M, rc) {
  const at = (p, n) => M.HEAPU8.subarray(p, p + n), fb = M._ec_framebuffer(), d = M._ec_display();
  const words = (p, n) => at(p, n * 4);
  const n = M._ec_audio_count(), log = M._ec_log_len(), out = [rc, M._ec_stat(1), M._ec_stat(4), M._ec_stat(11), M._ec_stat(12), hash(7, at(fb, SCREEN)), hash(7, at(d, 16)), hash(7, at(M._ec_light_plane(), SCREEN)), n, n ? hash(7, words(M._ec_audio_ptr(), n * 5)) : 0, hash(7, words(M._ec_saves(), M._ec_save_count())), log, hash(7, at(M._ec_log_ptr(), log))];
  M._ec_log_clear();
  return out.join(' ');
}
const diag = (M) => M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len());
function fresh(M, backend) { M._ec_set_backend(backend); M._ec_set_seed(5); const p = M._ec_saves(); M.HEAPU8.fill(0, p, p + M._ec_save_count() * 4); if (M._ec_blob_provide) for (let k = 0; k < 8; k++) M._ec_blob_provide(k, 0, 0, 0); M._ec_log_clear(); }
function load(M, src, image, flags) {
  if (image) { const p = M._ec_image_buffer(image.length); M.HEAPU8.set(image, p); }
  M.HEAPU8.set(src, M._ec_src_buffer(src.length));
  return M._ec_load(src.length, flags === undefined ? 1 : flags);
}
function run(M, n, from) { const out = []; for (let i = 0; i < n; i++) { const rc = M._ec_tick_ex(mask((from || 0) + i), 0, 0, 0, 0); out.push(snap(M, rc)); if (rc === 1) { M._ec_resume(); out.push(snap(M, 'r')); } } return out; }
const make = (M, ms) => { let n = 0, pieces = 0; while ((n = M._ec_image_step(ms)) === 0) { pieces++; if (ms === 0 && pieces < 40) M._ec_tick(0); } if (n < 0) return { bytes: null, pieces }; const p = M._ec_image_made(), bytes = Buffer.from(M.HEAPU8.slice(p, p + n)); M._ec_image_drop(); return { bytes, pieces }; };
const first = (a, b) => { const i = a.findIndex((x, k) => x !== b[k]); return i < 0 && a.length === b.length ? '' : 'record ' + i + ': ' + a[i] + ' | ' + b[i]; };
// the marks of ec_image_step's bytes, written once more: magic 8, length of the switches 8, mark of the text 8, the switches, mark of the body 8, the body
const M64 = (1n << 64n) - 1n;
function markOf(b) {
  let h = (0x9E3779B97F4A7C15n ^ BigInt(b.length)) & M64, i = 0;
  for (; i + 8 <= b.length; i += 8) { h = ((h ^ b.readBigUInt64LE(i)) * 0xFF51AFD7ED558CCDn) & M64; h ^= h >> 32n; }
  const t = Buffer.alloc(8); b.copy(t, 0, i); h = ((h ^ t.readBigUInt64LE(0)) * 0xC4CEB9FE1A85EC53n) & M64;
  return h ^ (h >> 29n);
}
const bodyAt = (b) => 24 + Number(b.readBigUInt64LE(8)) + 8;
const refit = (b, src) => { const c = Buffer.from(b), at = bodyAt(c); if (src) c.writeBigUInt64LE(markOf(src), 16); c.writeBigUInt64LE(markOf(c.subarray(at)), at - 8); return c; };

(async () => {
  const create = require(MODULE);
  let A = await create();
  if (typeof A._ec_image_step !== 'function') { console.log('cart_image_web_test: SKIP (this module keeps no images)'); process.exit(0); }
  let B = await create(), C = await create();
  C._ec_market_buffer(300001);   // (everything of C lies elsewhere)
  const images = new Map(); let bytes = 0, made = 0;
  for (const g of games) {
    const n = g.kind === 'example' ? (quick ? 4 : 16) : quick ? 40 : 150;
    fresh(A, 1); const rc = load(A, g.src), said = diag(A);
    if (rc < 0) continue;                       // (an example that is a part of a guide page and no game)
    const whole = make(A, 1e6).bytes;
    if (!check(!!whole, g.name + ': has an image')) continue;
    fresh(A, 1); load(A, g.src); const ra = run(A, n);
    fresh(C, 1); load(C, games[(games.indexOf(g) + 1) % games.length].src); load(C, g.src);
    const parts = make(C, 0);
    check(parts.pieces > 1 && parts.bytes && parts.bytes.equals(whole), g.name + ': made in ' + parts.pieces + ' pieces beside the running game, elsewhere in memory, it is the same to the byte');
    for (const backend of [1, 0]) {
      fresh(B, backend); const rb = load(B, g.src, whole);
      check(B._ec_image_used() === 1 && rb === rc && diag(B) === said, g.name + ': starts from its image with the same messages (' + rb + ', ' + rc + ')');
      if (backend === 0) B._ec_wasm_step(-1);
      const d = first(ra, run(B, n)); check(d === '', g.name + (backend ? ' on the interpreter' : ' compiled') + ' differs from its text at ' + d);
    }
    check(B._ec_image_step(5) === -1, g.name + ': a game that came from its image makes none');
    images.set(g.name, whole); bytes += whole.length; made++;
  }
  console.log('ok ' + made + ' games started from their images (' + (bytes >> 10) + ' KB)');
  check(made >= 29, 'every bundled game is among them (' + made + ')');

  // ---- 2. the editor: a hot swap ----
  let swaps = 0;
  for (const g of games.filter((x) => images.has(x.name) && x.kind === 'game')) {
    const text = g.src.toString('utf8'), other = Buffer.from(text + '\nglobal zz_new: i64 = 7;\nfn zz_f() -> i64 { return zz_new; }\n'), broken = Buffer.from(text + '\nfn zz( {\n');
    const go = (M, image) => { fresh(M, 1); load(M, g.src, image); const out = run(M, 20); out.push('broken ' + load(M, broken, null, 0) + ' ' + diag(M)); out.push(...run(M, 5, 20)); out.push('swap ' + load(M, other, null, 0) + ' ' + [7, 8, 9].map((k) => M._ec_stat(k)).join() + ' ' + diag(M)); out.push(...run(M, 20, 25)); out.push('back ' + load(M, g.src, null, 0) + ' ' + [7, 8, 9].map((k) => M._ec_stat(k)).join()); M._ec_reset(); out.push(...run(M, 10)); return out; };
    const a = go(A, null), b = go(B, images.get(g.name));
    const d = first(a, b); check(d === '', g.name + ': hot swaps onto the game from its image differ at ' + d); swaps++;
    if (quick && swaps >= 8) break;
  }
  console.log('ok hot swaps onto ' + swaps + ' games from their images');

  // ---- 3. only whole, only for its text, only once ----
  const g = games.find((x) => x.name === 'ember_pong'), image = images.get('ember_pong'), ref = (() => { fresh(A, 1); load(A, g.src); return run(A, 30); })();
  const refused = (what, im) => { fresh(B, 1); const rc = load(B, g.src, im); check(B._ec_image_used() === 0 && rc === 0 && first(ref, run(B, 30)) === '', what + ': the text is compiled, and the game is the same'); };
  fresh(B, 1); load(B, g.src, image); check(B._ec_image_used() === 1, 'the untouched image is used');
  refused('offered once, loaded twice', null);
  refused('cut short', image.subarray(0, image.length - 1)); refused('cut to its head', image.subarray(0, bodyAt(image))); refused('only some bytes', image.subarray(0, 10)); refused('one byte longer', Buffer.concat([image, Buffer.from([0])]));
  refused('of another game', images.get('hello')); refused('of zeros', Buffer.alloc(5000));
  { const c = Buffer.from(image); c[24] ^= 1; refused('of other switches', c); }
  let seed = 12345; const rnd = (n) => { seed = Math.imul(seed ^ (seed >>> 15), 2246822519) + 1 >>> 0; return seed % n; };
  for (let i = 0; i < (quick ? 20 : 200); i++) { const c = Buffer.from(image), at = rnd(c.length); c[at] ^= 1 << rnd(8); refused('bit changed at ' + at, c); }
  console.log('ok an image that does not fit is not used');

  // ---- 4. the reader alone ----
  {
    let read = 0, not = 0;
    for (let i = 0; i < (quick ? 100 : 1500); i++) {
      const from = i % 3 ? image : images.get('hello'), src = i % 3 ? g.src : games.find((x) => x.name === 'hello').src;
      let c = Buffer.from(from); const at = bodyAt(c);
      for (let k = 1 + rnd(4); k > 0; k--) c[at + rnd(c.length - at)] = rnd(256);
      if (rnd(10) === 0) c = c.subarray(0, at + 1 + rnd(c.length - at - 1));
      fresh(C, 1);
      try { const rc = load(C, src, refit(c)); if (C._ec_image_used()) read++; else not++; if (rc >= 0) for (let t = 0; t < 3; t++) if (C._ec_tick(0) === 1) break; }
      catch (e) { if (!(e instanceof WebAssembly.RuntimeError) && !/Aborted/.test(String(e))) throw e; if (!C._ec_image_used()) { check(false, 'the reader itself stopped the console: ' + e); } C = await create(); }   // (a made-up program may stop; the reader may not)
    }
    fresh(C, 1); { const rc = load(C, g.src), d = first(ref, run(C, 30)); check(rc === 0 && d === '', 'the console still runs its games after all of them (' + rc + ' ' + d + ')'); }
    console.log('ok the reader on damaged images: ' + not + ' refused, ' + read + ' read');
    check(not > 0 && read > 0, 'both happen (' + not + ', ' + read + ')');
  }

  // ---- 5. controls ----
  {
    const small = games.find((x) => x.name === 'hello').src, hello = Buffer.concat([small, Buffer.alloc(g.src.length - small.length, 10)]); fresh(B, 1);   // (the image holds the length of its text, too)
    check(load(B, hello, refit(image, hello)) === 0 && B._ec_image_used() === 1 && first(ref, run(B, 30)) === '', 'control: with the mark of the text made to fit, the other game comes up');
    fresh(B, 1); load(B, g.src, image); B._ec_tick(1); check(first(ref, run(B, 30)) !== '', 'control: one tick more is seen');
    fresh(A, 1); load(A, g.src); A._ec_image_step(0); load(A, hello); check(A._ec_image_step(1e6) < 4000, 'a game that is loaded while an image is made takes it away (the one made then is its own)');
  }
  console.log(checks + ' checks, ' + fails + ' failed');
  console.log('cart_image_web_test: ' + (fails ? 'FAIL' : 'PASS'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
