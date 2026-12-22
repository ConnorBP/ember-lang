// console/tools/audio_parity/web_port.hpp - MEASUREMENT PROTOTYPE of a native port of the web console synth
// (web/console/audio.js playOne() as Chromium renders it), used by pocket_audio_render.cpp to validate the port
// spec of docs/planning/plan_NATIVE_AUDIO_PARITY.md against headless-Chromium renders. Not linked into any product.
// Every element can be switched back to today's native behaviour (pocket_audio.hpp mix()) for ablations.
//
// Sources (Chromium 135.0.7049.95, third_party/blink/renderer):
//   modules/webaudio/periodic_wave.cc       4096-entry tables (44.1/48 kHz), 36 ranges (3 per octave), range r keeps
//                                           floor(2048 * 2^(-r/3)) partials, all scaled by 1/max|range 0|
//   modules/webaudio/oscillator_handler.cc  per-sample table pick: pitch = 1 + 3*log2(f / (nyquist/2048)),
//                                           tables floor(pitch) and +1 mixed by frac(pitch); linear interpolation
//                                           within a table (incr >= 0.3); phase starts at 0 on frame ceil(t*sr)
//   modules/webaudio/audio_buffer_source_handler.cc  playbackRate read once per 128-frame quantum (k-rate), linear
//                                           interpolation, loop over the whole buffer
//   platform/audio/biquad.cc                lowpass: resonance = 10^(Q/20) (Q in dB, default 1), alpha =
//                                           sin(w0)/(2*resonance), w0 = pi*f/nyquist (RBJ cookbook otherwise)
//   platform/audio/dynamics_compressor.cc   see Compressor below
//
// The Compressor and WaveTables classes are derived from those Chromium files, which carry this notice:
//
//   Copyright (C) 2011, 2012 Google Inc. All rights reserved.
//
//   Redistribution and use in source and binary forms, with or without modification, are permitted provided that
//   the following conditions are met:
//   1. Redistributions of source code must retain the above copyright notice, this list of conditions and the
//      following disclaimer.
//   2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
//      following disclaimer in the documentation and/or other materials provided with the distribution.
//   3. Neither the name of Apple Computer, Inc. ("Apple") nor the names of its contributors may be used to endorse
//      or promote products derived from this software without specific prior written permission.
//
//   THIS SOFTWARE IS PROVIDED BY APPLE AND ITS CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
//   INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
//   ARE DISCLAIMED. IN NO EVENT SHALL APPLE OR ITS CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
//   SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
//   SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
//   LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY
//   WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <vector>

namespace webport {

constexpr double kPi = 3.14159265358979323846;

// ---- mulberry32: the noise generator (the harness seeds Math.random with it, so tables match sample for sample) ----
struct Mulberry32 {
    uint32_t a;
    explicit Mulberry32(uint32_t s) : a(s) {}
    double next() {
        a += 0x6D2B79F5u;
        uint32_t t = (a ^ (a >> 15)) * (1u | a);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return double(t ^ (t >> 14)) / 4294967296.0;
    }
};

// ---- band-limited wavetables, built as Chromium's PeriodicWaveImpl::CreateBandLimitedTables ----
class WaveTables {
public:
    static constexpr int kShapes = 4;   // 0 square, 1 pulse 25% (32 harmonics), 2 triangle, 3 sawtooth
    int size = 4096, ranges = 36;
    double lowest = 0, rate_scale = 0;
    std::vector<float> t;   // [shape][range][size]

