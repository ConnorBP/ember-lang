#!/usr/bin/env node
'use strict';
// compare.cjs: web-vs-native audio measurements for docs/planning/plan_NATIVE_AUDIO_PARITY.md.
//
//   node compare.cjs probes --web W.wav --other O.wav --probes P.json [--ch 0|1] [--json out.json]
//       per probe class (probe_stream.cjs): level (RMS, peak, A-weighted), 1/3-octave spectrum distance, energy
//       above the web lowpass cutoff (noise), aliasing (constant-pitch oscillators: energy off the harmonics),
//       envelope distance (5 ms RMS frames, dB), low-frequency (< 30 Hz) energy, sample residual
//   node compare.cjs stream --web W.wav --other O.wav [--ch 0|1] [--from S --to S] [--json out.json]
//       400 ms windows: A-weighted level difference and 1/3-octave band distance (bands within 50 dB of the
//       window's loudest web band), overall level, peak and the share of windows over 1/3/6 dB of distance
//   node compare.cjs ref --web PROBES_W44.wav[,PROBES_W48.wav] --probes P.json --stream-web NORMAL_W44.wav[,NORMAL_W48.wav] --stream NORMAL.json --out REF.inc
//       the committed A/B test's reference numbers (console/tests/audio_parity_ref.inc): per probe and per 400 ms
//       stream window, the web render's levels and 1/3-octave bands, plus the records to feed the native engine
//   node compare.cjs clip --in X.wav --from S --to S --out Y.wav [--ch 0]       16-bit excerpt for listening
//
// Start frames follow the web render: tick k plays at ceil128((pad + k/60) * sr) and its records start 12 ms later
// (audio.js default timing); the other render is aligned to the same frames by its tool.
const fs = require('fs');
const D = require('./dsp.cjs');

const argv = process.argv.slice(2);
const mode = argv[0];
function opt(name, dflt) { const i = argv.indexOf(name); return i >= 0 ? argv[i + 1] : dflt; }

function aWeightDb(f) {
  const f2 = f * f;
  const ra = (12194 ** 2 * f2 * f2) / ((f2 + 20.6 ** 2) * Math.sqrt((f2 + 107.7 ** 2) * (f2 + 737.9 ** 2)) * (f2 + 12194 ** 2));
  return 20 * Math.log10(ra) + 2.0;
}
const AW = D.BANDS.map(aWeightDb);
function aLevel(bandsP) { let s = 0; for (let b = 0; b < bandsP.length; b++) s += bandsP[b] * Math.pow(10, AW[b] / 10); return D.dbp(s); }

// the other render delayed by n frames (e.g. 264 = the web compressor's 6 ms pre-delay at 44.1 kHz)
function shifted(x, n) {
  if (!n) return x;
  const y = new Float32Array(x.length);
  for (let i = 0; i < x.length; i++) { const j = i - n; y[i] = j >= 0 && j < x.length ? x[j] : 0; }
  return y;
}

function startFrame(tick, sr, pad) {
  const T = pad + tick / 60;
  const play = Math.ceil(T * sr / 128 - 1e-12) * 128;
  return Math.ceil(play + 0.012 * sr - 1e-9);
}

// 1/3-octave distance over 31.5 Hz .. 16 kHz, counting only bands whose A-weighted level (the louder of the two
// signals) is within floorDb of the loudest A-weighted web band: the bands a listener can hear in this sound.
// Levels below that floor are clamped to it, so a band one signal lacks counts as (its level - floor), not -inf.
function bandDistance(bw, bo, floorDb) {
  let mx = -300;
  for (let b = 0; b < bw.length; b++) if (D.BANDS[b] >= 31 && D.BANDS[b] <= 16500) mx = Math.max(mx, D.dbp(bw[b]) + AW[b]);
  let s = 0, n = 0, worst = 0, worstB = 0;
  for (let b = 0; b < bw.length; b++) {
    if (D.BANDS[b] < 31 || D.BANDS[b] > 16500) continue;
    const lw = D.dbp(bw[b]) + AW[b], lo = D.dbp(bo[b]) + AW[b];
    if (lw < mx - floorDb && lo < mx - floorDb) continue;
    const d = Math.max(lo, mx - floorDb) - Math.max(lw, mx - floorDb);
    s += Math.abs(d); n++;
    if (Math.abs(d) > Math.abs(worst)) { worst = d; worstB = D.BANDS[b]; }
  }
  return { mean: n ? s / n : 0, worst, worstHz: Math.round(worstB) };
}

