'use strict';
// Shared harness for the Global Scoreboard specs (console/tests/scoreboards/<cart>.cjs).
// It drives a cart through the console ABI from node, with the leaderboards online or offline, and reads the cart's
// state through an instrumented tick (the tick head is wrapped, as the storm and mosskeep tests do).
//
//   const H = require('./harness.cjs');
//   const mod = await H.openModule(modulePath);
//   const cart = H.loadCart(mod, { src: H.readCart(root, 'last_ember'), online: true, seed: 42,
//                                  fields: { mode: 'g_mode' }, inject: 'if (frame() == 40) { g_score = 90; }' });
//   const s = cart.tick(mask);        // s.lb.open, s.lb.runOpen, s.lb.runScore, ..., s.mode (the cart's own fields)
//
// A field expression is Ember code that evaluates to an integer; wrap a bool with sbx_b(...).
// `inject` is Ember code that runs at the start of every tick, before the cart's own tick (it sees the cart's globals).
// `extra` is Ember code appended to the cart (helper functions the field expressions can call).
// `saves` is a list of [slot, value] that stand in the save before the cart starts (its @entry sees them).
const fs = require('fs');
const path = require('path');

const enc = new TextEncoder();
const BTN = { L: 1, R: 2, U: 4, D: 8, A: 16, B: 32, START: 64, SELECT: 128 };
const LB_FIELDS = [
  ['open', 'sbx_b(g_lb_open)'], ['runOpen', 'sbx_b(g_lb_run_open)'], ['runScore', 'g_lb_run_score'],
  ['runBoard', 'g_lb_run_board'], ['board', 'g_lb_board'], ['subWait', 'sbx_b(g_lb_sub_wait)'],
  ['sent', 'sbx_b(g_lb_sent)'], ['failed', 'sbx_b(g_lb_failed)'], ['runMode', 'sbx_b(g_lb_run_mode)'],
];
// both spellings of the tick head: console carts use "fn tick() {", glacier_slide and star_hopper "fn tick(){"
const HEADS = ['@on_tick\nfn tick() {', '@on_tick\nfn tick(){'];

function readCart(root, id) {
  const bundled = path.join(root, 'console', 'carts', id + '.ember');
  if (fs.existsSync(bundled)) return require('../cart_text.cjs').readCartFile(bundled);
  return fs.readFileSync(path.join(root, 'market', 'carts', id, 'cart.ember'), 'utf8');
}

function findHead(src) {
  const hits = [];
  for (const h of HEADS) {
    if (src.indexOf(h) >= 0) {
      if (src.indexOf(h) !== src.lastIndexOf(h)) throw new Error('the tick head is not unique: ' + JSON.stringify(h));
      hits.push(h);
    }
  }
  if (hits.length !== 1) throw new Error('cannot find exactly one @on_tick fn tick() head (found ' + hits.length + ')');
  return hits[0];
}

// wrap the cart's tick: inject, the cart's own tick, then a dump of the overlay's globals and the cart's fields
function instrument(src, fields, inject, withLb, extra) {
  const head = findHead(src);
  const all = (withLb ? LB_FIELDS : []).concat(Object.entries(fields || {}));
  const names = all.map((f) => f[0]);
  const body = all.map((f) => `    tracen(${f[1]});`).join('\n');
  const wrapper = `
${extra || ''}
fn sbx_b(v: bool) -> i64 { return v ? 1 : 0; }
fn sbx_inject() {
${inject ? '    ' + inject : ''}
}
fn sbx_dump() {
${body}
}
@on_tick
fn tick() { sbx_inject(); sbx_inner(); sbx_dump(); }
`;
  return { text: src.replace(head, 'fn sbx_inner() {') + wrapper, names };
}

async function openModule(modulePath) {
  const factory = require(path.resolve(modulePath));
  return factory();
}