    void build(int sample_rate) {
        size = sample_rate <= 24000 ? 2048 : sample_rate <= 88200 ? 4096 : 16384;
        ranges = int(0.5 + 3 * std::log2(double(size)));
        lowest = 0.5 * sample_rate / (size / 2);
        rate_scale = double(size) / sample_rate;
        t.assign(size_t(kShapes) * ranges * size, 0.0f);
        const int half = size / 2;
        std::vector<double> b(size_t(half), 0.0);
        for (int shape = 0; shape < kShapes; ++shape) {
            int ncomp = half;
            std::fill(b.begin(), b.end(), 0.0);
            for (int n = 1; n < half; ++n) {
                const double pf = 2.0 / (n * kPi);
                switch (shape) {
                    case 0: b[n] = (n & 1) ? 2 * pf : 0; break;
                    case 2: b[n] = (n & 1) ? 2 * pf * pf * ((((n - 1) >> 1) & 1) ? -1 : 1) : 0; break;
                    case 3: b[n] = pf * ((n & 1) ? 1 : -1); break;
                    default: break;
                }
            }
            if (shape == 1) {   // audio.js getPulse(): N = 33, imag[n] = 2/(n pi) sin(n pi/4)
                ncomp = 33;
                for (int n = 1; n < 33; ++n) b[n] = float(2.0 / (n * kPi) * std::sin(n * kPi * 0.25));
            }
            float norm = 0.5f;
            for (int r = 0; r < ranges; ++r) {
                const unsigned np = unsigned(std::pow(2.0, -(r * 400.0) / 1200.0) * (size / 2));
                const int keep_to = std::min(ncomp, int(np) + 1);   // keeps partials 1 .. keep_to-1
                std::vector<std::complex<double>> X(size_t(size), 0.0);
                for (int n = 1; n < keep_to && n < half; ++n) X[n] = std::complex<double>(0, -float(b[n]));
                for (int n = 1; n < half; ++n) X[size - n] = std::conj(X[n]);
                ifft(X);
                float* dst = &t[(size_t(shape) * ranges + r) * size];
                for (int k = 0; k < size; ++k) dst[k] = float(X[k].real());
                if (r == 0) {
                    float mx = 0;
                    for (int k = 0; k < size; ++k) mx = std::max(mx, std::fabs(dst[k]));
                    if (mx > 0) norm = 1.0f / mx;
                }
                for (int k = 0; k < size; ++k) dst[k] *= norm;
            }
        }
    }
    const float* table(int shape, int range) const { return &t[(size_t(shape) * ranges + range) * size]; }

    // pitch range for a frequency (Chromium WaveDataForFundamentalFrequency)
    float pitch(float f) const {
        float ratio = f > 0 ? f / float(lowest) : 0.5f;
        float p = 1 + std::log2(ratio) * 1200.0f / 400.0f;
        return std::clamp(p, 0.0f, float(ranges - 1));
    }

private:
    static void ifft(std::vector<std::complex<double>>& a) {   // x[k] = sum X[n] e^{+2 pi i n k / N} (unscaled)
        const size_t n = a.size();
        for (size_t i = 1, j = 0; i < n; ++i) {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(a[i], a[j]);
        }
        for (size_t len = 2; len <= n; len <<= 1) {
            const double ang = 2 * kPi / double(len);
            const std::complex<double> wl(std::cos(ang), std::sin(ang));
            for (size_t i = 0; i < n; i += len) {
                std::complex<double> w(1);
                for (size_t j = 0; j < len / 2; ++j) {
                    auto u = a[i + j], v = a[i + j + len / 2] * w;
                    a[i + j] = u + v;
                    a[i + j + len / 2] = u - v;
                    w *= wl;
                }
            }
        }
    }
};

// ---- Chromium's DynamicsCompressor with the default parameters (mono: the detector sees |x|) ----
class Compressor {
public:
    void init(float sample_rate) {
        sr_ = sample_rate;
        // static curve (UpdateStaticCurveParameters / KAtSlope)
        linear_threshold_ = db2lin(db_threshold_);
        slope_ = 1 / ratio_;
        k_ = k_at_slope(1 / ratio_);
        db_knee_threshold_ = db_threshold_ + db_knee_;
        knee_threshold_ = db2lin(db_knee_threshold_);
        db_yknee_threshold_ = lin2db(knee_curve(knee_threshold_, k_));
        post_gain_ = std::pow(1 / saturate(1, k_), 0.6f);
        attack_frames_ = std::max(0.001f, attack_) * sr_;
        const float release_frames = sr_ * release_;
        sat_release_frames_ = 0.0025f * sr_;
        const float z1 = 0.09f, z2 = 0.16f, z3 = 0.42f, z4 = 0.98f;
        a_ = release_frames * (0.9999999999999998f * z1 + 1.8432219684323923e-16f * z2 - 1.9373394351676423e-16f * z3 + 8.824516011816245e-18f * z4);
        b_ = release_frames * (-1.5788320352845888f * z1 + 2.3305837032074286f * z2 - 0.9141194204840429f * z3 + 0.1623677525612032f * z4);
        c_ = release_frames * (0.5334142869106424f * z1 - 1.272736789213631f * z2 + 0.9258856042207512f * z3 - 0.18656310191776226f * z4);
        d_ = release_frames * (0.08783463138207234f * z1 - 0.1694162967925622f * z2 + 0.08588057951595272f * z3 - 0.00429891410546283f * z4);
        e_ = release_frames * (-0.042416883008123074f * z1 + 0.1115693827987602f * z2 - 0.09764676325265872f * z3 + 0.028494263462021576f * z4);
        predelay_ = unsigned(0.006f * sr_);
        if (predelay_ > 1023) predelay_ = 1023;
        std::fill(std::begin(delay_), std::end(delay_), 0.0f);
        read_ = 0;
        write_ = int(predelay_);
        detector_average_ = 0;
        compressor_gain_ = 1;
        max_attack_diff_db_ = -1;
        frame_ = 0;
    }
    float makeup() const { return post_gain_; }
    unsigned predelay() const { return predelay_; }

