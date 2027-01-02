'use strict';
// Drives a LAST EMBER source through the console ABI from node, with a read-only state dump appended.
const fs = require('fs');
const path = require('path');

const enc = new TextEncoder();
const MAXH = 8;
const DUMP_FIELDS = 16;
const PU_FIELDS = 11;

function instrument(src) {
  const head = '@on_tick\nfn tick() {';
  if (src.indexOf(head) < 0 || src.indexOf(head) !== src.lastIndexOf(head)) throw new Error('cannot find @on_tick fn tick()');
  const full = '    if (i < 0) { return; }';
  if (src.split(full).length !== 2) throw new Error('cannot find the full-slots return in add_haz');
  src = src.replace(full, '    if (i < 0) { bot_full += 1; return; }');
  const hasPu = src.includes('g_pu_next');
  const puDump = hasPu
    ? '    tracen(pu.kind); tracen(pu.x); tracen(pu.y); tracen(pu.t); tracen(g_pu_next); tracen(g_slow); tracen(g_slow_acc); tracen(g_shield); tracen(g_surge); tracen(g_flares_left); tracen(g_magnet);\n'
    : '';
  const dump = `
global bot_full: i64 = 0;
fn bot_b(v: bool) -> i64 { return v ? 1 : 0; }
fn bot_dump() {
    tracen(g_mode); tracen(g_t); tracen(g_py); tracen(g_vy); tracen(bot_b(g_ground)); tracen(bot_b(g_flared));
    tracen(g_heat); tracen(g_inv); tracen(g_speed); tracen(g_dist); tracen(g_next); tracen(g_kindle_next);
    tracen(g_score); tracen(bot_b(g_paused)); tracen(frame()); tracen(bot_full);
    for (let mut i: i64 = 0; i < MAXH; i += 1) {
        tracen(hz[i].kind); tracen(hz[i].x); tracen(hz[i].y); tracen(hz[i].vy); tracen(hz[i].w); tracen(hz[i].t);
    }
${puDump}}
@on_tick
fn tick() { bot_tick_inner(); bot_dump(); }
`;
  return src.replace(head, 'fn bot_tick_inner() {') + dump;
}

function parseDump(text) {
  const v = text.split('\n').filter((s) => s.length).map(Number);
  const baseLen = DUMP_FIELDS + MAXH * 6;
  if (v.length !== baseLen && v.length !== baseLen + PU_FIELDS) throw new Error('bad dump length ' + v.length + ': ' + text.slice(0, 200));
  const s = {
    mode: v[0], t: v[1], py: v[2], vy: v[3], ground: v[4] === 1, flared: v[5] === 1, heat: v[6], inv: v[7],
    speed: v[8], dist: v[9], next: v[10], kindleNext: v[11], score: v[12], paused: v[13] === 1, frame: v[14], full: v[15], hz: [],
  };
  for (let i = 0; i < MAXH; i++) {
    const o = DUMP_FIELDS + i * 6;
    s.hz.push({ kind: v[o], x: v[o + 1], y: v[o + 2], vy: v[o + 3], w: v[o + 4], t: v[o + 5] });
  }
  if (v.length === baseLen + PU_FIELDS) {
    let any = false;
    for (let j = baseLen; j < v.length; j++) if (v[j] !== 0) { any = true; break; }
    if (any) {
      s.pu = {
        kind: v[baseLen], x: v[baseLen + 1], y: v[baseLen + 2], t: v[baseLen + 3], next: v[baseLen + 4],
        slow: v[baseLen + 5], slowAcc: v[baseLen + 6], shield: v[baseLen + 7], surge: v[baseLen + 8],
        flaresLeft: v[baseLen + 9], magnet: v[baseLen + 10],
      };
    }
  }
  return s;
}

function fnv1a(bytes) {
  let h = 2166136261 >>> 0;
  for (let i = 0; i < bytes.length; i++) { h ^= bytes[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}

async function openConsole(modulePath) {
  const factory = require(path.resolve(modulePath));
  const M = await factory();
  const api = {
    M,
    load(src) {
      const bytes = enc.encode(src);
      const p = M._ec_src_buffer(bytes.length);
      if (!p) throw new Error('source too large');
      M.HEAPU8.set(bytes, p);
      const rc = M._ec_load(bytes.length, 1);
      const diag = M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len());
      return { rc, diag };
    },
    clearSaves() { const p = M._ec_saves() >> 2; const n = M._ec_save_count(); for (let i = 0; i < n; i++) M.HEAP32[p + i] = 0; M._ec_saves_dirty(); },
    framebuffer() { const p = M._ec_framebuffer(); return M.HEAPU8.subarray(p, p + 160 * 144); },
    fbHash() { return fnv1a(api.framebuffer()); },
    cartSource(i) { const CT = require('../cart_text.cjs'); return CT.indented(CT.cartSource(M, i)); },
    // start a fresh run: clear saves, seed, load (instrumented)
    start(src, seed) {
      api.clearSaves();
      M._ec_set_limits(50000000, 50000000, 256);
      M._ec_set_seed(seed);
      M._ec_log_clear();
      const r = api.load(instrument(src));
      if (r.rc !== 0) throw new Error('load failed rc ' + r.rc + ': ' + r.diag);
      const errs = r.diag.split('\n').filter((row) => row && !row.startsWith('warn'));
      if (errs.length) throw new Error('diag records: ' + errs.join(' | '));
      M._ec_log_clear();
    },
    tick(mask) {
      const rc = M._ec_tick(mask);
      if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
      const text = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
      M._ec_log_clear();
      return parseDump(text);
    },
  };
  return api;
}

module.exports = { openConsole, instrument, parseDump, fnv1a, MAXH };
