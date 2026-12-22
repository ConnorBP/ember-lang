#!/usr/bin/env node
// fit_arm.cjs <calibration counts> <r2c device log> [counts to estimate]   SPIKE ONLY.
// Fits ms = a * instructions + b on the carts the ANS13 has run (mean_ms, median of its 3 runs) and applies the line to other
// carts' counts (arm_counts.sh). Prints the fit, each cart's error, the leave-one-out error, and the estimates.
'use strict';
const fs = require('fs');
const [cal, log, est] = process.argv.slice(2);
const read = (f) => fs.readFileSync(f, 'utf8').trim().split('\n').slice(1).map((l) => l.split(/\s+/)).map((c) => ({ n: c[0], l1d: +c[2], ins: +c[3], l2: +c[5] }));
const dev = {}; let cur = '';
for (const l of fs.readFileSync(log, 'utf8').split('\n')) { const m = /^== (\S+) run/.exec(l); if (m) cur = m[1]; const t = /mean_ms=([\d.]+) p50_ms=([\d.]+) p99_ms=([\d.]+)/.exec(l); if (t) (dev[cur] = dev[cur] || []).push([+t[1], +t[2], +t[3]]); }
const med = (a) => a.slice().sort((x, y) => x - y)[a.length >> 1];
const pts = read(cal).filter((r) => dev[r.n]).map((r) => ({ ...r, ms: med(dev[r.n].map((v) => v[0])) }));
const fit = (p) => { const n = p.length, x = p.map((q) => q.ins / 1e6), y = p.map((q) => q.ms), mx = x.reduce((a, b) => a + b) / n, my = y.reduce((a, b) => a + b) / n; const a = x.reduce((s, v, i) => s + (v - mx) * (y[i] - my), 0) / x.reduce((s, v) => s + (v - mx) ** 2, 0); return [a, my - a * mx]; };
const [a, b] = fit(pts);
console.log(`ms = ${a.toFixed(4)} * million instructions + ${b.toFixed(3)}`);
for (const p of pts) { const [c, d] = fit(pts.filter((q) => q !== p)), e = a * p.ins / 1e6 + b, o = c * p.ins / 1e6 + d; console.log(`${p.n.padEnd(20)} ${(p.ins / 1e6).toFixed(2)}M  device ${p.ms.toFixed(2)}  line ${e.toFixed(2)} (${((e / p.ms - 1) * 100).toFixed(1)}%)  left out ${o.toFixed(2)} (${((o / p.ms - 1) * 100).toFixed(1)}%)`); }
if (est) { const r = read(est), f = r.find((q) => q.n === 'bt_flat'); console.log('\ncart  Minstr  L1D misses  est. mean ms  against flat'); for (const q of r) console.log(`${q.n.padEnd(18)} ${(q.ins / 1e6).toFixed(2).padStart(6)} ${String(q.l1d).padStart(7)} ${(a * q.ins / 1e6 + b).toFixed(2).padStart(7)}  ${f ? 'x' + ((a * q.ins / 1e6 + b) / (a * f.ins / 1e6 + b)).toFixed(2) : ''}`); }
