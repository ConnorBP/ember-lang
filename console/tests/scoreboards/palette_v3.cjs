'use strict';
// Shared scoreboard overlay v3 (console/shared/scoreboard_v3.ember) in other palettes (plan_CART_PALETTES 2.2).
// The cart is console/tests/fixtures/scoreboard_v3_probe.ember (it sets one of six palettes from save slot 10) plus the overlay.
//   - on the console palette the v3 frame is the v2 frame, except the selected initial (dark on light) and a box round your own row
//   - on CAIRNLIGHT, HEATHLAND and PAPER every text colour the overlay draws has 4.5:1 or more against the colour behind it,
//     in each state (title hint, browse, offline, error, initials, retry, posted), read from the frame and the shown colours
//   - on PASTEL (no 7:1 pair exists: the documented limit) the board still draws and nothing traps
//   - controls: the v2 overlay on CAIRNLIGHT and PAPER fails the same contrast check; a v3 whose lb_c ignores palette_ui fails it
// module.exports.drive(M, H, root, n, state) is also what tools/display/palette_screens.cjs uses for the pictures.
const fs = require('fs');
const path = require('path');
const A = 16, B = 32, START = 64, SELECT = 128;
const PAL = ['console', 'CAIRNLIGHT', 'HEATHLAND', 'PAPER', 'PASTEL', 'SMOKE'];
const STATES = ['title', 'browse', 'offline', 'error', 'entry', 'retry', 'posted'];
const ENTRIES = [['ACE', 25000], ['MOS', 21800], ['BLK', 19040], ['EMB', 17000], ['ZED', 12100], ['KIT', 9800], ['AAA', 7400], ['PIX', 5200], ['OWL', 3100]];

function sources(root) {
  const probe = fs.readFileSync(path.join(root, 'console/tests/fixtures/scoreboard_v3_probe.ember'), 'utf8');
  return {
    v3: probe + '\n' + fs.readFileSync(path.join(root, 'console/shared/scoreboard_v3.ember'), 'utf8'),
    v2: probe + '\n' + fs.readFileSync(path.join(root, 'console/carts/last_ember/scoreboard.ember'), 'utf8'),
  };
}

const UI = {}; for (let i = 0; i < 16; i++) UI['ui' + i] = 'palette_ui(' + i + ')';

// a cart in palette n (0..5), driven to `state`
function drive(M, H, src, n, state) {
  const c = H.loadCart(M, { src, online: state !== 'offline', seed: 42, fields: UI });
  c.setSave(10, n);
  let s = c.run(3, 0);
  if (state === 'title') return { c, s };
  if (state === 'browse' || state === 'offline' || state === 'error') {
    s = c.tick(SELECT);
    if (state === 'browse') { c.setEntries(ENTRIES.map(([tag, score]) => ({ tag, score }))); c.setStatus(2); }
    if (state === 'error') c.setStatus(3);
    return { c, s: c.run(2, 0) };
  }
  c.tick(START); c.run(2, 0);                           // the run ends with 1234
  s = c.tick(SELECT);
  c.setEntries(ENTRIES.map(([tag, score]) => ({ tag, score }))); c.setStatus(2);
  s = c.run(12, 0);
  if (state === 'entry') return { c, s: c.tick(0) };
  s = c.tick(A); c.takeRequest();
  if (state === 'retry') { c.setStatus(3); c.tick(0); c.tick(0); s = c.run(2, 0); return { c, s }; }
  c.setMyRank(4); c.setStatus(2);                        // posted
  return { c, s: c.run(2, 0) };
}

function shown(M) { const p = M._ec_palette_rgba(); return M.HEAPU8.slice(p, p + 64); }
function lum(rgba, i) {
  const f = (v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); };
  return 0.2126 * f(rgba[i * 4]) + 0.7152 * f(rgba[i * 4 + 1]) + 0.0722 * f(rgba[i * 4 + 2]);
}
function contrast(rgba, a, b) { const x = lum(rgba, a), y = lum(rgba, b); return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05); }

// What each state draws as [text slot, background slot], named by the slot numbers of the source. A pair holds when the colours
// the frame really shows in its region come from the mapped slots and the two have 4.5:1.
//   region = [x, y, w, h]: every index in it must be one of the mapped slots of `slots`
const REGIONS = {
  title:   [{ r: [24, 130, 112, 9], slots: [0, 15, 14] }],
  browse:  [{ r: [7, 7, 146, 14], slots: [1, 13, 14, 15] }, { r: [10, 26, 140, 90], slots: [0, 2, 7, 12, 13, 14] }, { r: [7, 125, 146, 12], slots: [1, 6] }],
  offline: [{ r: [7, 7, 146, 14], slots: [1, 13, 6] }, { r: [10, 26, 140, 90], slots: [0, 6] }],
  error:   [{ r: [7, 7, 146, 14], slots: [1, 13, 10] }, { r: [10, 26, 140, 90], slots: [0, 6] }],
  entry:   [{ r: [11, 24, 138, 28], slots: [2, 11, 14, 13, 10, 1, 0, 5, 7, 12] }],
  retry:   [{ r: [12, 40, 136, 10], slots: [2, 7, 13, 10, 12] }],
  posted:  [{ r: [12, 25, 136, 10], slots: [2, 13, 14, 12, 10, 15] }, { r: [10, 40, 140, 80], slots: [0, 2, 7, 12, 13, 14, 15] }],
};
const PAIRS = {
  title: [[14, 0]], browse: [[13, 1], [14, 1], [15, 1], [14, 0], [13, 0], [12, 0], [7, 0], [6, 1]], offline: [[13, 1], [6, 1], [6, 0]],
  error: [[13, 1], [10, 1], [6, 0]], entry: [[14, 2], [13, 1], [0, 14], [7, 2], [13, 2], [12, 2], [5, 1]], retry: [[10, 2], [12, 2], [7, 2]],
  posted: [[12, 2], [13, 2], [14, 2], [15, 2], [13, 0], [14, 0], [12, 0], [7, 0]],
};

