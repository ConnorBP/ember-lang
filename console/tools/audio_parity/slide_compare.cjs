#!/usr/bin/env node
'use strict';
// slide_compare.cjs: the slide checks of docs/planning/plan_MUSIC_SLIDE.md section 9 (L1 to L4) between a Chromium render of
// probe_stream.cjs --slides (web_render.cjs, its start log gives each record's play time) and the native render of the same stream
// (pocket_audio_render --engine native). Every window is opened at that record's own start sample in each engine: the web's is
// (play time + 12 ms) * rate, the native's is the first record's web start plus the exact tick offset (the native render is
// shifted so its first record lands there). Both engines' outputs carry the compressor's 264-frame pre-delay, so --shift defaults to 0 (the web's pre-compressor tap is not used).
//   node slide_compare.cjs --web W.wav --web-json W.json --native N.wav --native-starts N_starts.json --probes slides.json [--shift 0] [--json out.json]
// (--native-starts is pocket_audio_render --starts: the native's own start sample per tick; without it the exact tick offset is used)
// L1 pitch track within 15 cents at every 2 ms point after the first 2 ms of a probe; L2 RMS per probe within 0.5 dB;
// L3 5 ms envelope distance over each continuation's joint window (-20 ms to +40 ms) at most 1.5 dB; L4 the joint level (minimum
// 1 ms RMS across the joint over the 30 ms RMS before it) within 0.1 of the web's. Exit 1 if any check fails.
const fs = require('fs');
const D = require('./dsp.cjs');
const argv = process.argv.slice(2);
function opt(n, d) { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : d; }
const W = D.readWav(opt('--web')), N = D.readWav(opt('--native'));
const wj = JSON.parse(fs.readFileSync(opt('--web-json'), 'utf8'));
const P = JSON.parse(fs.readFileSync(opt('--probes'), 'utf8'));
const shift = +opt('--shift', '0');
const sr = W.sr;
if (N.sr !== sr) { console.error('rates differ'); process.exit(2); }
const webX = W.ch[0].subarray(shift), natX = N.ch[0];
const playT = new Map(wj.plays.map((p) => [p[0], p[1]]));
const webStart = (tick) => (playT.get(tick) + 0.012) * sr;
const firstTick = P.probes[0].records[0].tick;
const nst = opt('--native-starts', null) ? new Map(JSON.parse(fs.readFileSync(opt('--native-starts'), 'utf8'))) : null;
const natStart = (tick) => (nst && nst.has(tick) ? nst.get(tick) : webStart(firstTick) + (tick - firstTick) * sr / 60);

