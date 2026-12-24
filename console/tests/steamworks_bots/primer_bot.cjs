'use strict';
// primer_bot.cjs: plays a primer piece through the console ABI with real button masks (the cursor walks, A or B is pressed).
//   const { plan, play } = require('./primer_bot.cjs'); play(sess, piece, { gap, waitScale }) -> ticks used
// A piece's solution is the reference's own list: valve letters, action names of the piece (dig = A, clay = B at the cell), waits.
const path = require('path');
const { M } = require(path.join(__dirname, '..', 'steamworks_ref', 'sim.js'));
const { BTN } = require('./abi.cjs');
const NAMES = { A: M.GA, B: M.GB, C: M.GC };
const mx = (P, x, w) => (P.mirror ? 52 - x - w : x);
// the cell of the first gate of a letter, in the cart's own (mirrored) coordinates: the frame goes onto it
function gateCell(P, letter) {
  const { Map0 } = require(path.join(__dirname, '..', 'steamworks_ref', 'map.js'));
  const m = new Map0(); m.mirror = !!P.mirror; m.clay = P.clay || 0; m.digs = P.digs === undefined ? -1 : P.digs; P.build(m);
  const g = m.gates.find((q) => q.mat === NAMES[letter]);
  return [g.x, g.y];
}
// steps: { goto: [x, y], press: 'A' | 'B' } or { wait: ticks }
function plan(P, seq) {
  const out = [];
  for (const q of seq || P.solution) {
    if (typeof q === 'number') out.push({ wait: q * 2 });
    else if (q === 'rest') out.push({ wait: 160 });
    else if (/^g\d/.test(q)) out.push({ wait: 240 });      // a goal wait: a few seconds of play (the order test only needs the signs on the screen)
    else if (NAMES[q]) out.push({ goto: gateCell(P, q), press: 'A', valve: true });
    else { const a = P.act[q]; if (!a) throw new Error(P.id + ': no action ' + q); const x = !P.mirror ? a[1] : a[0] === 'dig' ? 51 - a[1] : 50 - a[1]; out.push({ goto: [x, a[2]], press: a[0] === 'dig' ? 'A' : 'B' }); }
  }
  return out;
}
function play(s, P, o) {
  o = o || {}; let n = 0; const t = (m) => { s.tick(m); n++; if (o.onTick) o.onTick(n); };
  for (const st of plan(P, o.seq)) {
    if (st.wait !== undefined) { for (let i = 0; i < st.wait; i++) t(0); continue; }
    let guard = 0; while ((s.s.cx !== st.goto[0] || s.s.cy !== st.goto[1]) && guard++ < 200) { const m = s.s.cx < st.goto[0] ? BTN.R : s.s.cx > st.goto[0] ? BTN.L : s.s.cy < st.goto[1] ? BTN.D : BTN.U; t(m); t(0); }
    for (let i = 0; i < (o.gap === undefined ? 20 : o.gap); i++) t(0);
    for (let i = 0; i < (st.press === 'B' || (st.press === 'A' && P.digs < 0 && !st.valve) ? 3 : 1); i++) t(BTN[st.press]); t(0);   // clay is placed while B is held (on the first tick of a step), a cut or a valve on the press for (let i = 0; i < (o.gap === undefined ? 20 : o.gap); i++) t(0);
  }
  return n;
}
// a solved piece shows its rule and waits for A: press it as soon as the box asks (a human would read it first)
function finish(s, k, max, onTick) { let n = 0; while (s.s.pz === k && n < (max || 1200)) { s.tick(s.s.pzEnd >= 80 ? BTN.A : 0); n++; if (onTick) onTick(n); if (s.s.pzEnd >= 80) { s.tick(0); n++; } } return n; }
module.exports = { plan, play, gateCell, finish };
