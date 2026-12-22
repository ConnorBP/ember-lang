#!/usr/bin/env node
// tl_summary.cjs <outdir of run_tl_host.sh> [--md]   SPIKE ONLY. For every cart and platform: the fastest time of each tick over the
// rounds, then its mean, median and p99 over the flythrough, and each against bt_flat of the same run. "typical" is the median over
// the rounds of each round's own median: what the loaded host really showed.
'use strict';
const fs = require('fs'), path = require('path');
const dir = process.argv[2], g = {};
for (const f of fs.readdirSync(dir)) { const m = /^(jit|wasm)_(.+)_(\d+)\.tsv$/.exec(f); if (!m) continue; const v = fs.readFileSync(path.join(dir, f), 'utf8').trim().split('\n').map((l) => l.split('\t').map(Number)); if (v.length !== 384) continue; ((g[m[1]] = g[m[1]] || {})[m[2]] = g[m[1]][m[2]] || []).push(v); }
const q = (a, p) => { const s = a.slice().sort((x, y) => x - y); return s[Math.min(s.length - 1, Math.floor(p * s.length))]; };
const res = {};
for (const p of Object.keys(g)) for (const c of Object.keys(g[p])) {
  const rs = g[p][c], best = rs[0].map((_, i) => Math.min(...rs.map((r) => r[i][2])));
  (res[p] = res[p] || {})[c] = { n: rs.length, mean: best.reduce((a, b) => a + b) / best.length, p50: q(best, 0.5), p99: q(best, 0.99), typ: q(rs.map((r) => q(r.map((t) => t[2]), 0.5)), 0.5), units: rs[0].reduce((a, t) => a + t[1], 0) / 384 };
}
for (const p of Object.keys(res)) {
  const b = res[p].bt_flat; console.log(`\n${p}: ${b ? b.n : '?'} rounds\n| cart | median ms | p99 ms | median / flat | p99 / flat | mean + ms | typical median | units |\n|---|---|---|---|---|---|---|---|`);
  for (const c of Object.keys(res[p]).sort((x, y) => res[p][x].mean - res[p][y].mean)) { const r = res[p][c]; console.log(`| ${c} | ${r.p50.toFixed(3)} | ${r.p99.toFixed(3)} | ${b ? (r.p50 / b.p50).toFixed(2) : ''} | ${b ? (r.p99 / b.p99).toFixed(2) : ''} | ${b ? (r.mean - b.mean).toFixed(3) : ''} | ${r.typ.toFixed(3)} | ${Math.round(r.units)} |`); }
}
