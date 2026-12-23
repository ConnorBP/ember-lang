#!/usr/bin/env node
'use strict';
// console/tests/music_balance_test.cjs - Fast deterministic tests for tools/music_balance.cjs (PR #108, S2).
// Runs cleanly with just Node 22 (no native binaries required).

const assert = require('assert');
const path = require('path');
const mb = require(path.resolve(__dirname, '../../tools/music_balance.cjs'));
const dsp = require(path.resolve(__dirname, '../tools/audio_parity/dsp.cjs'));

let failed = 0;
function check(name, fn) {
  try {
    const info = fn();
    console.log('ok ' + name + (info ? ' ' + info : ''));
  } catch (e) {
    failed++;
    console.log('FAIL ' + name + ': ' + (e && e.message ? e.message : e));
  }
}

const RATE = 22050;
const M = mb.loadMusicKit();
const fm = mb.loadFilterModules();
const shared = {
  tables: mb.buildWaveTables(RATE),
  noise: mb.makeNoiseBuffer(RATE),
  fm,
};

check('highpass2_attenuates_82hz_passes_440hz', () => {
  const n = RATE;
  const lo = new Float32Array(n);
  const hi = new Float32Array(n);
  for (let i = 0; i < n; i++) {
    lo[i] = Math.sin((2 * Math.PI * 82 * i) / RATE);
    hi[i] = Math.sin((2 * Math.PI * 440 * i) / RATE);
  }
  const loOut = mb.highpass2(lo, 200, RATE);
  const hiOut = mb.highpass2(hi, 200, RATE);
  const loDrop = dsp.db(dsp.rms(loOut, 2000, n) / dsp.rms(lo, 2000, n));
  const hiDrop = dsp.db(dsp.rms(hiOut, 2000, n) / dsp.rms(hi, 2000, n));
  assert(loDrop < -13, `expected 82 Hz drop < -13 dB, got ${loDrop.toFixed(2)}`);
  assert(hiDrop > -1.0, `expected 440 Hz drop > -1 dB, got ${hiDrop.toFixed(2)}`);
  return `(82Hz=${loDrop.toFixed(1)}dB, 440Hz=${hiDrop.toFixed(1)}dB)`;
});

check('linear_lane_decomposition_exact', () => {
  const opts = { carts: ['cinder_run'], tunes: ['chase'], bars: 2, rate: RATE, fq: 1, dry: false, noComp: false, includeCues: false, cartsDir: path.resolve(__dirname, '../carts') };
  const { tunes } = mb.extractTunes(M, opts);
  assert.strictEqual(tunes.length, 1);
  const seq = mb.sequenceSection(M, tunes[0].tune, 0, 2);
  const r = mb.renderSectionEvents(seq.eventsByTick, seq.totalTicks, shared, opts);
  let maxErr = 0;
  for (let i = 0; i < r.bodyFrames; i++) {
    const sum = r.rawLanes[0][i] + r.rawLanes[1][i] + r.rawLanes[2][i] + r.rawLanes[3][i];
    const err = Math.abs(sum - r.rawMix[i]);
    if (err > maxErr) maxErr = err;
  }
  assert(maxErr < 1e-6, `lane sum residual too high: ${maxErr}`);
  return `(maxErr=${maxErr.toExponential(2)})`;
});

check('wasm_filter_changes_cinder_run_bass_overtones', () => {
  const opts = { carts: ['cinder_run'], tunes: ['chase'], bars: 2, rate: RATE, fq: 1, dry: false, noComp: false, includeCues: false, cartsDir: path.resolve(__dirname, '../carts') };
  const { tunes } = mb.extractTunes(M, opts);
  const seq = mb.sequenceSection(M, tunes[0].tune, 0, 2);
  const rF = mb.renderSectionEvents(seq.eventsByTick, seq.totalTicks, shared, opts);
  const rD = mb.renderSectionEvents(seq.eventsByTick, seq.totalTicks, shared, Object.assign({}, opts, { dry: true }));
  assert.strictEqual(rF.filtersUsed[1], 0, 'expected howl filter (script 0) on bass lane');
  const aF = mb.analyzeRender(rF, RATE);
  const aD = mb.analyzeRender(rD, RATE);
  assert(aF.bassOvertonePct > aD.bassOvertonePct + 5, `expected howl drive to raise bass>=200Hz: flt=${aF.bassOvertonePct} dry=${aD.bassOvertonePct}`);
  return `(dry=${aD.bassOvertonePct.toFixed(1)}% -> howl=${aF.bassOvertonePct.toFixed(1)}%)`;
});