    // one sample; division parameters (32 frames, aligned to frame 0) are refreshed on each division start
    float process(float x) {
        if ((frame_ & 31) == 0) begin_division();
        ++frame_;
        delay_[write_] = x;
        const float abs_input = std::fabs(x);
        const float shaped = saturate(abs_input, k_);
        const float attenuation = abs_input <= 0.0001f ? 1 : shaped / abs_input;
        const float db_atten = std::max(2.0f, -lin2db(attenuation));
        const float db_per_frame = db_atten / sat_release_frames_;
        const float sat_release_rate = db2lin(db_per_frame) - 1;
        const float rate = attenuation > detector_average_ ? sat_release_rate : 1;
        detector_average_ += (attenuation - detector_average_) * rate;
        detector_average_ = std::min(1.0f, detector_average_);
        if (!std::isfinite(detector_average_)) detector_average_ = 1;
        if (envelope_rate_ < 1) compressor_gain_ += (scaled_desired_gain_ - compressor_gain_) * envelope_rate_;
        else { compressor_gain_ *= envelope_rate_; compressor_gain_ = std::min(1.0f, compressor_gain_); }
        const float warp = float(std::sin(double(float(kPi / 2) * compressor_gain_)));
        const float y = delay_[read_] * (post_gain_ * warp);
        read_ = (read_ + 1) & 1023;
        write_ = (write_ + 1) & 1023;
        return y;
    }

private:
    static float db2lin(float db) { return std::pow(10.0f, 0.05f * db); }
    static float lin2db(float x) { return x > 0 ? 20.0f * std::log10(x) : -1000.0f; }
    float knee_curve(float x, float k) const {
        if (x < linear_threshold_) return x;
        return linear_threshold_ + (1 - float(std::exp(double(-k * (x - linear_threshold_))))) / k;
    }
    float saturate(float x, float k) const {
        if (x < knee_threshold_) return knee_curve(x, k);
        const float db_x = lin2db(x);
        return db2lin(db_yknee_threshold_ + slope_ * (db_x - db_knee_threshold_));
    }
    float k_at_slope(float desired) {
        const float db_x = db_threshold_ + db_knee_;
        const float x = db2lin(db_x);
        float x2 = 1, db_x2 = 0;
        if (!(x < linear_threshold_)) { x2 = x * 1.001f; db_x2 = lin2db(x2); }
        float min_k = 0.1f, max_k = 10000, k = 5, slope = 1;
        // knee_threshold_ is not set yet while k is searched: knee_curve() only needs linear_threshold_
        for (int i = 0; i < 15; ++i) {
            if (!(x < linear_threshold_)) {
                const float db_y = lin2db(knee_curve(x, k));
                const float db_y2 = lin2db(knee_curve(x2, k));
                slope = (db_y2 - db_y) / (db_x2 - db_x);
            }
            if (slope < desired) max_k = k; else min_k = k;
            k = std::sqrt(min_k * max_k);
        }
        return k;
    }
    void begin_division() {
        const float desired = detector_average_;
        scaled_desired_gain_ = std::asin(desired) / float(kPi / 2);
        const bool releasing = scaled_desired_gain_ > compressor_gain_;
        float diff;
        if (scaled_desired_gain_ == 0) diff = releasing ? -1 : 1;
        else diff = lin2db(compressor_gain_ / scaled_desired_gain_);
        if (releasing) {
            max_attack_diff_db_ = -1;
            if (!std::isfinite(diff)) diff = -1;
            float x = std::clamp(diff, -12.0f, 0.0f);
            x = 0.25f * (x + 12);
            const float x2 = x * x, x3 = x2 * x, x4 = x2 * x2;
            const float frames = a_ + b_ * x + c_ * x2 + d_ * x3 + e_ * x4;
            envelope_rate_ = db2lin(5 / frames);
        } else {
            if (!std::isfinite(diff)) diff = 1;
            if (max_attack_diff_db_ == -1 || max_attack_diff_db_ < diff) max_attack_diff_db_ = diff;
            const float eff = std::max(0.5f, max_attack_diff_db_);
            envelope_rate_ = 1 - std::pow(0.25f / eff, 1 / attack_frames_);
        }
    }