// energy away from every harmonic k*f0 (farther than 5 resolution bins and 1.5 % of f0), re the segment's total, in dB:
// one 4-term Blackman-Harris window over the whole segment (leakage floor about -90 dB; a Hann window leaks at
// -42 dB next to a square's strong harmonics), zero-padded to 4x for the bin grid
function aliasing(x, from, to, sr, f0) {
  const L = to - from;
  let nfft = 1;
  while (nfft < 4 * L) nfft <<= 1;
  const re = new Float64Array(nfft), im = new Float64Array(nfft);
  for (let i = 0; i < L; i++) {
    const a = 2 * Math.PI * i / (L - 1);
    re[i] = x[from + i] * (0.35875 - 0.48829 * Math.cos(a) + 0.14128 * Math.cos(2 * a) - 0.01168 * Math.cos(3 * a));
  }
  D.fft(re, im);
  const df = sr / nfft, res = sr / L;
  let off = 0, tot = 0;
  for (let k = 1; k <= nfft / 2; k++) {
    const f = k * df;
    if (f < 20) continue;
    const p = re[k] * re[k] + im[k] * im[k];
    tot += p;
    const h = Math.round(f / f0);
    if (h < 1 || Math.abs(f - h * f0) > Math.max(5 * res, 0.015 * f0)) off += p;
  }
  return D.dbp(off / Math.max(1e-30, tot));
}

// 5 ms RMS envelopes in dB, mean |difference| over the frames where either is within 60 dB of the web's peak
// (each signal at its own rate: frames are matched by time)
function envDistance(w, from, srW, o, fromO, srO, seconds) {
  const stepW = Math.round(0.005 * srW), stepO = Math.round(0.005 * srO), nf = Math.floor(seconds / 0.005);
  const ew = D.envelope(w, from, from + nf * stepW, stepW), eo = D.envelope(o, fromO, fromO + nf * stepO, stepO);
  const pk = Math.max(...ew);
  let s = 0, n = 0;
  for (let i = 0; i < ew.length; i++) {
    if (ew[i] < pk * 1e-3 && eo[i] < pk * 1e-3) continue;   // both below -60 dB re the web peak
    s += Math.abs(D.db(Math.max(eo[i], pk * 1e-3)) - D.db(Math.max(ew[i], pk * 1e-3)));
    n++;
  }
  return n ? s / n : 0;
}

