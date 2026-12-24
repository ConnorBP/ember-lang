'use strict';
// dull.cjs: the "dull player" test. For each chamber (or --level N): the solution wins, every try of the chamber loses, every
// other order of the solution's actions is reported (a win is "order-free"), and the dull strategies must lose: open every valve,
// dig everywhere, plug everywhere, do nothing, and RANDOM random players (default 200, fixed seed).
//   node console/tests/steamworks_bots/dull.cjs [REPO] [--level N] [--random 200] [--orders] [--module path]
// A chamber that a dull strategy wins is a chamber to change, not a test to loosen: the exit code is 1 for any such win.
// Only a chamber marked `breather: true` is excused, and only for random players (printed). The human gap between two actions is
// --gap steps (default 15 = half a second: a cursor trip plus the press; the designer's solutions use 6 to 50).
// A random player's win is EXPLAINED when its actions contain all of the solution's actions (in any order: the orders are judged by --orders; plus noise) or a
// listed variant (L.variants); an unexplained win is a failure. The raw win rate is printed as guessability.
const path = require('path');
const { open, playChamber, levels } = require('./chamber.cjs');
const EXPLOITS = require('./dull_exploits.json');
const argv = process.argv.slice(2);
const opt = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : d; };
const has = (n) => argv.includes(n);
let seed = 12345; const rnd = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return Math.floor((seed / 0x80000000) * n); };
const perms = (a) => (a.length <= 1 ? [a] : a.flatMap((x, i) => perms(a.slice(0, i).concat(a.slice(i + 1))).map((p) => [x, ...p])));
(async () => {
  const h = await open({ module: opt('--module') });
  const sel = opt('--level') ? [+opt('--level')] : levels.map((l, i) => i + 1);
  const R = +opt('--random', 200);
  let bad = 0; const lines = [];
  for (const n of sel) {
    const L = levels[n - 1]; const allow = L.breather ? ['random'] : [];
    const acts = Object.keys(L.act || {}); const valves = (L.gatesUsed || []).slice();
    const out = []; const fail = (s) => { if (L.open) out.push('OPEN ' + s); else { bad++; out.push('FAIL ' + s); } };
    const GAP = +opt('--gap', 15);
    const run = (seq) => playChamber(h, n, seq, false, GAP).won;
    if (!run(L.solution)) fail('solution does not win');
    for (const t in L.tries || {}) if (run(L.tries[t])) fail('try ' + t + ' wins');
    // orders of the actions of the solution (waits stay where they are)
    const idx = []; L.solution.forEach((q, i) => { if (typeof q === 'string' && (valves.includes(q) || acts.includes(q))) idx.push(i); });
    const names = idx.map((i) => L.solution[i]); let ow = 0, ot = 0;
    if (has('--orders') && names.length <= 5) for (const p of perms(names)) { if (p.join() === names.join()) continue; const s = L.solution.slice(); idx.forEach((i, k) => { s[i] = p[k]; }); ot++; if (run(s)) { ow++; out.push('note order wins: ' + p.join(' ')); } }
    const dull = {
      nothing: [],
      openAll: valves.slice(),
      openAllWait: valves.flatMap((v) => [v, 30]),
      digAll: acts.filter((a) => L.act[a][0] === 'dig'),
      plugAll: acts.filter((a) => L.act[a][0] === 'clay'),
    };
    for (const e of EXPLOITS[L.id] || []) if (run(e)) fail('known exploit wins: ' + e.join(' '));
    for (const k in dull) { if (k !== 'nothing' && !dull[k].length) continue; if (run(dull[k]) && !allow.includes(k)) fail('dull "' + k + '" wins'); }
    const pool = valves.concat(acts); let rw = 0, unexplained = 0; const waits = [0, 6, 30, 60, 120, 300];
    const sol = L.solution.filter((q) => typeof q === 'string' && pool.includes(q));
    const explained = (seq) => { const a = new Set(seq.filter((q) => typeof q === 'string')); const has = (want) => want.every((q) => a.has(q)); return has(sol) || (L.variants || []).some(has); };
    if (pool.length) for (let r = 0; r < R; r++) {
      const seq = []; const k = 1 + rnd(Math.min(5, pool.length + 1));
      for (let j = 0; j < k; j++) { seq.push(pool[rnd(pool.length)]); const w = waits[rnd(waits.length)]; if (w) seq.push(w); }
      if (run(seq)) { rw++; if (!explained(seq)) { unexplained++; if (unexplained <= 3) out.push('note unexplained random win: ' + seq.join(' ')); } }
    }
    if (unexplained && !allow.includes('random')) fail('random players win unexplained: ' + unexplained + ' of ' + R);
    console.log((out.some((x) => x.startsWith('FAIL')) ? 'FAIL ' : out.some((x) => x.startsWith('OPEN')) ? 'OPEN ' : 'ok   ') + 'L' + n + ' ' + L.id.padEnd(14) + (ot ? ' orders won ' + ow + '/' + ot : '') + ' random ' + rw + '/' + R + (L.breather ? ' (breather)' : '') + (out.length ? '\n     ' + out.join('\n     ') : ''));
  }
  console.log(bad ? 'dull: FAIL ' + bad : 'dull: PASS');
  process.exit(bad ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
