'use strict';
// words.cjs - what a person can read on the screen, tick by tick. Shared by first_minute_test.cjs.
// A game draws its words with text(), num() and numz(). openWords() loads a game in which these calls (and cursor(), camera() and textscale()) go
// through small wrappers that also write down what was drawn and where; the game itself is not changed. From that and from the finished picture:
//   g.words()   every string or number drawn in the last tick: { s, x, y, x2, y2, sc, cam, on, kept, whole, lost } (on = its letters; kept = those that
//               can be read; whole and lost = those that still have the colour they were drawn in, and those something was painted over)
//   g.lines()   the words that can still be read at the end of the tick, joined to lines: [{ s, x, y, x2 }]
//   g.reads(re) the line that matches, or null
//   g.tick(mask, axes), g.run(n, mask, every)   every(g) is called after each tick; a true answer stops the run
// ASCII only.
const fs = require('fs');
const path = require('path');
// the console's own letters (3 x 5 pixels, 15 bits each, the top left one highest)
const FONT = [.../\{([^}]*)\}/.exec(fs.readFileSync(path.join(__dirname, '..', '..', 'core', 'console_font.inc'), 'utf8'))[1].matchAll(/0x[0-9a-fA-F]+/g)].map((m) => parseInt(m[0], 16));
if (FONT.length !== 95) throw new Error('console_font.inc holds ' + FONT.length + ' letters');
const W = 160, H = 144;