    float sr_ = 44100;
    float db_threshold_ = -24, db_knee_ = 30, ratio_ = 12, attack_ = 0.003f, release_ = 0.25f;
    float linear_threshold_ = 0, slope_ = 0, k_ = 0, db_knee_threshold_ = 0, knee_threshold_ = 0, db_yknee_threshold_ = 0;
    float post_gain_ = 1, attack_frames_ = 0, sat_release_frames_ = 0;
    float a_ = 0, b_ = 0, c_ = 0, d_ = 0, e_ = 0;
    unsigned predelay_ = 264;
    float delay_[1024] = {};
    int read_ = 0, write_ = 264;
    float detector_average_ = 0, compressor_gain_ = 1, max_attack_diff_db_ = -1;
    float scaled_desired_gain_ = 1, envelope_rate_ = 1;
    uint64_t frame_ = 0;
};

// ---- the voice graph of audio.js playOne(), plus switches back to today's native synth ----
struct Options {
    enum Osc { kTable, kBlep, kNaive } osc = kTable;
    bool noise_web = true;      // false: native LFSR stepped at f, +/-0.8, no filter
    bool env_web = true;        // false: native envelope (3 ms attack, linear release over the last 30%)
    bool level_web = true;      // false: native peak (vol/15 * 0.18, no master gain)
    enum Master { kComp, kClip, kNone } master = kComp;
    bool tail = true;           // the 20 ms tail at 1e-4 after each note (web stop = t + dur + 0.02)
    bool krate = true;          // noise playbackRate read once per 128-frame quantum (Chromium k-rate)
    bool quirks = true;         // Chromium's first-quantum behaviour (see Synth::sample): oscillators read the
                                // frequency param from the quantum's frame 0; noise reads playbackRate 1.0 until the
                                // first quantum boundary after ts, ramps from there, and starts at a sub-sample offset.
                                // false: plan section 3.2 literally: the k-rate grid counts 128 frames from the
                                // voice's first frame, rate(f0) from that frame, the ramp runs over [first, first + d)
    bool noise_subsample = false;   // quirks off only: noise read index starts at (first - ts) * rate(f0) (Chromium's
                                    // sub-sample start) instead of 0
    double volume = 0.7;        // web default: master gain = volume * 0.6
    uint32_t seed = 0x45424d52u;
};


struct Voice {
    bool on = false;
    int wave = 0;
    double ts = 0;            // start time in frames (fractional, as a WebAudio start time)
    int64_t first = 0;        // first sounding frame = ceil(ts) (Chromium kRoundUp)
    int64_t stop = 0;         // exclusive end frame = ceil(stop time)
    double d = 0, h = 0, a = 0;   // frames: duration, hold end (0.7 d), attack end (3 ms)
    double f0 = 440, f1 = 440, peak = 0.1;
    // oscillator: read index (table entries, or naive phase 0..1), current frequency, per-frame ratio, table pitch
    double vri = 0, f = 440, fmul = 1;
    float pitch = 0, pstep = 0;
    // envelope: exponential segment value and per-frame ratio
    double e = 0, emul = 1;
    bool in_exp = false;
    // noise: biquad (double coefficients and state, as Chromium's Biquad), playback rate, LFSR
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    double rate = 1;
    uint32_t lfsr = 0xACE1u;
    double tri = 0;           // polyBLEP triangle integrator
    int64_t q1end = 0;        // end of the first render quantum the voice sounds in
    int64_t qoff = 0;         // frames from that quantum's start to the first frame
};

class Synth {
public:
    static constexpr int kMaxVoices = 8;
    Options o;
    int sr = 44100;
    WaveTables tables;
    float norm[4] = {1, 1, 1, 1};   // 1 / max|range 0| per shape, for the polyBLEP variant
    std::vector<float> noise;
    Compressor comp;
    float master = 0.42f;
    int steals = 0;