function probes() {
  const W = D.readWav(opt('--web')), O = D.readWav(opt('--other'));
  const P = JSON.parse(fs.readFileSync(opt('--probes'), 'utf8'));
  const ch = +opt('--ch', '0');
  const sr = W.sr, so = O.sr, pad = +opt('--pad', '0.1');
  const w = W.ch[ch], o = shifted(O.ch[Math.min(ch, O.ch.length - 1)], +opt('--shift', '0'));
  const rows = [];
  for (const p of P.probes) {
    const st = startFrame(p.tick, sr, pad), sto = startFrame(p.tick, so, pad);
    const dur = p.ms / 1000;
    const span = dur + 0.02 + 0.03;                                         // note + tail + compressor pre-delay margin
    const from = st, to = st + Math.round(span * sr), fromO = sto, toO = sto + Math.round(span * so);
    const nfft = 4096;
    const pw = D.welch(w, from, to, nfft), po = D.welch(o, fromO, toO, nfft);
    const bw = D.bands(pw, sr, nfft), bo = D.bands(po, so, nfft);
    const r = {
      name: p.name, wave: p.wave, f0: p.f0, f1: p.f1, ms: p.ms, vol: p.vol, src: p.src,
      rmsW: D.db(D.rms(w, from, to)), rmsO: D.db(D.rms(o, fromO, toO)),
      peakW: D.db(D.peak(w, from, to)), peakO: D.db(D.peak(o, fromO, toO)),
      aW: aLevel(bw), aO: aLevel(bo),
      band: bandDistance(bw, bo, 50),
      env: envDistance(w, from, sr, o, fromO, so, span),
      resid: sr === so ? D.residualDb(w, o, from, to, 0) : NaN,
    };
    const lw = D.energyAbove(pw, sr, nfft, 0), lo = D.energyAbove(po, so, nfft, 0);
    let lfW = 0, lfO = 0;
    for (let k = 0; k * sr / nfft < 30; k++) lfW += pw[k];
    for (let k = 0; k * so / nfft < 30; k++) lfO += po[k];
    r.lfW = D.dbp(lfW / lw.total); r.lfO = D.dbp(lfO / lo.total);
    if (p.wave === 4) {
      const fc = Math.min(6 * p.f0, 12000);
      const aw = D.energyAbove(pw, sr, nfft, fc), ao = D.energyAbove(po, so, nfft, fc);
      r.cutoff = fc;
      r.aboveW = D.dbp(aw.above / aw.total); r.aboveO = D.dbp(ao.above / ao.total);
      // energy above the cutoff in absolute terms, re the web probe's total energy
      r.aboveAbsO = D.dbp(ao.above / aw.total);
    }
    if (p.wave !== 4 && p.f0 === p.f1) {
      const a0 = st + Math.round(0.005 * sr), a1 = st + Math.round(dur * 0.7 * sr);
      const b0 = sto + Math.round(0.005 * so), b1 = sto + Math.round(dur * 0.7 * so);
      if (a1 - a0 > 2048) { r.aliasW = aliasing(w, a0, a1, sr, p.f0); r.aliasO = aliasing(o, b0, b1, so, p.f0); }
    }
    // tail: energy after 0.7 dur, re the note's energy (envelope shape)
    const h = st + Math.round(0.7 * dur * sr), e = st + Math.round((dur + 0.02) * sr);
    const hO = sto + Math.round(0.7 * dur * so), eO = sto + Math.round((dur + 0.02) * so);
    const sq = (x, a, b) => { let s = 0; for (let i = a; i < b; i++) s += x[i] * x[i]; return s; };
    r.tailW = D.dbp(sq(w, h, e) / Math.max(1e-30, sq(w, st, e))); r.tailO = D.dbp(sq(o, hO, eO) / Math.max(1e-30, sq(o, sto, eO)));
    if (opt('--dump-bands') === p.name) {
      console.log('band Hz   web dB   other dB  (A-weight)');
      for (let b = 0; b < bw.length; b++) console.log(String(Math.round(D.BANDS[b])).padStart(6), D.dbp(bw[b]).toFixed(1).padStart(8), D.dbp(bo[b]).toFixed(1).padStart(8), AW[b].toFixed(1).padStart(7));
    }
    rows.push(r);
  }
  const f1 = (v) => (v === undefined ? '' : (v >= 0 ? '+' : '') + v.toFixed(1));
  console.log('probe            w   f0->f1      ms vol | dRMS  dPeak dA    | band mean worst@Hz   | env dB | alias W/O     | >cut W/O      | LF W/O        | resid');
  for (const r of rows) {
    console.log(`${r.name.padEnd(15)} ${r.wave} ${String(r.f0).padStart(5)}->${String(r.f1).padEnd(5)} ${String(r.ms).padStart(4)} ${String(r.vol).padStart(3)} | ` +
      `${f1(r.rmsO - r.rmsW).padStart(5)} ${f1(r.peakO - r.peakW).padStart(5)} ${f1(r.aO - r.aW).padStart(5)} | ` +
      `${r.band.mean.toFixed(1).padStart(5)} ${f1(r.band.worst).padStart(6)}@${String(r.band.worstHz).padEnd(5)} | ${r.env.toFixed(1).padStart(5)}  | ` +
      `${r.aliasW === undefined ? '             ' : (r.aliasW.toFixed(0).padStart(5) + '/' + r.aliasO.toFixed(0).padEnd(6))} | ` +
      `${r.aboveW === undefined ? '             ' : (r.aboveW.toFixed(1).padStart(6) + '/' + r.aboveO.toFixed(1).padEnd(6))} | ` +
      `${r.lfW.toFixed(0).padStart(5)}/${r.lfO.toFixed(0).padEnd(6)} | ${r.resid.toFixed(1)}`);
  }
  if (opt('--json')) fs.writeFileSync(opt('--json'), JSON.stringify(rows, null, 1));
}