function loadCart(M, opts) {
  const o = Object.assign({ online: false, seed: 42, fields: {}, inject: '', withLb: true, slug: 'ember_spark' }, opts);
  const ins = instrument(o.src, o.fields, o.inject, o.withLb, o.extra);

  // the market buffer is one shared block: pack several C strings into it and return their pointers
  function strs(list) {
    const us = list.map((s) => enc.encode(s));
    const p = M._ec_market_buffer(us.reduce((n, u) => n + u.length + 1, 0));
    const out = [];
    let off = 0;
    for (const u of us) { M.HEAPU8.set(u, p + off); M.HEAPU8[p + off + u.length] = 0; out.push(p + off); off += u.length + 1; }
    return out;
  }
  function saves() { const p = M._ec_saves() >> 2; return Array.from(M.HEAP32.subarray(p, p + M._ec_save_count())); }
  function setSave(i, v) { M.HEAP32[(M._ec_saves() >> 2) + i] = v; }

  // a fresh boot: no saves, the seed, leaderboards online or offline
  const sp = M._ec_saves() >> 2;
  for (let i = 0; i < M._ec_save_count(); i++) M.HEAP32[sp + i] = 0;
  for (const [i, v] of o.saves || []) M.HEAP32[sp + i] = v;
  M._ec_saves_dirty();
  M._ec_set_bootloader_mode(0);
  M._ec_lb_reset();
  M._ec_lb_clear_cart();
  M._ec_lb_set_enabled(o.online ? 1 : 0);
  if (o.online) {
    const sp2 = strs([o.slug, '']);
    if (M._ec_lb_set_cart(sp2[0], sp2[1], 100) !== 1) throw new Error('lb_set_cart failed');
  }
  M._ec_set_limits(50000000, 50000000, 256);
  M._ec_set_seed(o.seed);
  M._ec_log_clear();
  const bytes = enc.encode(ins.text);
  const p = M._ec_src_buffer(bytes.length);
  if (!p) throw new Error('source too large');
  M.HEAPU8.set(bytes, p);
  const rc = M._ec_load(bytes.length, 1);
  const diag = M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len());
  if (rc !== 0) throw new Error('load failed rc ' + rc + ': ' + diag);
  const errs = diag.split('\n').filter((r) => r && !r.startsWith('warn'));
  if (errs.length) throw new Error('diag records: ' + errs.join(' | '));
  M._ec_log_clear();

  let frame = 0;
  const cart = {
    M, names: ins.names, ops: null, diag,
    tick(mask) {
      const rc2 = M._ec_tick(mask || 0);
      if (rc2 !== 0) throw new Error('tick rc ' + rc2 + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
      frame++;
      const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
      M._ec_log_clear();
      const v = text.split('\n').filter((s) => s.length).map(Number);
      if (v.length !== ins.names.length) throw new Error('bad dump length ' + v.length + ' (want ' + ins.names.length + '): ' + text.slice(0, 200));
      const s = { lb: {} };
      const nLb = o.withLb ? LB_FIELDS.length : 0;
      for (let i = 0; i < v.length; i++) {
        if (i < nLb) s.lb[ins.names[i]] = (ins.names[i] === 'runScore' || ins.names[i] === 'runBoard' || ins.names[i] === 'board') ? v[i] : v[i] === 1;
        else s[ins.names[i]] = v[i];
      }
      s.frame = frame;
      return s;
    },
    // one tick, and what the cart traced in it, line by line (for a cart loaded without fields and with withLb: false)
    lines(mask) {
      if (M._ec_tick(mask || 0) !== 0) throw new Error('tick ' + frame + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
      frame++;
      const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
      M._ec_log_clear();
      if (text.includes('[log full]')) throw new Error('tick ' + frame + ': more was traced than the log holds');
      return text.split('\n').slice(0, -1);
    },
    // run n ticks with a fixed mask (or a function of the tick number); returns the last dump
    run(n, mask) {
      let s = null;
      for (let i = 0; i < n; i++) s = cart.tick(typeof mask === 'function' ? mask(i) : (mask || 0));
      return s;
    },
    fb() { const p = M._ec_framebuffer(); return M.HEAPU8.slice(p, p + 160 * 144); },
    fbHash() { return fnv1a(cart.fb()); },
    saves, setSave,
    // the pending host request: { type: 0 none | 1 fetch | 2 submit, board, tag, score }
    takeRequest() {
      const type = M._ec_lb_take_request();
      if (type !== 1 && type !== 2) return { type };
      return {
        type,
        board: M.UTF8ToString(M._ec_lb_req_board_ptr(), M._ec_lb_req_board_len()),
        tag: M.UTF8ToString(M._ec_lb_req_tag_ptr(), M._ec_lb_req_tag_len()),
        score: M._ec_lb_req_score(),
      };
    },
    // the host answers: 2 = ready, 3 = error (and 1 = busy, 0 = idle)
    setStatus(st) { M._ec_lb_set_status(st); },
    setEntries(list) {
      M._ec_lb_clear_entries();
      list.forEach((e, i) => { M._ec_lb_add_entry(i + 1, strs([e.tag])[0], e.score); });
    },
    setMyRank(r) { M._ec_lb_set_my_rank(r); },
    // hold a button for one tick, then release for gap ticks (btnp fires on the press)
    press(mask, gap) { const s = cart.tick(mask); if (gap) cart.run(gap, 0); return s; },
  };
  return cart;
}

// answers the pending request of a cart as the page or the handheld does, from the local server's own store (tools/market/leaderboards.cjs: no network).
// Returns what was asked, with the server's answer: { type, board, tag, score, status, body } (type 0: nothing was asked)
function serve(cart, store, slug) {
  const r = cart.takeRequest();
  if (r.type !== 1 && r.type !== 2) return r;
  const a = r.type === 1 ? { ok: true, status: 200, body: { entries: store.getEntries(slug, r.board, 20), rank: 0 } } : store.submitScore('198.18.0.1', slug, { tag: r.tag, board: r.board, score: r.score }, null);
  if (a.ok) { cart.setEntries(a.body.entries); if (r.type === 2) cart.setMyRank(a.body.rank); }
  cart.setStatus(a.ok ? 2 : 3);
  return Object.assign(r, { status: a.status, body: a.body, error: a.error });
}

function fnv1a(bytes) {
  let h = 2166136261 >>> 0;
  for (let i = 0; i < bytes.length; i++) { h ^= bytes[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}

// the fnv1a of a rectangle of a 160 x 144 frame (the run-end hint strip, for example)
function rectHash(fb, x, y, w, h) {
  const rows = [];
  for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) rows.push(fb[(y + j) * 160 + x + i]);
  return fnv1a(rows);
}

// The reference of a run-end hint check: the cart with the number of its `SELECT: SCORE n` hint replaced by a literal (`SEL: BOARD n` in the signed Market carts).
// The same calls draw at the same cursor, so a cart whose hint prints the right number draws the same strip as the
// reference and a cart that prints another number does not. Build it from the pristine source, never from a patched one.
function hintRef(src, n) {
  const re = /(text\("(?:SELECT: SCORE|SEL: BOARD) "\); num\()[^;]*(\);)/g;
  const hits = src.match(re) || [];
  if (hits.length !== 1) throw new Error('hintRef: the source must hold exactly one SELECT: SCORE hint (' + hits.length + ')');
  return src.replace(re, (m, a, b) => a + n + b);
}

// A negative control: patch a cart source (the text must be found exactly once, or the control is stale), run the
// check function on the patched cart, and report whether it failed (it must).
//   negativeControl(src, [from, to] | [[from, to], ...], (patchedSrc) => boolean /* true = the check passed */)
// returns true when the check FAILED on the patched cart, which is what a negative control wants.
function patchSource(src, patches) {
  const list = Array.isArray(patches[0]) ? patches : [patches];
  let out = src;
  for (const [from, to] of list) {
    const n = out.split(from).length - 1;
    if (n !== 1) throw new Error('negative control patch must match exactly once (' + n + '): ' + from.slice(0, 80));
    out = out.replace(from, () => to);
  }
  return out;
}
function negativeControl(src, patches, fn) {
  const patched = patchSource(src, patches);
  let passed;
  try { passed = fn(patched); } catch (e) { return !isCompileFailure('threw: ' + e.message); }   // a cart that does not compile is not a control
  return !passed;
}

// A control must make the check fail on behaviour. A patched cart that does not compile (loadCart throws "load failed"
// or "diag records") fails every check for the wrong reason, so such a failure never counts as a control biting.
function isCompileFailure(failure) { return /^threw: (load failed|diag records)/.test(failure); }
// the verdict on one negative control: it bites only when the check failed and no failure was a compile failure
function controlBites(result) { return !result.ok && !result.fails.some(isCompileFailure); }

// A check is a function (src, say) => void that calls say(ok, what) for each assertion. runCheck runs it and returns
// { ok, fails }; a trap or a thrown mismatch counts as a failure. Specs run each check on the real cart (it must
// pass) and, for the negative controls, on a patched cart (it must fail).
function runCheck(fn, src) {
  const fails = [];
  const say = (ok, what) => { if (!ok) fails.push(what); };
  try { fn(src, say); } catch (e) { fails.push('threw: ' + e.message); }
  return { ok: fails.length === 0, fails };
}

// the full ritual for one named check: it passes on the real cart, and fails on each patched cart
//   verify(check, id, name, fn, src, [{ name, patches }, ...])
function verify(check, name, fn, src, controls) {
  const r = runCheck(fn, src);
  check(r.ok, name + (r.ok ? '' : ' [' + r.fails.join('; ') + ']'));
  for (const c of controls || []) {
    const patched = patchSource(src, c.patches);
    const rc = runCheck(fn, patched);
    check(controlBites(rc), 'negative control: ' + c.name + ' makes "' + name + '" fail' + (rc.ok ? '' : ' (' + rc.fails[0] + ')'));
  }
}

module.exports = { serve, BTN, openModule, loadCart, readCart, instrument, patchSource, negativeControl, runCheck, controlBites, isCompileFailure, verify, fnv1a, rectHash, hintRef };