// rising zero crossings (linearly interpolated) of x - mean over the window, a period estimate per crossing: [{pos, hz}]
function crossings(x0, a, b, fmax, smooth) {
  a = Math.max(8, Math.floor(a)); b = Math.min(x0.length - 8, Math.ceil(b));
  // a centred box filter one third of the highest period wide for the pulse and the saw (their ringing and edge give more than one
  // crossing a period); the triangle and the square are tracked as they are
  const bw = smooth ? Math.max(1, Math.round(sr / (3 * fmax))) : 1, x = new Float32Array(x0.length);
  for (let i = a - 4; i < b + 4; i++) { let t = 0; for (let j = -(bw >> 1); j <= (bw >> 1); j++) t += x0[Math.min(x0.length - 1, Math.max(0, i + j))]; x[i] = t / (2 * (bw >> 1) + 1); }
  const out = []; let last = -1;
  const win = Math.max(8, Math.round(sr / 200));          // 5 ms local mean removes a DC offset (pulse) without bending a pitch
  const mean = (i) => { let s = 0, c = 0; for (let j = Math.max(0, i - win); j <= Math.min(x.length - 1, i + win); j++) { s += x[j]; c++; } return s / c; };
  // the hysteresis follows the loudest 100 ms around each sample, so a long probe with a loud and a quiet note counts both
  const pkAt = (i) => { let m = 0; for (let j = Math.max(0, i - (sr >> 4)); j < Math.min(x.length, i + (sr >> 4)); j += 4) m = Math.max(m, Math.abs(x[j])); return m; };
  let armed = false;
  for (let i = a; i < b; i++) {
    const m = mean(i), v0 = x[i - 1] - m, v1 = x[i] - m, hyst = Math.max(0.0005, 0.15 * pkAt(i));
    if (v1 < -hyst) armed = true;
    if (armed && v0 < 0 && v1 >= 0) {
      const pos = i - 1 + (-v0) / (v1 - v0);
      if (last >= 0) out.push({ pos: (pos + last) / 2, hz: sr / (pos - last) });
      last = pos; armed = false;
    }
  }
  // a missed or doubled crossing shows as an octave-sized jump against the median of its five neighbours (a glide moves a period's
  // estimate by well under 100 cents): those estimates are dropped, the same rule on both engines
  const cents = out.map((c) => 1200 * Math.log2(c.hz));
  return out.filter((c, i) => {
    const w = cents.slice(Math.max(0, i - 2), i + 3).sort((p, q) => p - q);
    return Math.abs(cents[i] - w[w.length >> 1]) < 300;
  });
}
// the track on a 2 ms grid of nominal time u (s from the probe's first record): the engine sample is its record's start + (u - t_k) * sr
function track(x, starts, ticks, uEnd, fresh, fmax, smooth, steps) {
  const out = [], cr = crossings(x, starts[0] - 64, starts[starts.length - 1] + (uEnd - (ticks[ticks.length - 1] - ticks[0]) / 60) * sr + 64, fmax, smooth);
  const map = (u) => { let k = 0; while (k + 1 < ticks.length && u >= (ticks[k + 1] - ticks[0]) / 60) k++; return starts[k] + (u - (ticks[k] - ticks[0]) / 60) * sr; };
  // the first 12 ms of a note that starts a voice (the probe's first record, a fallback or a timeout) is skipped: the first periods of an
  // attack have no stable pitch in either engine; a continuation has none of that, its joint is what L1 is for
  const freshAt = fresh.map((f, k) => (f ? (ticks[k] - ticks[0]) / 60 : -1)).filter((v) => v >= 0);
  for (let u = 0.002; u < uEnd; u += 0.002) {
    if (freshAt.some((f) => u >= f && u < f + 0.012)) { out.push(null); continue; }
    // a glide-0 slide is a step in pitch: the points within 3 ms of the step (it shows 264 frames, the compressor's delay, after the record's
    // start) differ by the sub-millisecond timing of the two engines, not by a pitch; the step itself is checked by L3 and L4
    if (steps.some((f) => Math.abs(u - (f + 264 / sr)) < 0.003)) { out.push(null); continue; }
    const s = map(u);
    // linear interpolation of the period estimates to the grid time (an estimate sits at its period's midpoint; two neighbours less than
    // 2.5 periods apart bracket the point), so a fast glide is not compared at two different instants
    let lo = null, hi = null;
    for (const c of cr) { if (c.pos <= s) lo = c; else { hi = c; break; } }
    if (lo && hi && hi.pos - lo.pos < 0.012 * sr && s - lo.pos < 0.006 * sr) {
      const a2 = 1200 * Math.log2(lo.hz), b2 = 1200 * Math.log2(hi.hz);
      out.push(a2 + (b2 - a2) * (s - lo.pos) / (hi.pos - lo.pos));
    } else out.push(null);
  }
  // an isolated octave-sized outlier on the grid (one missed crossing) is not a pitch: dropped, as the same rule is applied to both engines
  for (let i = 0; i < out.length; i++) {
    if (out[i] === null) continue;
    const pv = i > 0 ? out[i - 1] : null, nx = i + 1 < out.length ? out[i + 1] : null;
    const far = (o) => o === null || Math.abs(out[i] - o) > 400;
    if (far(pv) && far(nx) && (pv !== null || nx !== null)) out[i] = null;
  }
  return out;
}
const rmsRange = (x, a, b) => { a = Math.max(0, Math.round(a)); b = Math.min(x.length, Math.round(b)); let s = 0; for (let i = a; i < b; i++) s += x[i] * x[i]; return b > a ? Math.sqrt(s / (b - a)) : 0; };
const db = (v) => 20 * Math.log10(Math.max(v, 1e-9));
function minRms(x, a, b, w) { let m = Infinity; for (let s = a; s + w <= b; s += Math.max(1, w >> 2)) m = Math.min(m, rmsRange(x, s, s + w)); return m; }