    void init(int sample_rate, const Options& opt) {
        o = opt;
        sr = sample_rate;
        tables.build(sr);
        measure_norms();
        noise.resize(size_t(sr));
        Mulberry32 r(o.seed);
        for (int i = 0; i < sr; ++i) noise[size_t(i)] = float(r.next() * 2 - 1);
        comp.init(float(sr));
        master = o.level_web ? float(o.volume * 0.6) : 1.0f;
        for (auto& v : voices_) v.on = false;
        order_.clear();
        frame_ = 0;
        steals = 0;
    }
    int64_t frame() const { return frame_; }

    // audio.js play() for one record, called when the render has reached frame `now` (the play call's
    // currentTime). The voice starts at ts (frames). audio.js default stealing: the voice is pushed, then while
    // more than 8 voices are listed (a voice stays listed until its stop time; onended), the oldest is killed:
    // stop() at currentTime, so it is silent from `now` on.
    void note(int wave, int f0, int f1, int ms, int vol, double ts) {
        const int64_t now = frame_;
        for (int s = 0; s < kSlots; ++s) if (voices_[s].on && voices_[s].stop <= now) retire(s);
        f0 = std::clamp(f0, 20, 20000);
        f1 = std::clamp(f1, 20, 20000);
        ms = std::clamp(ms, 1, 2000);
        vol = std::clamp(vol, 0, 15);
        if (!o.level_web && vol <= 0) return;   // native drops vol-0 records; the web plays them at 0.0002
        int slot = -1;
        for (int s = 0; s < kSlots && slot < 0; ++s) if (!voices_[s].on) slot = s;
        if (slot < 0) return;   // cannot happen: at most 8 listed + this one
        Voice& v = voices_[slot];
        v = Voice();
        v.on = true;
        v.wave = wave;
        v.ts = ts;
        v.first = int64_t(std::ceil(ts - 1e-9));
        const double dur = std::max(0.001, ms / 1000.0);
        v.d = dur * sr;
        v.h = 0.7 * v.d;
        v.a = 0.003 * sr;
        v.stop = int64_t(std::ceil(ts + v.d + (o.tail ? 0.02 * sr : 0.0) - 1e-9));
        v.f0 = f0;
        v.f1 = f1;
        v.peak = o.level_web ? std::max(0.0002, (vol / 15.0) * 0.25) : (vol / 15.0) * 0.18;
        v.lfsr = 0xACE1u ^ uint32_t(++seq_ * 2654435761u);
        if (v.lfsr == 0) v.lfsr = 0xACE1u;
        v.qoff = v.first & 127;
        v.q1end = v.first - v.qoff + 128;
        // the incremental frequency state starts at the first frame (no quirks) or at the second quantum (quirks:
        // the first quantum is computed directly in sample())
        const double t0 = double(o.quirks ? std::max(v.first, v.q1end) : v.first) - ts;
        v.fmul = (f1 == f0) ? 1.0 : std::pow(double(f1) / f0, 1.0 / v.d);
        v.f = (f1 == f0) ? f0 : f0 * std::pow(double(f1) / f0, std::min(1.0, t0 / v.d));
        v.pitch = tables.pitch(float(v.f));
        v.pstep = (f1 == f0) ? 0.0f : float(3.0 * std::log2(v.fmul));
        v.emul = std::pow(0.0001 / v.peak, 1.0 / (v.d - v.h));
        if (wave == 4 && o.noise_web) {
            const double fc = std::min(f0 * 6.0, 12000.0) / (0.5 * sr);
            if (fc < 1) {
                const double res = std::pow(10.0, 1.0 / 20.0);   // Q = 1, in dB for lowpass
                const double th = kPi * fc, alpha = std::sin(th) / (2 * res), cw = std::cos(th), beta = (1 - cw) / 2;
                const double a0 = 1 + alpha;
                v.b0 = beta / a0; v.b1 = 2 * beta / a0; v.b2 = beta / a0; v.a1 = -2 * cw / a0; v.a2 = (1 - alpha) / a0;
            }
        }
        if (wave == 2 && o.osc == Options::kBlep) v.tri = 0;
        if (wave == 4 && o.noise_web && o.quirks) {
            // AudioBufferSourceHandler: the read index starts at |start_frame_offset| * rate, with the first
            // quantum's k-rate playbackRate (the default 1.0 unless the quantum starts at or after ts)
            const double tq = double(v.first - v.qoff) - ts;
            const double r0 = tq < 0 ? 1.0 : std::min(4.0, std::max(0.05, f0 / 440.0));
            v.vri = (double(v.first) - ts) * r0;
        } else if (wave == 4 && o.noise_web && o.noise_subsample) {
            v.vri = (double(v.first) - ts) * std::min(4.0, std::max(0.05, f0 / 440.0));
        }
        order_.push_back(slot);
        while (int(order_.size()) > kMaxVoices) {
            const int victim = order_.front();
            ++steals;
            retire(victim);
        }
    }

