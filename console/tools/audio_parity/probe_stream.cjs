#!/usr/bin/env node
'use strict';
// probe_stream.cjs: an isolated-event record stream for docs/planning/plan_NATIVE_AUDIO_PARITY.md, in the format
// of record_stream.cjs. One record per probe, probes SPACING ticks apart (default 120 = 2 s, so the compressor has
// released and no voice overlaps), so spectra, levels and envelopes compare per event class without stealing or
// overlap. The "game" probes are the classes LAST EMBER actually plays (counted from recorded streams); the
// "stress" probes are each oscillator at fixed pitches for band-limiting and aliasing.
//   node probe_stream.cjs --out probes.json [--spacing 120] [--set game|stress|all]
const fs = require('fs');
const argv = process.argv.slice(2);
function opt(name, dflt) { const i = argv.indexOf(name); return i >= 0 ? argv[i + 1] : dflt; }
const out = opt('--out', null);
const spacing = +opt('--spacing', '120');
const set = opt('--set', 'all');
if (!out) { console.error('usage: probe_stream.cjs --out probes.json [--spacing 120] [--set game|stress|all]'); process.exit(2); }

// name, wave, f0, f1, ms, vol, source (C = cart sound effect, M = music)
const GAME = [
  ['thunder', 4, 70, 40, 900, 11, 'C'],
  ['noise_step', 4, 180, 120, 30, 4, 'C'],
  ['noise_crash', 4, 1800, 300, 260, 10, 'C'],
  ['noise_burst', 4, 900, 220, 140, 8, 'C'],
  ['noise_tick', 4, 900, 500, 40, 3, 'C'],
  ['hat', 4, 9000, 9000, 25, 4, 'M'],
  ['snare', 4, 1400, 500, 90, 9, 'M'],
  ['kick_tri', 2, 140, 45, 80, 12, 'M'],
  ['bass_tri82', 2, 82, 82, 213, 10, 'M'],
  ['bass_tri147', 2, 147, 147, 213, 10, 'M'],
  ['lead_saw524', 3, 524, 524, 213, 5, 'M'],
  ['lead_saw1319', 3, 1319, 1319, 213, 5, 'M'],
  ['arp_pulse784', 1, 784, 784, 13, 4, 'M'],
  ['arp_pulse392', 1, 392, 392, 30, 4, 'M'],
  ['jump_sq', 0, 330, 660, 90, 7, 'C'],
  ['coin_pulse', 1, 1568, 1568, 40, 6, 'C'],
  ['tri_up', 2, 520, 1040, 110, 9, 'C'],
  ['sq_fall', 0, 392, 98, 600, 8, 'C'],
  ['tri_fall', 2, 880, 220, 180, 10, 'C'],
];
const STRESS = [];
const WN = ['sq', 'pulse', 'tri', 'saw'];
for (let w = 0; w < 4; w++) for (const f of [110, 440, 1760, 3520]) STRESS.push([WN[w] + f, w, f, f, 300, 15, 'C']);

const list = set === 'game' ? GAME : set === 'stress' ? STRESS : GAME.concat(STRESS);
const events = [], probes = [];
list.forEach((p, i) => {
  const tick = 30 + i * spacing;
  events.push([tick, tick, p[6] === 'M' ? 0 : 1, p[1], p[2], p[3], p[4], p[5]]);
  probes.push({ name: p[0], tick, wave: p[1], f0: p[2], f1: p[3], ms: p[4], vol: p[5], src: p[6] });
});
const ticks = 30 + list.length * spacing;
fs.writeFileSync(out, JSON.stringify({ cart: 'probes', set, spacing, ticks, events, probes }));
console.log(`${list.length} probes, ${ticks} ticks -> ${out}`);
