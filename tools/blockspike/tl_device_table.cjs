#!/usr/bin/env node
// tl_device_table.cjs <r3 log>   SPIKE ONLY. Each cart's ANS13 times (mean of the rounds' own figures) and its cost against bt_base and bt_flat.
'use strict';
const t = {}; let c = '';
for (const l of require('fs').readFileSync(process.argv[2], 'utf8').split('\n')) {
  const m = /^== (\S+) run/.exec(l); if (m) c = m[1];
  const v = /mean_ms=([\d.]+) p50_ms=([\d.]+) p99_ms=([\d.]+) max_ms=([\d.]+)/.exec(l); if (v) (t[c] = t[c] || []).push(v.slice(1).map(Number));
}
const avg = (n, i) => t[n].reduce((a, r) => a + r[i], 0) / t[n].length;
const b = avg('bt_base', 0), f = [0, 1, 2].map((i) => avg('bt_flat', i));
console.log('| cart | mean | p50 | p99 | worst tick, each run | p50 / flat | p99 / flat | mean over bt_base |\n|---|---|---|---|---|---|---|---|');
for (const n of Object.keys(t)) console.log(`| ${n} | ${avg(n, 0).toFixed(2)} | ${avg(n, 1).toFixed(2)} | ${avg(n, 2).toFixed(2)} | ${t[n].map((r) => r[3].toFixed(2)).join(', ')} | ${(avg(n, 1) / f[1]).toFixed(2)} | ${(avg(n, 2) / f[2]).toFixed(2)} | ${(avg(n, 0) - b).toFixed(2)} |`);