    // frames [frame_, frame_ + n): out = after the master stage, tap = the master gain's output (pre-compressor)
    void render(float* out, float* tap, int n) {
        for (int i = 0; i < n; ++i, ++frame_) {
            float mix = 0;
            for (int s = 0; s < kSlots; ++s) {
                Voice& v = voices_[s];
                if (!v.on) continue;
                if (frame_ >= v.stop) { retire(s); continue; }
                if (frame_ < v.first) continue;
                mix += float(sample(v));
            }
            const float m = mix * master;
            float y = m;
            if (o.master == Options::kComp) y = comp.process(m);
            else if (o.master == Options::kClip) y = std::clamp(m, -0.95f, 0.95f);
            out[i] = y;
            if (tap) tap[i] = m;
        }
    }

private:
    static constexpr int kSlots = kMaxVoices + 1;

    void retire(int s) {
        voices_[s].on = false;
        auto it = std::find(order_.begin(), order_.end(), s);
        if (it != order_.end()) order_.erase(it);
    }

    void measure_norms() {
        // the peak of each shape's Fourier sum relative to the table: the table's range 0 has peak 1 by
        // construction, so norm = 1 / peak of the un-normalised sum = (table value) / (sum value) at any point
        // with a large value. polyBLEP shapes are scaled to the same harmonic amplitudes.
        const int N = tables.size;
        for (int shape = 0; shape < 4; ++shape) {
            const float* t0 = tables.table(shape, 0);
            int k = 0;
            for (int i = 0; i < N; ++i) if (std::fabs(t0[i]) > std::fabs(t0[k])) k = i;
            double sum = 0;
            const int nmax = shape == 1 ? 32 : N / 2 - 1;
            for (int n = 1; n <= nmax; ++n) {
                double b = 0;
                const double pf = 2.0 / (n * kPi);
                if (shape == 0) b = (n & 1) ? 2 * pf : 0;
                else if (shape == 1) b = 2.0 / (n * kPi) * std::sin(n * kPi * 0.25);
                else if (shape == 2) b = (n & 1) ? 2 * pf * pf * ((((n - 1) >> 1) & 1) ? -1 : 1) : 0;
                else b = pf * ((n & 1) ? 1 : -1);
                sum += b * std::sin(2 * kPi * n * k / double(N));
            }
            norm[shape] = float(t0[k] / sum);
        }
    }

    double envelope(Voice& v, double t) {   // t = frames since ts
        if (!o.env_web) {
            if (t >= v.d) return 0;
            const double u = t / v.d;
            if (t < v.a) return v.peak * t / v.a;
            if (u > 0.7) return v.peak * (1 - u) / 0.3;
            return v.peak;
        }
        // audio.js: setValueAtTime(0, ts), linearRamp(peak, ts + 3 ms), setValueAtTime(peak, ts + 0.7 d),
        // exponentialRamp(1e-4, ts + d); the value holds 1e-4 to the stop. Main case 0.7 d >= 3 ms (ms >= 5);
        // shorter notes order the events differently (see the plan).
        if (v.h >= v.a) {
            if (t < v.a) return v.peak * t / v.a;
            if (t < v.h) return v.peak;
            if (t < v.d) {
                if (!v.in_exp) { v.in_exp = true; v.e = v.peak * std::pow(0.0001 / v.peak, (t - v.h) / (v.d - v.h)); }
                else v.e *= v.emul;
                return v.e;
            }
            return 0.0001;
        }
        if (t < v.h) return 0;
        const double s0 = v.d >= v.a ? v.a : v.h;
        if (v.d >= v.a) {
            if (t < v.a) return v.peak;
            if (t < v.d) return v.peak * std::pow(0.0001 / v.peak, (t - s0) / (v.d - s0));
            return 0.0001;
        }
        if (t < v.d) return v.peak * std::pow(0.0001 / v.peak, (t - v.h) / (v.d - v.h));
        if (t < v.a) return 0.0001 + (v.peak - 0.0001) * (t - v.d) / (v.a - v.d);
        return v.peak;
    }