check('determinism_and_metrics_invariants', () => {
  const opts = {
    carts: ['cinder_run', 'ridge_run'],
    tunes: [],
    bars: 2,
    rate: RATE,
    fq: 1,
    dry: false,
    noComp: false,
    includeCues: false,
    sort: 'score',
    cartsDir: path.resolve(__dirname, '../carts'),
  };
  const r1 = mb.analyzeAll(opts);
  const r2 = mb.analyzeAll(opts);
  assert.strictEqual(JSON.stringify(r1), JSON.stringify(r2), 'results must be bit-deterministic');
  assert.strictEqual(r1.errors.length, 0, 'cinder_run and ridge_run must parse cleanly');
  assert.strictEqual(r1.rows.length, 12, `expected 12 sections across cinder_run/ridge_run, got ${r1.rows.length}`);
  for (const row of r1.rows) {
    const bandSum = row.lowPct + row.midPct + row.highPct;
    assert(bandSum > 99.5 && bandSum < 100.5, `${row.cart}/${row.tune}:${row.section} band sum=${bandSum}`);
    assert(Number.isFinite(row.rmsDb) && Number.isFinite(row.peakDb) && row.crestDb >= 0);
    assert(Number.isFinite(row.bassVsMixDba) && Number.isFinite(row.bassHp200Db));
    assert(row.maskFrac >= 0 && row.maskFrac <= 1);
  }
  return `(${r1.rows.length} sections, deterministic)`;
});

check('detects_sub_only_quiet_bass_vs_rich_saw_bass', () => {
  const subText = `tune sub tps 6 key E mode phrygian lead square 12 bass triangle 4
lead   0.2.4.7.9.7.4.2.|0.2.4.7.9.7.4.2.
bass   r.......r.......|r.......r.......
arp    ----------------|----------------
drums  ................|................
chords 00`;
  const richText = `tune rich tps 6 key E mode phrygian lead square 6 bass saw 11
lead   0.2.4.7.9.7.4.2.|0.2.4.7.9.7.4.2.
bass   r...r...r...r...|r...r...r...r...
arp    ----------------|----------------
drums  ................|................
chords 00`;
  const opts = { bars: 2, rate: RATE, fq: 1, dry: true, noComp: false };
  const pSub = M.parseText(subText);
  const pRich = M.parseText(richText);
  assert(!pSub.error && !pRich.error);
  const aSub = mb.analyzeRender(mb.renderSectionEvents(mb.sequenceSection(M, pSub.tune, 0, 2).eventsByTick, 2 * 16 * 6, shared, opts), RATE);
  const aRich = mb.analyzeRender(mb.renderSectionEvents(mb.sequenceSection(M, pRich.tune, 0, 2).eventsByTick, 2 * 16 * 6, shared, opts), RATE);
  assert(aSub.score > aRich.score + 20, `expected sub-only quiet bass score (${aSub.score}) >> rich (${aRich.score})`);
  assert(aSub.notes.includes('bass-quiet-dBA') || aSub.notes.includes('weak>200Hz'));
  assert(aRich.bassOvertonePct > aSub.bassOvertonePct + 20);
  return `(sub score=${aSub.score}, b/mixA=${aSub.bassVsMixDba} vs rich score=${aRich.score}, b/mixA=${aRich.bassVsMixDba})`;
});

console.log(`music_balance_test: ${failed ? 'FAIL (' + failed + ')' : 'PASS'}`);
process.exit(failed ? 1 : 0);
