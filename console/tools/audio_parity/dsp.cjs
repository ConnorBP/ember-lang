'use strict';
// dsp.cjs: small DSP helpers for the audio parity analysis (docs/planning/plan_NATIVE_AUDIO_PARITY.md):
// WAV I/O (IEEE float or 16-bit PCM), a radix-2 FFT, Welch spectra, 1/3-octave bands, levels and envelopes.
const fs = require('fs');

function readWav(path) {
  const b = fs.readFileSync(path);
  if (b.toString('ascii', 0, 4) !== 'RIFF' || b.toString('ascii', 8, 12) !== 'WAVE') throw new Error(path + ': not a WAV');
  let o = 12, fmt = null, data = null;
  while (o + 8 <= b.length) {
    const id = b.toString('ascii', o, o + 4), len = b.readUInt32LE(o + 4);
    if (id === 'fmt ') fmt = { tag: b.readUInt16LE(o + 8), ch: b.readUInt16LE(o + 10), sr: b.readUInt32LE(o + 12), bits: b.readUInt16LE(o + 22) };
    if (id === 'data') data = { off: o + 8, len: Math.min(len, b.length - o - 8) };
    o += 8 + len + (len & 1);
  }
  if (!fmt || !data) throw new Error(path + ': no fmt/data');
  const nch = fmt.ch, bps = fmt.bits / 8, n = Math.floor(data.len / (bps * nch));
  const ch = [];
  for (let c = 0; c < nch; c++) ch.push(new Float32Array(n));
  for (let i = 0; i < n; i++) {
    for (let c = 0; c < nch; c++) {
      const p = data.off + (i * nch + c) * bps;
      ch[c][i] = fmt.tag === 3 ? b.readFloatLE(p) : b.readInt16LE(p) / 32768;
    }
  }
  return { sr: fmt.sr, ch };
}

function writeWav16(path, channels, sr) {
  const nch = channels.length, n = channels[0].length;
  const b = Buffer.alloc(44 + n * nch * 2);
  b.write('RIFF', 0); b.writeUInt32LE(36 + n * nch * 2, 4); b.write('WAVE', 8);
  b.write('fmt ', 12); b.writeUInt32LE(16, 16); b.writeUInt16LE(1, 20); b.writeUInt16LE(nch, 22);
  b.writeUInt32LE(sr, 24); b.writeUInt32LE(sr * nch * 2, 28); b.writeUInt16LE(nch * 2, 32); b.writeUInt16LE(16, 34);
  b.write('data', 36); b.writeUInt32LE(n * nch * 2, 40);
  for (let i = 0; i < n; i++) for (let c = 0; c < nch; c++) {
    const v = Math.max(-1, Math.min(1, channels[c][i]));
    b.writeInt16LE(Math.round(v * 32767), 44 + (i * nch + c) * 2);
  }
  fs.writeFileSync(path, b);
}

// in-place complex FFT, re/im Float64Array of length 2^k
function fft(re, im) {
  const n = re.length;
  for (let i = 1, j = 0; i < n; i++) {
    let bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) { let t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (let len = 2; len <= n; len <<= 1) {
    const ang = -2 * Math.PI / len, wr = Math.cos(ang), wi = Math.sin(ang);
    for (let i = 0; i < n; i += len) {
      let cr = 1, ci = 0;
      for (let j = 0; j < len / 2; j++) {
        const a = i + j, b = a + len / 2;
        const xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
        re[b] = re[a] - xr; im[b] = im[a] - xi; re[a] += xr; im[a] += xi;
        const t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
      }
    }
  }
}

// Welch power spectrum of x[from, to): Hann windows of nfft, 75% overlap (zero-padded if shorter).
// Returns per-bin energy normalised so the sum over bins equals the mean square of the segment.
function welch(x, from, to, nfft) {
  nfft = nfft || 4096;
  const P = new Float64Array(nfft / 2 + 1);
  const w = new Float64Array(nfft);
  let wss = 0;
  for (let i = 0; i < nfft; i++) { w[i] = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / nfft); wss += w[i] * w[i]; }
  const len = to - from;
  const hop = nfft / 4;
  let frames = 0;
  const re = new Float64Array(nfft), im = new Float64Array(nfft);
  const starts = [];
  if (len <= nfft) starts.push(from);
  else for (let s = from; s + nfft <= to; s += hop) starts.push(s);
  for (const s of starts) {
    for (let i = 0; i < nfft; i++) { const k = s + i; re[i] = (k < to && k >= 0 && k < x.length ? x[k] : 0) * w[i]; im[i] = 0; }
    fft(re, im);
    for (let k = 0; k <= nfft / 2; k++) P[k] += (re[k] * re[k] + im[k] * im[k]) * (k === 0 || k === nfft / 2 ? 1 : 2);
    frames++;
  }
  // scale: mean square of the windowed frame (Parseval) / window power, averaged over frames
  for (let k = 0; k < P.length; k++) P[k] /= frames * nfft * wss;
  // short segments: rescale to the segment's own mean square over its length
  if (len < nfft) { const f = nfft / Math.max(1, len); for (let k = 0; k < P.length; k++) P[k] *= f; }
  return P;
}

// 1/3-octave band centres 25 Hz .. 20 kHz (ISO, base 10^(1/10))
const BANDS = [];
for (let i = 14; i <= 43; i++) BANDS.push(Math.pow(10, i / 10));
function bands(P, sr, nfft) {
  const out = new Float64Array(BANDS.length);
  const df = sr / nfft;
  for (let b = 0; b < BANDS.length; b++) {
    const lo = BANDS[b] / Math.pow(10, 0.05), hi = BANDS[b] * Math.pow(10, 0.05);
    for (let k = Math.ceil(lo / df); k <= Math.floor(hi / df) && k < P.length; k++) out[b] += P[k];
  }
  return out;
}
function energyAbove(P, sr, nfft, f) { const df = sr / nfft; let e = 0, t = 0; for (let k = 0; k < P.length; k++) { t += P[k]; if (k * df >= f) e += P[k]; } return { above: e, total: t }; }

function rms(x, from, to) { let s = 0; for (let i = from; i < to; i++) s += x[i] * x[i]; return Math.sqrt(s / Math.max(1, to - from)); }
function peak(x, from, to) { let m = 0; for (let i = from; i < to; i++) m = Math.max(m, Math.abs(x[i])); return m; }
function db(v) { return v > 0 ? 20 * Math.log10(v) : -300; }
function dbp(p) { return p > 0 ? 10 * Math.log10(p) : -300; }
// RMS envelope in frames of `step` samples
function envelope(x, from, to, step) { const e = []; for (let s = from; s < to; s += step) e.push(rms(x, s, Math.min(to, s + step))); return e; }
function residualDb(a, b, from, to, shift) {
  let e = 0, s = 0;
  for (let i = from; i < to; i++) { const j = i + (shift || 0); const d = a[i] - (j >= 0 && j < b.length ? b[j] : 0); e += d * d; s += a[i] * a[i]; }
  return dbp(e / Math.max(1e-30, s));
}

module.exports = { readWav, writeWav16, fft, welch, bands, BANDS, energyAbove, rms, peak, db, dbp, envelope, residualDb };