    static double blep(double t, double dt) {   // 2-sample polyBLEP residual
        if (t < dt) { t /= dt; return t + t - t * t - 1; }
        if (t > 1 - dt) { t = (t - 1) / dt; return t * t + t + t + 1; }
        return 0;
    }

    double sample(Voice& v) {
        const double t = double(frame_) - v.ts;
        const double env = envelope(v, t);
        double x = 0;
        if (v.wave == 4) {
            if (o.noise_web && o.krate && !o.quirks) {
                // plan section 3.2: k-rate on a grid of 128 frames from the voice's first frame
                const int64_t off = frame_ - v.first;
                if ((off & 127) == 0) {
                    auto rate_of = [](double f) { return std::min(4.0, std::max(0.05, f / 440.0)); };
                    if (v.f1 == v.f0) v.rate = rate_of(v.f0);
                    else if (double(off) >= v.d) v.rate = rate_of(v.f1);
                    else v.rate = rate_of(v.f0) * std::pow(rate_of(v.f1) / rate_of(v.f0), double(off) / v.d);
                }
            }
            if (o.noise_web) {
                if (!(o.krate && !o.quirks) && (!o.krate || (frame_ & 127) == 0 || frame_ == v.first)) {
                    // k-rate (Chromium, measured against the offline render to -100 dB): one value per 128-frame
                    // quantum, taken at the quantum's first frame q. Before ts the param holds its default 1.0; the
                    // setValueAtTime(rate(f0), ts) takes effect at the first quantum starting at or after ts (q1),
                    // and the exponential ramp runs from (q1, rate(f0)) to (ts + d, rate(f1)).
                    const int64_t q = o.krate ? (frame_ & ~int64_t(127)) : frame_;
                    auto rate_of = [](double f) { return std::min(4.0, std::max(0.05, f / 440.0)); };
                    const double q1 = o.krate ? double((int64_t(std::ceil(v.ts - 1e-9)) + 127) & ~int64_t(127)) : v.ts;
                    if (double(q) < v.ts) v.rate = 1.0;
                    else if (v.f1 == v.f0 || double(q) >= v.ts + v.d) v.rate = rate_of(double(q) >= v.ts + v.d ? v.f1 : v.f0);
                    else v.rate = rate_of(v.f0) * std::pow(rate_of(v.f1) / rate_of(v.f0), (double(q) - q1) / (v.ts + v.d - q1));
                }
                const size_t len = noise.size();
                const size_t i0 = size_t(v.vri);
                const double fr = v.vri - double(i0);
                const size_t i1 = i0 + 1 >= len ? i0 + 1 - len : i0 + 1;
                const float xin = float((1.0 - fr) * noise[i0] + fr * noise[i1]);
                v.vri += v.rate;
                if (v.vri >= double(len)) v.vri -= double(len);
                const float y = float(v.b0 * xin + v.b1 * v.x1 + v.b2 * v.x2 - v.a1 * v.y1 - v.a2 * v.y2);
                v.x2 = v.x1; v.x1 = xin; v.y2 = v.y1; v.y1 = y;
                x = y;
            } else {
                const double f = v.f;
                v.vri += f / sr;
                if (v.vri >= 1.0) v.vri -= std::floor(v.vri);
                if (v.vri < f / sr * 2.0) {
                    const uint32_t bit = ((v.lfsr >> 0) ^ (v.lfsr >> 2) ^ (v.lfsr >> 3) ^ (v.lfsr >> 5)) & 1u;
                    v.lfsr = (v.lfsr >> 1) | (bit << 15);
                }
                x = (v.lfsr & 1u) ? 0.8 : -0.8;
                advance_freq(v, t);
            }
            return x * env;
        }
        double fq = v.f;
        float pq = v.pitch;
        const bool first_q = o.quirks && frame_ < v.q1end;
        if (first_q) {
            // OscillatorHandler (a-rate) takes phase increments [0, n) of the quantum for the voice's first n frames:
            // voice frame j uses the param value at quantum frame j, i.e. the default 440 Hz before the start frame
            const int64_t g = frame_ - v.qoff;
            if (g < v.first) fq = 440.0;
            else if (v.f1 == v.f0 || double(g) - v.ts >= v.d) fq = double(g) - v.ts >= v.d ? v.f1 : v.f0;
            else fq = v.f0 * std::pow(v.f1 / v.f0, (double(g) - v.ts) / v.d);
            pq = tables.pitch(float(fq));
        }
        const double f = std::min(fq, 0.5 * sr);
        if (o.osc == Options::kTable) {
            const int shape = v.wave == 1 ? 1 : v.wave == 2 ? 2 : v.wave == 3 ? 3 : 0;
            const float p = std::clamp(pq, 0.0f, float(tables.ranges - 1));
            const int r1 = int(p);
            const int r2 = r1 < tables.ranges - 1 ? r1 + 1 : r1;
            const float tf = p - float(r1);
            const float* hi = tables.table(shape, r1);
            const float* lo = tables.table(shape, r2);
            const unsigned mask = unsigned(tables.size - 1);
            unsigned i0 = unsigned(v.vri);
            const double fr = double(float(v.vri)) - double(i0);   // Chromium: static_cast<float>(vri) - index
            const unsigned i1 = (i0 + 1) & mask;
            i0 &= mask;
            const double sh = (1 - fr) * hi[i0] + fr * hi[i1];
            const double sl = (1 - fr) * lo[i0] + fr * lo[i1];
            x = float((1 - tf) * sh + tf * sl);
            v.vri += f * tables.rate_scale;
            v.vri -= std::floor(v.vri / tables.size) * tables.size;
        } else {
            const double dt = f / sr;
            const double ph = v.vri;
            if (o.osc == Options::kNaive) {
                switch (v.wave) {
                    case 1: x = ph < 0.25 ? 1.0 : -1.0; break;
                    case 2: x = 1.0 - 4.0 * std::fabs(ph - 0.5); break;
                    case 3: x = 2.0 * ph - 1.0; break;
                    default: x = ph < 0.5 ? 1.0 : -1.0; break;
                }
            } else {   // polyBLEP, phase-aligned with the web tables and scaled to their harmonic amplitudes
                auto sq = [&](double p, double duty) {
                    double y = p < duty ? 1.0 : -1.0;
                    y += blep(p, dt);
                    double q = p - duty;
                    if (q < 0) q += 1;
                    return y - blep(q, dt);
                };
                switch (v.wave) {
                    case 1: x = 0.5 * (sq(ph, 0.25) + 0.5) * norm[1]; break;   // DC removed; web b_n are half
                    case 2: {
                        double p2 = ph + 0.25;
                        if (p2 >= 1) p2 -= 1;
                        v.tri = v.tri * 0.9995 + 4 * dt * sq(p2, 0.5);
                        x = v.tri * norm[2];
                        break;
                    }
                    case 3: {
                        double p2 = ph + 0.5;
                        if (p2 >= 1) p2 -= 1;
                        x = (2 * p2 - 1 - blep(p2, dt)) * norm[3];
                        break;
                    }
                    default: x = sq(ph, 0.5) * norm[0]; break;
                }
            }
            v.vri += dt;
            if (v.vri >= 1.0) v.vri -= std::floor(v.vri);
        }
        if (!first_q) advance_freq(v, t);
        return x * env;
    }

    void advance_freq(Voice& v, double t) {
        if (v.fmul == 1.0) return;
        if (t + 1 >= v.d) { v.f = v.f1; v.pitch = tables.pitch(float(v.f1)); v.fmul = 1.0; return; }
        v.f *= v.fmul;
        v.pitch += v.pstep;
    }

    Voice voices_[kSlots];
    std::vector<int> order_;
    int64_t frame_ = 0;
    uint64_t seq_ = 0;
};

}  // namespace webport