function stream() {
  const W = D.readWav(opt('--web')), O = D.readWav(opt('--other'));
  const ch = +opt('--ch', '0');
  const sr = W.sr;
  const w = W.ch[ch], o = shifted(O.ch[Math.min(ch, O.ch.length - 1)], +opt('--shift', '0'));
  const from = Math.round(+opt('--from', '0') * sr), to = Math.min(w.length, o.length, Math.round(+opt('--to', '1e9') * sr));
  const win = Math.round(0.4 * sr), nfft = 4096;
  const ds = [], das = [], dsh = [];
  let sw = 0, so = 0, n = 0, pw = 0, po = 0;
  for (let s = from; s + win <= to; s += win) {
    const rw = D.rms(w, s, s + win);
    if (rw < 1e-4) continue;   // silent window (< -80 dBFS)
    const bw = D.bands(D.welch(w, s, s + win, nfft), sr, nfft), bo = D.bands(D.welch(o, s, s + win, nfft), sr, nfft);
    ds.push(bandDistance(bw, bo, 50).mean);
    const dA = aLevel(bo) - aLevel(bw);
    das.push(dA);
    // timbre with the loudness difference removed: the other window scaled by -dA before the band distance
    const k = Math.pow(10, -dA / 10);
    dsh.push(bandDistance(bw, bo.map((v) => v * k), 50).mean);
    sw += rw * rw; so += D.rms(o, s, s + win) ** 2; n++;
    pw = Math.max(pw, D.peak(w, s, s + win)); po = Math.max(po, D.peak(o, s, s + win));
  }
  const mean = (a) => a.reduce((x, y) => x + y, 0) / Math.max(1, a.length);
  const share = (a, t) => a.filter((x) => Math.abs(x) > t).length / Math.max(1, a.length);
  const res = {
    windows: n, rmsW: D.db(Math.sqrt(sw / n)), rmsO: D.db(Math.sqrt(so / n)), peakW: D.db(pw), peakO: D.db(po),
    dA_mean: mean(das), dA_sd: Math.sqrt(mean(das.map((x) => (x - mean(das)) ** 2))), band_mean: mean(ds), shape_mean: mean(dsh),
    shape_p90: dsh.slice().sort((a, b) => a - b)[Math.floor(dsh.length * 0.9)] || 0, band_p90: ds.slice().sort((a, b) => a - b)[Math.floor(ds.length * 0.9)] || 0,
    over1: share(ds, 1), over3: share(ds, 3), over6: share(ds, 6), resid: D.residualDb(w, o, from, to, 0),
  };
  console.log(JSON.stringify(Object.fromEntries(Object.entries(res).map(([k, v]) => [k, typeof v === 'number' ? Math.round(v * 100) / 100 : v]))));
  if (opt('--json')) fs.writeFileSync(opt('--json'), JSON.stringify(res));
}

function clip() {
  const X = D.readWav(opt('--in'));
  const ch = +opt('--ch', '0');
  const sr = X.sr;
  const a = Math.round(+opt('--from') * sr), b = Math.round(+opt('--to') * sr);
  D.writeWav16(opt('--out'), [X.ch[ch].slice(a, b)], sr);
  console.log('wrote ' + opt('--out') + ' (' + ((b - a) / sr).toFixed(2) + ' s)');
}

