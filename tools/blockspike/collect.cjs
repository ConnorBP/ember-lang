#!/usr/bin/env node
// collect.cjs <rawdir> [qemu.txt ...]  -- turns the run_host.sh / run_qemu.sh output into the markdown tables of RESULTS.md
// (units, time per platform, parity, verdict). Prints markdown to stdout.
'use strict';
const fs = require('fs'), path = require('path');
const raw = process.argv[2];
const qemuFiles = process.argv.slice(3);
const rd = (f) => (fs.existsSync(path.join(raw, f)) ? fs.readFileSync(path.join(raw, f), 'utf8') : null);
const vars = [];
for (const l of (rd('variants.txt') || '').trim().split('\n')) {
  const m = /^(\S+) K=(\d+) S=(\d+) L=(\d+) N=(\d+) P1=(\d+)/.exec(l);
  if (m && !vars.find((v) => v.id === m[1])) vars.push({ id: m[1], K: +m[2], S: +m[3], L: +m[4], N: +m[5], P1: +m[6] });
}
const order = (id) => id[0] + id.length;
vars.sort((a, b) => a.id[0].localeCompare(b.id[0]));
const st = (a) => { const s = a.slice().sort((x, y) => x - y); const q = (p) => s[Math.min(s.length - 1, Math.floor(s.length * p))];
  return { mean: a.reduce((x, y) => x + y, 0) / a.length, p50: q(0.5), p99: q(0.99), max: s[s.length - 1] }; };
