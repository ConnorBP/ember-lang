#!/usr/bin/env node
'use strict';
// probe_stream.cjs: an isolated-event record stream for docs/planning/plan_NATIVE_AUDIO_PARITY.md, in the format
// of record_stream.cjs. One record per probe, probes SPACING ticks apart (default 120 = 2 s, so the compressor has
// released and no voice overlaps), so spectra, levels and envelopes compare per event class without stealing or
// overlap. The "game" probes are the classes LAST EMBER actually plays (counted from recorded streams); the
// "stress" probes are each oscillator at fixed pitches for band-limiting and aliasing.
//   node probe_stream.cjs --out probes.json [--spacing 120] [--set game|stress|all]
//   node probe_stream.cjs --slides --out slides.json [--mask]   the slide probe group of plan_MUSIC_SLIDE 9 (several records a probe;
//                      --mask strips the HOLD/SLIDE/glide bits, the control of that plan: every record plays as a plain note)
const fs = require('fs');
const argv = process.argv.slice(2);
function opt(name, dflt) { const i = argv.indexOf(name); return i >= 0 ? argv[i + 1] : dflt; }
const slides = argv.indexOf('--slides') >= 0, mask = argv.indexOf('--mask') >= 0;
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

if (slides) {
  // plan_MUSIC_SLIDE 9, probes 1 to 8 and 10 (9 is the vibrato of the gated stage S7). Records: [tick offset, wave, f0, f1, ms, vol,
  // HOLD, SLIDE, glide ms]. A probe's gap is the ticks until the next probe starts.
  const SQ = 0, PU = 1, TR = 2, SW = 3;
  const SL = [
    ['sl_tri_octave', 120, [[0, TR, 440, 440, 200, 9, 1, 0, 0], [12, TR, 440, 880, 300, 9, 0, 1, 60]]],
    ['sl_sq_chain', 120, [[0, SQ, 330, 330, 180, 8, 1, 0, 0], [11, SQ, 330, 494, 180, 8, 1, 1, 40], [22, SQ, 494, 440, 180, 8, 0, 1, 40]]],
    ['sl_saw_down', 120, [[0, SW, 660, 660, 250, 7, 1, 0, 0], [15, SW, 660, 392, 300, 7, 0, 1, 100]]],
    ['sl_pulse_hammer', 120, [[0, PU, 523, 523, 250, 8, 1, 0, 0], [15, PU, 523, 587, 250, 8, 0, 1, 0]]],
    ['sl_fallback_nohold', 120, [[0, TR, 440, 660, 300, 9, 0, 1, 60]]],
    ['sl_hold_timeout', 150, [[0, TR, 440, 440, 200, 9, 1, 0, 0], [40, TR, 440, 660, 300, 9, 0, 1, 60]]],
    ['sl_peak_change', 120, [[0, TR, 440, 440, 200, 8, 1, 0, 0], [12, TR, 440, 660, 300, 12, 0, 1, 60]]],
    ['sl_wave_mismatch', 120, [[0, TR, 440, 440, 200, 9, 1, 0, 0], [12, SW, 440, 660, 300, 9, 0, 1, 60]]],
    ['sl_tie', 300, [[0, TR, 392, 392, 1000, 9, 1, 0, 0], [60, TR, 392, 392, 1000, 9, 1, 1, 60], [120, TR, 392, 392, 1000, 9, 0, 1, 60]]],
  ];
  const evs = [], prs = [];
  let t0 = 30;
  for (const [name, gap, recs] of SL) {
    const rr = recs.map((r) => {
      const w = mask ? r[1] : (r[1] | (r[6] ? 8 : 0) | (r[7] ? 16 : 0) | (r[8] << 12));
      return { tick: t0 + r[0], rec: [w, r[2], r[3], r[4], r[5]], wave: r[1], f0: r[2], f1: r[3], ms: r[4], vol: r[5], hold: !!r[6], slide: !!r[7], glide: r[8] };
    });
    for (const r of rr) evs.push([r.tick, r.tick, 0].concat(r.rec));
    prs.push({ name, tick: t0, wave: rr[0].wave, f0: rr[0].f0, f1: rr[rr.length - 1].f1, ms: rr[0].ms, vol: rr[0].vol, src: 'M', records: rr });
    t0 += gap;
  }
  fs.writeFileSync(out, JSON.stringify({ cart: 'slide_probes', set: 'slides', mask: mask, ticks: t0, events: evs, probes: prs }));
  console.log(`${SL.length} slide probes${mask ? ' (flags masked)' : ''}, ${t0} ticks -> ${out}`);
  process.exit(0);
}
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