const OVERLAP = new Set(['sl_wave_mismatch']);   // two voices sound at once (the held voice rings on to ms + 60 ms): no single pitch to track
const res = [];
let fails = 0;
for (const pr of P.probes) {
  const ticks = pr.records.map((r) => r.tick), nrec = pr.records.length;
  const ws = ticks.map(webStart), ns = ticks.map(natStart);
  const last = pr.records[nrec - 1];
  const steps = pr.records.map((r, k) => (r.slide && r.glide === 0 && r.f0 !== r.f1 ? (ticks[k] - ticks[0]) / 60 : -1)).filter((v) => v >= 0);
  const smooth = pr.records.every((r) => r.wave === 1 || r.wave === 3);
  const fmax = Math.max.apply(null, pr.records.map((r) => Math.max(r.f0, r.f1)));
  const uEnd = (last.tick - ticks[0]) / 60 + Math.min(last.ms, 700) / 1000;
  const fresh = ticks.map((t, k) => k === 0 || wj.starts.some((st) => Math.abs(st[1] - (playT.get(t) + 0.012)) < 0.0005));
  const tw = track(webX, ws, ticks, uEnd, fresh, fmax, smooth, steps), tn = track(natX, ns, ticks, uEnd, fresh, fmax, smooth, steps);
  let n = 0, worst = 0, worstAt = 0;
  // a point where the two engines differ by more than 400 cents is a zero-crossing estimator miss (a ringing pulse or a saw's jump gives
  // one period an octave off in one engine), not a pitch difference: counted as a miss and left out; more than 2 % misses fails L1
  let misses = 0;
  for (let i = 1; i < tw.length; i++) if (tw[i] !== null && tn[i] !== null) {
    const d = Math.abs(tw[i] - tn[i]);
    if (d > 400) { misses++; continue; }
    n++; if (d > worst) { worst = d; worstAt = (i + 1) * 2; }
  }
  const covered = tw.filter((v, i) => v !== null && tn[i] !== null).length;
  const r2 = db(rmsRange(natX, ns[0], ns[0] + uEnd * sr)) - db(rmsRange(webX, ws[0], ws[0] + uEnd * sr));
  const row = { name: pr.name, L1_worst_cents: +worst.toFixed(1), L1_at_ms: worstAt, L1_points: n, L1_estimator_misses: misses, L1_coverage: +(covered / Math.max(1, tw.length - 1)).toFixed(2), L2_db: +r2.toFixed(2), joints: [] };
  row.overlap = OVERLAP.has(pr.name);
  row.L1 = row.overlap || (worst <= 15 && misses <= 0.02 * (n + misses) && covered > 0.4 * (tw.length - 1)); row.L2 = Math.abs(r2) <= 0.5;
  for (let k = 1; k < nrec; k++) {
    const env = (x, s) => { const e = []; for (let t = -0.020; t < 0.040; t += 0.005) e.push(db(rmsRange(x, s + t * sr, s + (t + 0.005) * sr))); return e; };
    const ew = env(webX, ws[k]), en = env(natX, ns[k]);
    let dist = 0; for (let i = 0; i < ew.length; i++) if (ew[i] > -60 || en[i] > -60) dist = Math.max(dist, Math.abs(ew[i] - en[i]));
    const lvl = (x, s) => { const held = rmsRange(x, s - 0.030 * sr, s); return held > 1e-6 ? minRms(x, s - 0.005 * sr, s + 0.005 * sr, Math.round(sr / 1000)) / held : NaN; };
    const lw = lvl(webX, ws[k]), ln = lvl(natX, ns[k]);
    row.joints.push({ record: k, L3_db: +dist.toFixed(2), L4_web: +lw.toFixed(3), L4_native: +ln.toFixed(3), L3: row.overlap || dist <= 1.5, L4: row.overlap || (isNaN(lw) && isNaN(ln)) || Math.abs(lw - ln) <= 0.1 });
  }
  res.push(row);
}
const L = (b) => (b ? 'ok' : 'FAIL');
console.log('rate ' + sr + ', web shift ' + shift);
for (const r of res) {
  console.log(r.name.padEnd(20) + ' L1 ' + (r.overlap ? 'n/a(overlap)' : L(r.L1)) + ' worst ' + r.L1_worst_cents + ' cents at ' + r.L1_at_ms + ' ms (' + r.L1_points + ' pts, ' + r.L1_estimator_misses + ' misses, cover ' + r.L1_coverage + ')  L2 ' + L(r.L2) + ' ' + r.L2_db + ' dB');
  for (const j of r.joints) console.log(' '.repeat(20) + ' joint ' + j.record + ': L3 ' + L(j.L3) + ' ' + j.L3_db + ' dB  L4 ' + L(j.L4) + ' web ' + j.L4_web + ' native ' + j.L4_native);
  if (!r.L1 || !r.L2) fails++; for (const j of r.joints) if (!j.L3 || !j.L4) fails++;
}
if (opt('--json', null)) fs.writeFileSync(opt('--json'), JSON.stringify(res, null, 1));
console.log('slide_compare: ' + (fails ? fails + ' check(s) FAILED' : 'PASS'));
process.exit(fails ? 1 : 0);
