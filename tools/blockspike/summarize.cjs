#!/usr/bin/env node
// summarize.cjs <units.tsv> [skip]  -- reads console_run --units-out (tick, units, ms), leaves out the first <skip> loading
// ticks and prints one TSV line: ticks, units mean p50 p99 max, ms mean p50 p99 max, over8.3, over16.7.
'use strict';
const fs = require('fs');
const f = process.argv[2], skip = Number(process.argv[3] || 0);
const rows = fs.readFileSync(f, 'utf8').trim().split('\n').map((l) => l.split('\t').map(Number)).filter((r) => r[0] > skip);
const st = (a) => { const s = a.slice().sort((x, y) => x - y); const q = (p) => s[Math.min(s.length - 1, Math.floor(s.length * p))];
  return [a.reduce((x, y) => x + y, 0) / a.length, q(0.5), q(0.99), s[s.length - 1]]; };
const u = st(rows.map((r) => r[1])), m = st(rows.map((r) => r[2]));
console.log([rows.length, Math.round(u[0]), u[1], u[2], u[3], m[0].toFixed(4), m[1].toFixed(4), m[2].toFixed(4), m[3].toFixed(4),
  rows.filter((r) => r[2] > 8.3).length, rows.filter((r) => r[2] > 16.7).length].join('\t'));