// the game's text with the drawing calls renamed. Strings and comments stay as they are.
function wrapCalls(src) {
  const names = new Set(['text', 'num', 'numz', 'cursor', 'camera', 'textscale', 'color']);
  let out = '', i = 0;
  const n = src.length;
  while (i < n) {
    const c = src[i];
    if (c === '/' && src[i + 1] === '/') { const e = src.indexOf('\n', i); const j = e < 0 ? n : e; out += src.slice(i, j); i = j; continue; }
    if (c === '/' && src[i + 1] === '*') { const e = src.indexOf('*/', i + 2); const j = e < 0 ? n : e + 2; out += src.slice(i, j); i = j; continue; }
    if (c === '"') {
      if (src.startsWith('"""', i)) { const e = src.indexOf('"""', i + 3); const j = e < 0 ? n : e + 3; out += src.slice(i, j); i = j; continue; }
      let j = i + 1;
      while (j < n && src[j] !== '"') j += src[j] === '\\' ? 2 : 1;
      out += src.slice(i, j + 1); i = j + 1; continue;
    }
    if (/[A-Za-z_]/.test(c)) {
      let j = i + 1;
      while (j < n && /[A-Za-z0-9_]/.test(src[j])) j++;
      const w = src.slice(i, j);
      out += names.has(w) && /^\s*\(/.test(src.slice(j, j + 4)) && !/(\bfn\s+|[.:])$/.test(out.slice(-8)) ? 'fmw_' + w : w;
      i = j; continue;
    }
    out += c; i++;
  }
  return out;
}

const WRAPPERS = `
global fmw_cx: i64 = 0;
global fmw_cy: i64 = 0;
global fmw_s: i64 = 1;
global fmw_y: i64 = 0;
global fmw_x0: i64 = 0;
fn fmw_cursor(x: i64, y: i64) { cursor(x, y); fmw_y = y; fmw_x0 = x; }
fn fmw_camera(x: i64, y: i64) { camera(x, y); fmw_cx = x; fmw_cy = y; }
fn fmw_textscale(s: i64) { textscale(s); fmw_s = s; }
global fmw_pen: i64 = 7;
fn fmw_color(c: i64) { color(c); fmw_pen = c & 15; }
fn fmw_note(x: i64, x2: i64) { trace("~"); tracen(x); tracen(fmw_y); tracen(x2); tracen(fmw_s); tracen(fmw_cx); tracen(fmw_cy); tracen(fmw_pen); }
fn fmw_text(s: u8[]) -> i64 {
    let x: i64 = text("");
    let r: i64 = text(s);
    fmw_note(x, r);
    trace(s);
    for (let mut i: i64 = 0; i < s.len; i += 1) { if (s[i] as i64 == 10) { trace("^"); tracen(i); tracen(fmw_x0); fmw_y += 6 * fmw_s; } }
    return r;
}
fn fmw_num(v: i64) -> i64 { let x: i64 = text(""); let r: i64 = num(v); fmw_note(x, r); tracen(v); return r; }
fn fmw_numz(v: i64, w: i64) -> i64 { let x: i64 = text(""); let r: i64 = numz(v, w); fmw_note(x, r); tracen(v); trace("0"); tracen(w); return r; }
`;

const HEAD = /^@on_tick\s*fn\s+(\w+)\s*\(\s*\)\s*\{/m;

// o: { src, seed, saves: [[slot, value]], inject (Ember code at the head of every tick; fmw_t is the tick's number from 1), extra, online }
function openWords(M, o) {
  let src = wrapCalls(o.src);
  const m = HEAD.exec(src);
  if (!m) throw new Error('no tick in the game');
  src = src.replace(m[0], () => 'fn fmw_inner() {') + WRAPPERS + (o.extra || '') +
    '\nglobal fmw_t: i64 = 0;\n@on_tick\nfn fmw_tick() {\n    fmw_t += 1;\n    ' + (o.inject || '') + '\n    fmw_inner();\n}\n';
  const sp = M._ec_saves() >> 2;
  for (let i = 0; i < M._ec_save_count(); i++) M.HEAP32[sp + i] = 0;
  for (const [i, v] of (o.saves || [])) M.HEAP32[sp + i] = v;
  M._ec_saves_dirty();
  M._ec_set_bootloader_mode(0);
  M._ec_lb_reset(); M._ec_lb_clear_cart(); M._ec_lb_set_enabled(0);
  M._ec_shade_host(o.shaders ? 0 : 1);      // (1: the pictures the GPU would make are left out, which is most of the time)
  M._ec_set_limits(50000000, 50000000, 256);
  M._ec_set_seed(o.seed === undefined ? 7 : o.seed);
  M._ec_log_clear();
  const bytes = new TextEncoder().encode(src);
  const p = M._ec_src_buffer(bytes.length);
  if (!p) throw new Error('the game with its wrappers is too large');
  M.HEAPU8.set(bytes, p);
  const rc = M._ec_load(bytes.length, 1);
  if (rc !== 0) throw new Error('load failed rc ' + rc + ': ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()).slice(0, 300));
  let t = 0, log = '', memo = null;
  const fb = () => { const q = M._ec_framebuffer(); return M.HEAPU8.subarray(q, q + W * H); };

  function words() {
    if (memo) return memo;
    const L = log.split('\n'), out = [], pic = fb();
    for (let i = 0; i < L.length; i++) {
      if (L[i] !== '~' || i + 8 >= L.length + 1) continue;
      const v = L.slice(i + 1, i + 8).map(Number);
      let all = L[i + 8] === undefined ? '' : L[i + 8];
      i += 8;
      if (L[i + 1] === '0' && /^-?\d+$/.test(L[i + 2] || '')) {       // numz(value, width): zeros in front
        const neg = all[0] === '-', d = neg ? all.slice(1) : all;
        all = (neg ? '-' : '') + d.padStart(Number(L[i + 2]), '0');
        i += 2;
      }
      // a text of several lines: the log writes the breaks after it
      const rows = [], cuts = [];
      while (L[i + 1] === '^') { cuts.push([Number(L[i + 2]), Number(L[i + 3])]); i += 3; }
      let from = 0, x0 = v[0];
      for (const [at, back] of cuts) { rows.push([all.slice(from, at), x0]); from = at + 1; x0 = back; }
      rows.push([all.slice(from), x0]);
      rows.forEach(([s, x], r) => {
        const w = { s, x: x - v[4], y: v[1] + r * 6 * v[3] - v[5], sc: v[3], pen: v[6], cam: v[4] !== 0 || v[5] !== 0 };
        w.x2 = w.x + s.length * 4 * w.sc - w.sc; w.y2 = w.y + 5 * w.sc;
        look(w, pic);
        out.push(w);
      });
    }
    // a shadow (the same word a pixel or two beside) belongs to the word drawn over it
    out.forEach((a, i) => { a.shadow = out.some((b, j) => j !== i && a.s === b.s && Math.abs(a.x - b.x) <= 2 * a.sc && Math.abs(a.y - b.y) <= 2 * a.sc && (a.x !== b.x || a.y !== b.y) && (b.kept > a.kept || (b.kept === a.kept && j > i))); });
    memo = out;
    return out;
  }
  // which of its pixels can still be seen: a letter is kept when its strokes have one colour and the paper in it another
  function look(w, pic) {
    w.on = 0; w.kept = 0; w.off = 0; w.whole = 0; w.lost = 0;
    for (let c = 0; c < w.s.length; c++) {
      let ch = w.s.charCodeAt(c);
      if (ch >= 97 && ch <= 122) ch -= 32;
      const g = FONT[ch - 32] || 0;
      if (!g) continue;
      const ink = new Map(), paper = new Map();
      let n = 0, out = 0, pen = 0;
      for (let r = 0; r < 5; r++) for (let k = 0; k < 3; k++) {
        const x = w.x + (c * 4 + k) * w.sc, y = w.y + r * w.sc, on = (g >> (3 * (4 - r) + (2 - k))) & 1;
        if (x < 0 || y < 0 || x + w.sc > W || y + w.sc > H) { if (on) { out++; n++; } continue; }
        const q = pic[y * W + x] & 15;
        if (on) { n++; if (q === w.pen) pen++; ink.set(q, (ink.get(q) || 0) + 1); } else paper.set(q, (paper.get(q) || 0) + 1);
      }
      const top = [...ink.entries()].sort((a, b) => b[1] - a[1])[0] || [-1, 0];
      const same = paper.get(top[0]) || 0, papers = 15 - n;
      const ok = out === 0 && top[1] >= n * 0.85 && (papers === 0 || same < papers * 0.6);
      w.on++; if (out) w.off++;
      if (ok) w.kept++;
      const bare = papers === 0 || (paper.get(w.pen) || 0) < papers * 0.6;      // (a letter on a ground of its own colour is not seen)
      if (pen >= n * 0.85 && bare) w.whole++; else if (pen <= n * 0.3 || !bare) w.lost++;      // letters that still have their pen's colour, and letters painted over
    }
  }
  function lines() {
    const ok = words().filter((w) => w.on > 0 && !w.shadow && w.kept >= w.on * 0.7);
    const rows = [];
    for (const w of ok.slice().sort((a, b) => a.y - b.y || a.x - b.x)) {
      const r = rows.find((q) => q.y === w.y && q.sc === w.sc && w.x - q.x2 <= 16 * w.sc && w.x >= q.x2 - w.sc);
      if (r) { r.s += (w.x - r.x2 > 3 * w.sc && !/\s$/.test(r.s) ? ' ' : '') + w.s; r.x2 = Math.max(r.x2, w.x2); }
      else if (!rows.some((q) => q.s === w.s && Math.abs(q.x - w.x) <= 2 * w.sc && Math.abs(q.y - w.y) <= 2 * w.sc)) rows.push({ s: w.s, x: w.x, y: w.y, x2: w.x2, sc: w.sc });
    }
    for (const r of rows) r.s = r.s.toUpperCase().replace(/\s+/g, ' ').trim();
    return rows.filter((r) => r.s);
  }
  const g = {
    M,
    get t() { return t; },
    tick(mask, axes) {
      M._ec_log_clear();
      const a = axes || [0, 0, 0, 0];
      const rc2 = M._ec_tick_ex && axes ? M._ec_tick_ex(mask || 0, a[0], a[1], a[2], a[3]) : M._ec_tick(mask || 0);
      if (rc2 !== 0) throw new Error('tick ' + (t + 1) + ' rc ' + rc2 + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()).slice(0, 300));
      t++; memo = null;
      log = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
      return g;
    },
    run(n, mask, every) { for (let i = 0; i < n; i++) { g.tick(typeof mask === 'function' ? mask(i, g) : mask || 0); if (every && every(g, i)) return g; } return g; },
    press(mask, gap) { g.tick(mask); g.tick(mask); return g.run(gap === undefined ? 20 : gap, 0); },
    words, lines,
    reads(re) { return lines().find((l) => re.test(l.s)) || null; },
    fb: () => Uint8Array.from(fb()),
  };
  return g;
}
module.exports = { openWords, wrapCalls, FONT, W, H };
