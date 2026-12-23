'use strict';
// sweep.cjs: for each clay lump and each dig of a chamber's solution, tries EVERY other spot of the chamber in its place (the rest
// of the solution unchanged) on the reference simulation (the cart is held equal to it by diff.cjs) and counts the spots that still
// win. A chamber where a second spot wins is a chamber with a shortcut or a "guess"; the intended spot count is printed.
//   node console/tests/steamworks_bots/sweep.cjs [REPO] [--level N] [--gap 15] [--stride 1]
// Spots that change the same cells are one spot. Exit 1 when a clay/dig of a non-breather has more than --max (default 12) spots.
const path = require('path');
const argv = process.argv.slice(2);
const opt = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : d; };
const repo = path.resolve(argv.find((a, i) => !a.startsWith('--') && !['--level', '--gap', '--stride', '--max'].includes(argv[i - 1])) || path.join(__dirname, '..', '..', '..'));
const REF = path.join(repo, 'console/tests/steamworks_ref');
const { build, wait, act, NAMES } = require(path.join(REF, 'play.js'));
const { GW, GH, M } = require(path.join(REF, 'sim.js'));
const levels = require(path.join(REF, 'levels.js'));
const gap = +opt('--gap', 15), stride = +opt('--stride', 1), MAX = +opt('--max', 12);
const isWait = (q) => typeof q === 'number' || q === 'rest' || /^g\d/.test(q);
function playTo(L, seq, from, spot) {   // seq with `spot` = ['clay'|'dig', x, y] raw at index from
  const s = build(L); wait(s, 20);
  for (let k = 0; k < seq.length; k++) {
    const q = seq[k]; if (s.won) break;
    if (isWait(q)) { wait(s, q); continue; }
    if (k === from) { s.__sig = null; const before = s.g.slice(); (spot[0] === 'dig' ? s.dig(spot[1], spot[2]) : s.putClay(spot[1], spot[2])); let sig = ''; for (let i = 0; i < s.g.length; i++) if (s.g[i] !== before[i]) sig += i + ','; s.__sig = sig; }
    else act(s, L, q);
    wait(s, gap);
  }
  let n = 0; while (!s.won && n < 600) { s.step(); n++; }
  return s;
}
let bad = 0;
const sel = opt('--level') ? [+opt('--level')] : levels.map((l, i) => i + 1);
for (const n of sel) {
  const L = levels[n - 1];
  L.solution.forEach((q, k) => {
    if (isWait(q) || NAMES[q]) return;
    const a = L.act[q]; if (!a) return;
    const kind = a[0]; const mir = (x) => (!L.mirror ? x : kind === 'dig' ? 51 - x : 50 - x);
    const seen = new Set(); const wins = []; let tried = 0;
    for (let y = 1; y < GH - 1; y += stride) for (let x = 1; x < GW - 1; x += stride) {
      const s = playTo(L, L.solution, k, [kind, x, y]);
      if (!s.__sig || seen.has(s.__sig)) continue; seen.add(s.__sig); tried++;
      if (s.won) wins.push([x, y]);
    }
    const ok = L.breather || wins.length <= MAX;
    if (!ok) bad++;
    console.log((ok ? 'ok   ' : 'FAIL ') + 'L' + n + ' ' + L.id.padEnd(13) + q.padEnd(8) + kind + ' spots tried ' + tried + ' winning ' + wins.length + (wins.length && wins.length <= 14 ? '  ' + wins.map((w) => w.join(',')).join(' ') : ''));
  });
}
console.log(bad ? 'sweep: FAIL ' + bad : 'sweep: PASS');
process.exit(bad ? 1 : 0);
