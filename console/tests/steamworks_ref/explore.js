'use strict';
// plays EVERY order of a chamber's actions (valves up to L.twice times, digs and clay once), with short and long waits.
// node explore.js ID [depth] [waits]: prints how many plays win, the shortest winners and the winning first moves
const { build, act, NAMES } = require('./play.js'); const { M } = require('./sim.js');
function run(s, n) { let last = s.matHash(), quiet = 0; for (let i = 0; i < n && !s.won; i++) { s.step(); const h = s.matHash(); if (h === last) { if (++quiet > 60 && n > 200) break; } else { quiet = 0; last = h; } } }
function explore(L, depth, waits, cap) {
  const names = [...new Set([...(L.gatesUsed || []), ...Object.keys(L.act || {})])]; const base = build(L); for (let i = 0; i < 20; i++) base.step();
  const res = { plays: 0, wins: [], seen: new Set() }; const t0 = Date.now();
  const rec = (s, seq, used, d) => {
    if (s.won) { res.plays++; res.wins.push(seq); return; }
    if (d === depth || Date.now() - t0 > cap) { res.plays++; if (Date.now() - t0 > cap) res.capped = true; const e = s.clone(); run(e, 500); if (e.won) res.wins.push([...seq, '(wait)']); return; }
    let any = false;
    for (const nm of names) {
      const lim = NAMES[nm] ? (L.twice || 2) : 1; if ((used[nm] || 0) >= lim) continue;
      const c = s.clone(); if (!act(c, L, nm)) continue; any = true;
      for (const w of waits) {
        const e = c.clone(); run(e, w); const h = e.matHash() + ':' + Object.entries(used).join() + nm + ':' + e.goals.map(g => g.work).join(); if (res.seen.has(h) && waits.length > 1) continue; res.seen.add(h);
        rec(e, [...seq, nm + (waits.length > 1 ? '~' + w : '')], { ...used, [nm]: (used[nm] || 0) + 1 }, d + 1);
      }
    }
    if (!any) { res.plays++; const e = s.clone(); run(e, 500); if (e.won) res.wins.push([...seq, '(wait)']); }
  };
  rec(base, [], {}, 0); return res;
}
module.exports = { explore };
if (require.main === module) {
  const all = require('./levels.js'), [id, depth, waits, cap] = process.argv.slice(2);
  for (const L of all) if (id === 'all' || L.id === id || String(L.n) === id) {
    const r = explore(L, +(depth || L.depth || 4), (waits || '10,150').split(',').map(Number), +(cap || 60000));
    const strip = q => q.map(x => x.replace(/~\d+/, '')).filter(x => x !== '(wait)').join(' '); const orders = new Map(); for (const w of r.wins) orders.set(strip(w), (orders.get(strip(w)) || 0) + 1);
    console.log(L.n + ' ' + L.id + ': plays ' + r.plays + (r.capped ? ' (capped)' : '') + ', wins ' + r.wins.length + ' (' + (100 * r.wins.length / r.plays).toFixed(1) + '%), different winning orders ' + orders.size);
    [...orders.entries()].sort((a, b) => a[0].split(' ').length - b[0].split(' ').length).slice(0, 14).forEach(o => console.log('   ' + o[0] + '   x' + o[1]));
  }
}
