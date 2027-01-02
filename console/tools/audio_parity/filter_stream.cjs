#!/usr/bin/env node
'use strict';
// filter_stream.cjs: turns a console_run --audio [--audio-mix] dump (lines "t,wave,f0,f1,ms,vol,M|C", "F,t,<24 ints>" for a tick that has
// filtered lanes, "X,t,<16 ints>" for a tick in which the reverb, glue and ducking table changed) into the record stream JSON of the audio
// parity tools: { ticks, events: [[tick, frame, musicFrom, w,...]], filters: {tick: [24]}, mixes: {tick: [16]} }.
//   node filter_stream.cjs DUMP.txt OUT.json [--ticks N]
const fs = require('fs');
const [dump, out] = process.argv.slice(2);
if (!dump || !out) { console.error('usage: filter_stream.cjs DUMP.txt OUT.json [--ticks N]'); process.exit(2); }
const nTicks = process.argv.includes('--ticks') ? +process.argv[process.argv.indexOf('--ticks') + 1] : 0;
const rows = new Map(), filters = {}, mixes = {};
let maxT = 0;
for (const line of fs.readFileSync(dump, 'utf8').split('\n')) {
  if (!line) continue;
  const p = line.split(',');
  if (p[0] === 'F') { filters[+p[1]] = p.slice(2).map(Number); continue; }
  if (p[0] === 'X') { mixes[+p[1]] = p.slice(2).map(Number); continue; }
  const t = +p[0];
  if (!(t >= 1)) continue;
  maxT = Math.max(maxT, t);
  const e = rows.get(t) || { cart: [], music: [] };
  (p[6] === 'M' ? e.music : e.cart).push(+p[1], +p[2], +p[3], +p[4], +p[5]);
  rows.set(t, e);
}
const events = [];
for (const t of [...rows.keys()].sort((a, b) => a - b)) {
  const e = rows.get(t);
  events.push([t, t, e.cart.length / 5, ...e.cart, ...e.music]);
}
fs.writeFileSync(out, JSON.stringify({ cart: 'filter_stream', ticks: nTicks || maxT, events, filters, mixes }));
console.log(`filter_stream: ${events.length} ticks with records, ${Object.keys(filters).length} with filters, ${Object.keys(mixes).length} changes of the mix -> ${out}`);