// the problems of one state: [] when every pair has 4.5:1 and every region holds only the mapped slots
function problems(M, c, s, state, mapped) {
  const out = [], rgba = shown(M), fb = c.fb();
  const ui = (k) => mapped ? s['ui' + k] : k;
  for (const [t, b] of PAIRS[state]) {
    const r = contrast(rgba, ui(t), ui(b));
    if (r < 4.5) out.push(state + ': slot ' + t + ' on ' + b + ' is ' + r.toFixed(2) + ':1');
  }
  if (mapped) {
    for (const g of REGIONS[state]) {
      const ok = new Set(g.slots.map(ui));
      const [x, y, w, h] = g.r;
      let bad = -1;
      for (let j = 0; j < h && bad < 0; j++) for (let i = 0; i < w; i++) { const v = fb[(y + j) * 160 + x + i]; if (!ok.has(v)) { bad = v; break; } }
      if (bad >= 0) out.push(state + ': region ' + g.r.join(',') + ' holds slot ' + bad + ' that is not one of its mapped slots');
    }
  }
  return out;
}

module.exports = async function run(ctx) {
  const { root, M, H, check } = ctx;
  const { v3, v2 } = sources(root);

  // console palette: v3 equals v2 but for the selected initial and your row's box
  {
    const diffs = {};
    for (const st of STATES) {
      const fa = drive(M, H, v3, 0, st).c.fb();                    // one module: read each frame before the next cart loads
      const fb = drive(M, H, v2, 0, st).c.fb();
      let x0 = 999, y0 = 999, x1 = -1, y1 = -1, n = 0;
      for (let i = 0; i < fa.length; i++) if (fa[i] !== fb[i]) { n++; const x = i % 160, y = (i / 160) | 0; x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y); }
      diffs[st] = { n, box: n ? [x0, y0, x1, y1] : null };
    }
    const same = STATES.filter((s) => !['entry', 'retry', 'posted'].includes(s)).every((s) => diffs[s].n === 0);
    check(same, 'console palette: the title hint, browse, offline and error frames of v3 equal v2 (' + JSON.stringify(diffs) + ')');
    const e = diffs.entry.box, p = diffs.posted.box;
    check(diffs.entry.n > 0 && e[0] >= 35 && e[2] <= 96 && e[1] >= 26 && e[3] <= 37, 'console palette: initials differ only in the six cells (selected initial dark on light) ' + JSON.stringify(e));
    check(diffs.posted.n > 0 && p[0] >= 11 && p[2] <= 149 && p[1] >= 41, 'console palette: the posted board differs only by the box round your own row ' + JSON.stringify(p));
  }

  // the readable palettes, every state
  for (const n of [1, 2, 3]) {
    const bad = [];
    for (const st of STATES) { const d = drive(M, H, v3, n, st); bad.push(...problems(M, d.c, d.s, st, true)); }
    check(bad.length === 0, PAL[n] + ': every text colour has 4.5:1 on its background in ' + STATES.length + ' states' + (bad.length ? ' [' + bad.join('; ') + ']' : ''));
  }
  // mid-fade: palette_ui follows the shown colours, so a fade does not trap and the board stays inside its slots
  {
    const d = drive(M, H, v3, 1, 'browse');
    const bad = problems(M, d.c, d.s, 'browse', true);
    check(bad.length === 0, 'CAIRNLIGHT, browse again after drawing: no region outside its mapped slots');
  }
  // the limit: no 7:1 pair on PASTEL, SMOKE; the board still draws every state
  for (const n of [4, 5]) {
    let drawn = 0;
    for (const st of STATES) { const d = drive(M, H, v3, n, st); if (d.c.fb().some((v) => v !== d.c.fb()[0])) drawn++; }
    check(drawn === STATES.length, PAL[n] + ' (documented limit): all ' + STATES.length + ' states draw without a trap');
  }

  // controls: the check bites on v2 and on a v3 with the mapping removed
  for (const n of [1, 3]) {
    let found = 0;
    for (const st of STATES) { const d = drive(M, H, v2, n, st); found += problems(M, d.c, d.s, st, false).length; }
    check(found > 0, 'control: the v2 overlay on ' + PAL[n] + ' fails the contrast check (' + found + ' pairs)');
  }
  {
    const unmapped = H.patchSource(v3, ['fn lb_c(slot: i64) { color(palette_ui(slot)); }', 'fn lb_c(slot: i64) { color(slot); }']);
    let found = 0;
    for (const st of STATES) { const d = drive(M, H, unmapped, 3, st); found += problems(M, d.c, d.s, st, true).length; }
    check(found > 0, 'control: a v3 whose lb_c ignores palette_ui fails the region check on PAPER (' + found + ' problems)');
  }
};
module.exports.drive = drive;
module.exports.sources = sources;
module.exports.PAL = PAL;
module.exports.STATES = STATES;