// Chromium's start of a probe's note must sit where startFrame() puts it (ceil128 play + 12 ms), or the reference
// windows would not be on the web's own starts. Read from the render's meta file (web_render's <name>.json).
function checkStarts(wavPath, P, sr, pad) {
  const metaPath = wavPath.replace(/\.wav$/, '') + '.json';
  if (!fs.existsSync(metaPath)) { console.error('error: ' + metaPath + ' missing (the web render writes it next to the wav): the start-frame guard cannot run'); process.exit(1); }
  const M = JSON.parse(fs.readFileSync(metaPath, 'utf8'));
  for (const p of P.probes) {
    const row = M.plays.find((r) => r[0] === p.tick);
    if (!row) { console.error('start guard: probe ' + p.name + ' (tick ' + p.tick + ') has no play in ' + metaPath); process.exit(1); }
    const t = M.starts[row[2]][1];
    const play = Math.ceil((pad + p.tick / 60) * sr / 128 - 1e-12) * 128;
    // not ceil(t * sr): the log rounds times to 1e-7 s, which can push an exact frame up by one
    if (Math.abs(t * sr - (play + 0.012 * sr)) >= 0.01) {
      console.error('start guard: probe ' + p.name + ' starts at ' + (t * sr).toFixed(3) + ' frames in the web render, expected ' +
                    (play + 0.012 * sr).toFixed(3) + ' (' + metaPath + ')');
      process.exit(1);
    }
  }
}