const med = (a) => a.slice().sort((x, y) => x - y)[Math.floor(a.length / 2)];
const tsv = (f, skip) => { const t = rd(f); if (!t) return null; return t.trim().split('\n').map((l) => l.split('\t').map(Number)).filter((r) => r[0] > skip); };
const fx = (x, d) => (x === undefined || x === null || Number.isNaN(x) ? '-' : x.toFixed(d));
const num = (x) => (x === undefined ? '-' : Math.round(x).toLocaleString('en-US'));
for (const v of vars) {
  const runs = [1, 2, 3].map((r) => tsv(`jit_${v.id}_r${r}.tsv`, v.L)).filter(Boolean);
  v.jit = runs.map((rows) => ({ u: st(rows.map((x) => x[1])), m: st(rows.map((x) => x[2])), o83: rows.filter((x) => x[2] > 8.3).length, o167: rows.filter((x) => x[2] > 16.7).length, n: rows.length }));
  const log = rd(`jit_${v.id}_r1.log`) || '';
  v.trap = (/TRAP t(\d+) (.*)/.exec(log) || [])[1];
  v.entry = (/entry_units=(\d+)/.exec(log) || [])[1];
  v.world = (/LOG t0 (\d+)/.exec(log) || [])[1];
  v.fnvP1 = (/dump t=\d+ fnv=(\w+)/.exec(log) || [])[1];
  v.fnvEnd = (/ticks=\d+ max_units.* fnv=(\w+)/.exec(log) || [])[1];
  v.load = (/^load (\S+)/.exec(log) || [])[1];
  const il = rd(`interp_${v.id}.log`) || '';
  v.interp = { fnv: (/dump t=\d+ fnv=(\w+)/.exec(il) || [])[1], world: (/LOG t0 (\d+)/.exec(il) || [])[1] };
  const irows = tsv(`interp_${v.id}.tsv`, v.L);
  if (irows && runs[0]) {
    const j = runs[0];
    v.interp.unitsMatch = irows.every((r, i) => j[i] && j[i][1] === r[1]);
    v.interp.m = st(irows.map((r) => r[2]));
    v.interp.u = st(irows.map((r) => r[1]));
  }
  for (const tag of ['wasm', 'wasm2js']) { const t = rd(`${tag}_${v.id}.json`); v[tag] = t ? JSON.parse(t) : null; }
  v.qemu = {};
  for (const f of qemuFiles) for (const l of fs.readFileSync(f, 'utf8').split('\n')) {
    const m = /^(\S+) P1=(\d+) fnv=(\w+) max_units=(\d+) rc=(\d+)/.exec(l);
    if (m && m[1] === v.id) v.qemu = { fnv: m[3], maxu: +m[4], rc: +m[5], src: path.basename(f) };
  }
}
const out = [];
const P = (s) => out.push(s);
P('### Units (authoritative: host x64 JIT, run 1; every platform charges the same)\n');
P('| Variant | K | units/frame (mean) | tick mean | p50 | p99 | max | entry_units | fits 1M | p99 <= 500k |');
P('|---|---|---|---|---|---|---|---|---|---|');
for (const v of vars) {
  const j = v.jit[0]; if (!j) continue;
  P(`| ${v.id} | ${v.K} | ${num(j.u.mean * v.K)} | ${num(j.u.mean)} | ${num(j.u.p50)} | ${num(j.u.p99)} | ${num(j.u.max)} | ${num(+v.entry)} | ${v.trap ? 'TRAP at tick ' + v.trap : (j.u.max < 1000000 ? 'yes' : 'NO')} | ${v.trap ? 'n/a' : (j.u.p99 <= 500000 ? 'yes' : 'NO')} |`);
}
const timeTable = (title, get, note) => {
  P(`\n### ${title}\n`); if (note) P(note + '\n');
  P('| Variant | K | ticks | ms/tick mean | p50 | p99 | max | >8.3 ms | >16.7 ms | ms/frame | fps if every tick ran at this speed | load ms |');
  P('|---|---|---|---|---|---|---|---|---|---|---|---|');
  for (const v of vars) { const r = get(v); if (!r) continue; P(`| ${v.id} | ${v.K} | ${r.n} | ${fx(r.mean, 3)} | ${fx(r.p50, 3)} | ${fx(r.p99, 3)} | ${fx(r.max, 3)} | ${r.o83} | ${r.o167} | ${fx(r.mean * v.K, 2)} | ${r.mean > 0 ? fx(Math.min(60 / v.K, 1000 / (r.mean * v.K)), 1) : '-'} | ${r.load === undefined ? '-' : fx(r.load, 0)} |`); }
};
timeTable('Time: host x64 JIT (median of 3 runs, pinned `taskset -c 3`, two laps)', (v) => {
  if (!v.jit.length) return null;
  const f = (k) => med(v.jit.map((j) => j.m[k]));
  return { n: v.jit[0].n, mean: f('mean'), p50: f('p50'), p99: f('p99'), max: Math.max(...v.jit.map((j) => j.m.max)), o83: med(v.jit.map((j) => j.o83)), o167: med(v.jit.map((j) => j.o167)) };
}, 'Recorded only (a sanity check). The host was heavily loaded (see the environment section), so read these as upper bounds.');
timeTable('Time: host x64 ThinIR interpreter (proxy for the web; the first pose tick only)', (v) => v.interp.m ? { n: v.interp.m ? tsv(`interp_${v.id}.tsv`, v.L).length : 0, ...v.interp.m, o83: 0, o167: 0 } : null);
timeTable('Time: web wasm under node (warm lap, cold reload, measured lap, two laps total)', (v) => v.wasm && !v.wasm.trap ? { n: v.wasm.ticks, ...v.wasm.ms, o83: v.wasm.over8_3, o167: v.wasm.over16_7, load: v.wasm.load_ms } : (v.wasm ? { n: v.wasm.ticks, mean: NaN, p50: NaN, p99: NaN, max: NaN, o83: 0, o167: 0 } : null));
timeTable('Time: web wasm2js under node (up to the first pose tick only; recorded, not a gate)', (v) => v.wasm2js ? { n: v.wasm2js.ticks, ...v.wasm2js.ms, o83: v.wasm2js.over8_3, o167: v.wasm2js.over16_7, load: v.wasm2js.load_ms } : null);
P('\n### Parity (world FNV, framebuffer FNV at the first pose tick P1, units of every tick up to P1)\n');
P('| Variant | P1 tick | world FNV (JIT) | P1 fnv JIT | interp | wasm | wasm2js | aarch64 JIT (QEMU) | units JIT vs interp |');
P('|---|---|---|---|---|---|---|---|---|');
const mk = (a, b) => (b === undefined ? 'not run' : (a === b ? 'MATCH' : 'DIFF ' + b));
for (const v of vars) {
  const wh = (t) => (v[t] && v[t].hashes && v[t].hashes[0] ? v[t].hashes[0].split(':')[1] : undefined);
  P(`| ${v.id} | ${v.P1} | ${v.world || '-'} | ${v.fnvP1 || '-'} | ${mk(v.fnvP1, v.interp.fnv)} | ${mk(v.fnvP1, wh('wasm'))} | ${mk(v.fnvP1, wh('wasm2js'))} | ${v.qemu.fnv ? mk(v.fnvP1, v.qemu.fnv) + ' (' + v.qemu.src + ')' : 'not run'} | ${v.interp.unitsMatch === undefined ? '-' : (v.interp.unitsMatch ? 'MATCH' : 'DIFF')} |`);
}
P('\nWorld FNV per platform (the cart traces it in `@entry`): ' + vars.map((v) => `${v.id}: jit ${v.world}, interp ${v.interp.world}, wasm ${(v.wasm && /(\d{6,})/.exec(v.wasm.log) || [])[1]}`).slice(0, 1).join('') + ' (every variant gets the same value; see data/parity.tsv).');
P('\n### Verdict inputs\n');
P('| Variant | fps (60 / K) | units gate (max < 1M, p99 <= 500k) | wasm p99 <= 4 ms | wasm p99 ms | projected ANS13 ms/tick at p99 units x 2.7..11 ns (NOT measured) |');
P('|---|---|---|---|---|---|');
for (const v of vars) {
  const j = v.jit[0]; if (!j) continue;
  const ug = !v.trap && j.u.max < 1000000 && j.u.p99 <= 500000;
  const wp = v.wasm && !v.wasm.trap ? v.wasm.ms.p99 : undefined;
  P(`| ${v.id} | ${fx(60 / v.K, 1)} | ${v.trap ? 'TRAP' : (ug ? 'pass' : 'FAIL')} | ${wp === undefined ? '-' : (wp <= 4 ? 'pass' : 'FAIL')} | ${fx(wp, 2)} | ${fx(j.u.p99 * 2.7e-6, 1)} .. ${fx(j.u.p99 * 11e-6, 1)} |`);
}
console.log(out.join('\n'));
