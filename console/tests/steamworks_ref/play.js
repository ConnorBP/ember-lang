'use strict';
// plays chambers on the reference simulation.  node play.js ID [map|solve|tries|all|trace NAME]
const { Sim, M, GW, GH, GN } = require('./sim.js'), { Map0 } = require('./map.js');
const NAMES = { A: M.GA, B: M.GB, C: M.GC };
function build(L) { const m = new Map0(); m.mirror = !!L.mirror; m.clay = L.clay || 0; m.digs = L.digs === undefined ? -1 : L.digs; L.build(m); m.init(); return m; }
// an action name: 'A','B','C' = valve; anything else is looked up in L.act = { name: ['dig',x,y] | ['clay',x,y] }
function act(s, L, name) {
  if (NAMES[name]) { if (!s.gates.some(q => q.mat === NAMES[name])) throw new Error('no gate ' + name); s.gate(NAMES[name]); return true; }
  const a = L.act[name]; if (!a) throw new Error(L.id + ': no action ' + name);
  const x = !L.mirror ? a[1] : a[0] === 'dig' ? 51 - a[1] : 50 - a[1];
  return (a[0] === 'dig' ? s.dig(x, a[2]) : s.putClay(x, a[2])) > 0;
}
function wait(s, w, log) {       // w = steps, 'rest' = until nothing has moved for 45 steps (at most 500), 'g0' = until goal 0 is met (at most 700)
  if (typeof w === 'string' && w[0] === 'g') { let n = 0; const go = s.goals[+w[1]], lim = w.length > 3 ? +w.slice(3) : go.tgt; while (n < 700 && !s.won && go.cur < lim) { s.step(); n++; if (log && s.events.length) log(s.t + ': ' + s.events.join(' ')); } return n; }
  let last = s.matHash(), quiet = 0, n = 0; const max = w === 'rest' ? 500 : w;
  while (n < max && !s.won) { s.step(); n++; if (log && s.events.length) log(s.t + ': ' + s.events.join(' ')); if (w === 'rest') { const h = s.matHash(); if (h === last) { if (++quiet >= 45) break; } else { quiet = 0; last = h; } } }
  return n;
}
// a sequence: ['A', 60, 'dig1', 'rest', ...]: names act, numbers and 'rest' wait; after the last one it waits 600 more steps
function play(L, seq, log) {
  const s = build(L); wait(s, 20, log);
  for (const q of seq) { if (s.won) break; if (typeof q === 'number' || q === 'rest' || /^g\d(>\d+)?$/.test(q)) wait(s, q, log); else { act(s, L, q); if (log) log(s.t + ': [' + q + ']'); wait(s, 6, log); } }
  let n = 0; while (!s.won && n < 600) { s.step(); n++; if (log && s.events.length) log(s.t + ': ' + s.events.join(' ')); }
  return s;
}
const goals = s => s.goals.map(g => g.kind + ' ' + g.cur + '/' + g.tgt).join('  ');
const press = s => { const out = []; for (let r = 0; r < s.rn; r++) if (!s.vent[r] && s.V[r] > 6) out.push('V' + s.V[r] + ':' + (s.P[r] / 16).toFixed(1)); return out.join(' '); };
module.exports = { build, act, wait, play, goals, press, NAMES };
if (require.main === module) {
  const all = require('./levels.js'), [id, what = 'all', nm] = process.argv.slice(2);
  for (const L of all) {
    if (id !== 'all' && L.id !== id && String(L.n) !== id) continue;
    console.log('=== ' + L.n + ' ' + L.name + ' (' + L.id + ')  clay ' + (L.clay || 0) + ' digs ' + (L.digs === undefined ? 'free' : L.digs));
    if (what === 'map' || what === 'all' && id !== 'all') { const s = build(L); console.log('    0         1         2         3         4         5\n    ' + '0123456789'.repeat(5) + '01'); s.text().forEach((r, y) => console.log(String(y).padStart(2) + '  ' + r)); const h = s.matHash(); for (let i = 0; i < 60; i++) s.step(); console.log(h === s.matHash() ? 'idle: at rest' : 'IDLE MOVES!'); }
    if (what === 'solve' || what === 'all') { const s = play(L, L.solution); console.log((s.won ? 'WIN  ' : 'LOSE!') + ' solution [' + L.solution.join(' ') + '] step ' + s.t + '  ' + goals(s) + '  clay used ' + s.clayUsed); if (!s.won) s.text().forEach((r, y) => console.log(String(y).padStart(2) + '  ' + r)); }
    if (what === 'tries' || what === 'all') for (const k in L.tries || {}) { const s = play(L, L.tries[k]); console.log((s.won ? 'WIN! ' : 'lose ') + ' try ' + k + ' [' + L.tries[k].join(' ') + ']  ' + goals(s) + '  ' + press(s)); }
    if (what === 'trace') { const seq = nm === 'solution' ? L.solution : (L.tries[nm] || nm.split(',').map(q => isNaN(q) ? q : +q)); const s = build(L); wait(s, 20); const dump = t => { console.log('--- ' + t + '  step ' + s.t + '  ' + goals(s) + '  ' + press(s)); s.text().forEach((r, y) => console.log(String(y).padStart(2) + '  ' + r)); }; for (const q of seq) { if (typeof q === 'number' || q === 'rest' || /^g\d(>\d+)?$/.test(q)) wait(s, q, e => console.log('  ' + e)); else { act(s, L, q); wait(s, 6); } dump(q); } wait(s, 600, e => console.log('  ' + e)); dump(s.won ? 'WON' : 'end'); }
  }
}