function ref() {
  const webs = opt('--web').split(','), swebs = opt('--stream-web').split(',');
  if (webs.length !== swebs.length) { console.error('--web and --stream-web need the same number of files'); process.exit(2); }
  const P = JSON.parse(fs.readFileSync(opt('--probes'), 'utf8'));
  const S = JSON.parse(fs.readFileSync(opt('--stream'), 'utf8'));
  const pad = +opt('--pad', '0.1'), nfft = 4096;
  const f2 = (v) => (Math.round(v * 100) / 100).toFixed(2);
  const sets = [];
  for (let n = 0; n < webs.length; n++) {
    const W = D.readWav(webs[n]), SW = D.readWav(swebs[n]);
    if (W.sr !== SW.sr) { console.error(webs[n] + ' and ' + swebs[n] + ' have different rates'); process.exit(2); }
    if (sets.some((x) => x.sr === W.sr)) { console.error('rate ' + W.sr + ' given twice'); process.exit(2); }
    checkStarts(webs[n], P, W.sr, pad);
    sets.push({ sr: W.sr, w: W.ch[0], sw: SW.ch[0] });
  }
  const rates = sets.map((x) => x.sr);
  const out = [];
  out.push('// console/tests/audio_parity_ref.inc - GENERATED, do not edit. Reference numbers of the web engine\'s output for the');
  out.push('// native-vs-web A/B test in pocket_audio_test.cpp (docs/planning/plan_NATIVE_AUDIO_PARITY.md section 5 and 10).');
  out.push('// Regenerate only when web/console/audio.js changes (job.json: probes_web44 and normal_web44 at 44100 Hz, probes_web48');
  out.push('// and normal_web48 at 48000 Hz; paths in it are absolute):');
  out.push('//   node console/tools/audio_parity/probe_stream.cjs --out probes.json');
  out.push('//   node console/tools/audio_parity/record_stream.cjs --cart last_ember --seed 1 --ticks 3600 --out stream_normal.json');
  out.push('//   node console/tools/audio_parity/web_render.cjs --job job.json --out web');
  out.push('//   node console/tools/audio_parity/compare.cjs ref --web web/probes_web44.wav,web/probes_web48.wav --probes probes.json');
  out.push('//        --stream-web web/normal_web44.wav,web/normal_web48.wav --stream stream_normal.json --out console/tests/audio_parity_ref.inc');
  out.push('// Levels are dB re full scale (RMS), A-weighted dB, and 1/3-octave band energies in dB (30 bands from 25 Hz).');
  out.push('// Probes: web render at ' + rates.join(' and ') + ' Hz of Chromium headless, noise seed 0x45424d52, audio.js defaults.');
  out.push('struct ParityProbe { const char* name; int wave, f0, f1, ms, vol, tick, music_from; float rms, alevel, lf, tail, above, cutoff; double bands[30]; };');
  // the normal-play stream's records: tick, frame, music_from, count, then count * (wave, f0, f1, ms, vol); rate-independent
  const stream = [];
  stream.push('static const int kParityStreamTicks = ' + S.ticks + ';');
  stream.push('static const int32_t kParityStream[] = {');
  for (const e of S.events) stream.push('  ' + [e[0], e[1], e[2], (e.length - 3) / 5].concat(e.slice(3)).join(', ') + ',');
  stream.push('  -1};');
  const probeBlocks = [], windowBlocks = [];
  for (const { sr, w, sw } of sets) {
    const o = [];
    o.push('static const ParityProbe kParityProbes' + sr + '[] = {');
    for (const p of P.probes) {
      const ev = P.events.find((e) => e[0] === p.tick);
      const st = startFrame(p.tick, sr, pad), dur = p.ms / 1000, span = dur + 0.02 + 0.03;
      const from = st, to = st + Math.round(span * sr);
      const pw = D.welch(w, from, to, nfft), bw = D.bands(pw, sr, nfft);
      const tot = D.energyAbove(pw, sr, nfft, 0).total;
      let lf = 0;
      for (let k = 0; k * sr / nfft < 30; k++) lf += pw[k];
      let above = 0, cutoff = 0;
      if (p.wave === 4) { cutoff = Math.min(6 * p.f0, 12000); const a = D.energyAbove(pw, sr, nfft, cutoff); above = D.dbp(a.above / a.total); }
      const h = st + Math.round(0.7 * dur * sr), e = st + Math.round((dur + 0.02) * sr);
      const sq = (x, a, b) => { let s = 0; for (let i = a; i < b; i++) s += x[i] * x[i]; return s; };
      const tail = D.dbp(sq(w, h, e) / Math.max(1e-30, sq(w, st, e)));
      o.push(`  {"${p.name}", ${p.wave}, ${p.f0}, ${p.f1}, ${p.ms}, ${p.vol}, ${p.tick}, ${ev[2]}, ${f2(D.db(D.rms(w, from, to)))}f, ${f2(aLevel(bw))}f, ${f2(D.dbp(lf / tot))}f, ${f2(tail)}f, ${f2(above)}f, ${cutoff}.0f,`);
      o.push('   {' + Array.from(bw).map((v) => f2(D.dbp(v)) + 'f').join(', ') + '}},');
    }
    o.push('};');
    probeBlocks.push(o);
    // 400 ms windows of the web render (loud ones only; a silent window has bands[0] = -999)
    const win = Math.round(0.4 * sr);
    const nwin = Math.floor(sw.length / win);
    const q = [];
    q.push('static const int kParityWindowCount' + sr + ' = ' + nwin + ';');
    q.push('static const float kParityWindows' + sr + '[][30] = {');
    for (let i = 0; i < nwin; i++) {
      const s0 = i * win;
      if (D.rms(sw, s0, s0 + win) < 1e-4) { q.push('  {-999.0f},'); continue; }
      const bw = D.bands(D.welch(sw, s0, s0 + win, nfft), sr, nfft);
      q.push('  {' + Array.from(bw).map((v) => f2(D.dbp(v)) + 'f').join(', ') + '},');
    }
    q.push('};');
    windowBlocks.push(q);
  }
  for (const b of probeBlocks) out.push(...b);
  out.push(...stream);
  for (const b of windowBlocks) out.push(...b);
  out.push('struct ParityRate { int rate; const ParityProbe* probes; int nprobes; int window_count; const float (*windows)[30]; };');
  out.push('static const ParityRate kParityRates[] = {');
  for (const { sr } of sets) out.push(`  {${sr}, kParityProbes${sr}, ${P.probes.length}, kParityWindowCount${sr}, kParityWindows${sr}},`);
  out.push('};');
  fs.writeFileSync(opt('--out'), out.join('\n') + '\n');
  console.log('wrote ' + opt('--out') + ': rates ' + rates.join(',') + ', ' + P.probes.length + ' probes, ' + S.events.length + ' stream ticks');
}

if (mode === 'probes') probes();
else if (mode === 'ref') ref();
else if (mode === 'stream') stream();
else if (mode === 'clip') clip();
else { console.error('usage: compare.cjs probes|stream|ref|clip ...'); process.exit(2); }
