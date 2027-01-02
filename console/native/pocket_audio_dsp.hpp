// console/native/pocket_audio_dsp.hpp - the DSP building blocks of the native Ember Pocket synth, a port of what the
// web engine (web/console/audio.js playOne()) does through Web Audio in Chromium. SDL-free and header-only.
// Spec and measurements: docs/planning/plan_NATIVE_AUDIO_PARITY.md (section 3).
//
//   Mulberry32       the noise generator (the web harness seeds Math.random with it, so buffers match)
//   WaveTables       band-limited square / 25% pulse / triangle / sawtooth tables (Chromium's PeriodicWave)
//   lowpass_coeffs   BiquadFilterNode lowpass coefficients (Chromium biquad.cc, Q in dB)
//   Envelope         the audio.js gain automation: 3 ms linear attack, hold to 0.7 d, exponential release to 1e-4
//   Compressor       Chromium's DynamicsCompressor with the WebAudio default parameters
//
// The Compressor and WaveTables are derived from Chromium (third_party/blink/renderer/platform/audio/
// dynamics_compressor.cc and modules/webaudio/periodic_wave.cc), which carry this notice (also in THIRD_PARTY_NOTICES.txt):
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

#include "pocket_audio_kern.hpp"

namespace ember::pocket::dsp {

constexpr double kPi = 3.14159265358979323846;

// ---- mulberry32: the noise generator ----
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

// The shared noise buffer: one second of white noise in [-1, 1) (audio.js getNoise()), looped by every noise voice.
inline std::vector<float> make_noise_buffer(int sample_rate, uint32_t seed = 0x45424d52u) {
    std::vector<float> n(static_cast<size_t>(sample_rate));
    Mulberry32 r(seed);
    for (auto& v : n) v = float(r.next() * 2 - 1);
    return n;
}

// The oscillator's read position wrapped into [0, size): v - floor(v / size) * size, without the division. For v in [0, 2 size), `size` a power of two
// (the wave tables are 2048, 4096 or 16384 long, so v / size is exact and floor(v / size) is 1 exactly when v >= size), "subtract one turn when it is
// over" is the same double bit for bit. The caller keeps its position in [0, size) and the step in [0, size / 2] (pocket_audio.hpp clamps every
// frequency to 20..20,000 Hz on arrival and the step to half a turn), so a position is under 1.5 turns before the wrap. The select is the whole of it:
// a second compare on the position (a guard against values the synth cannot make) measured as slow as the division on the handheld's in-order core,
// because the position is the loop-carried value. Outside [0, 2 size) the result is not the original's (and -0 stays -0).
inline double wrap_phase(double v, int size) {
    const double s = double(size);
    return v - (v >= s ? s : 0.0);                           // a select of the constant, not a branch: v - 0.0 is v
}

// ---- band-limited wavetables, built as Chromium's PeriodicWaveImpl::CreateBandLimitedTables ----
class WaveTables {
public:
    static constexpr int kShapes = 4;   // 0 square, 1 pulse 25% (32 harmonics), 2 triangle, 3 sawtooth
    int size = 4096, ranges = 36;
    double lowest = 0, rate_scale = 0;
    static constexpr int kGuard = 4;   // behind every table its first sample once more, so "this entry and the next" is one read at the end too
    std::vector<float> t;   // [shape][range][size + kGuard]

    void build(int sample_rate) {
        size = sample_rate <= 24000 ? 2048 : sample_rate <= 88200 ? 4096 : 16384;
        ranges = int(0.5 + 3 * std::log2(double(size)));
        lowest = 0.5 * sample_rate / (size / 2);
        rate_scale = double(size) / sample_rate;
        t.assign(size_t(kShapes) * ranges * (size + kGuard), 0.0f);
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
                float* dst = &t[(size_t(shape) * ranges + r) * (size + kGuard)];
                for (int k = 0; k < size; ++k) dst[k] = float(X[k].real());
                if (r == 0) {
                    float mx = 0;
                    for (int k = 0; k < size; ++k) mx = std::max(mx, std::fabs(dst[k]));
                    if (mx > 0) norm = 1.0f / mx;
                }
                for (int k = 0; k < size; ++k) dst[k] *= norm;
                for (int k = 0; k < kGuard; ++k) dst[size + k] = dst[k];
            }
        }
    }
    const float* table(int shape, int range) const { return &t[(size_t(shape) * ranges + range) * (size + kGuard)]; }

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

// exp(y) for y from -700 to 0, relative error under 1e-12: rounded to a float it is libm's value but for one in about 100,000. The compressor asks for
// it at every loud sample, and libm's call costs more there than all the rest of the sample.
inline double exp_neg(double y) {
    static constexpr double kT[16] = {1.0, 1.0442737824274138, 1.0905077326652577, 1.1387886347566916, 1.189207115002721, 1.241857812073484,
                                      1.2968395546510096, 1.3542555469368927, 1.4142135623730951, 1.4768261459394993, 1.5422108254079407,
                                      1.6104903319492543, 1.681792830507429, 1.7562521603732995, 1.8340080864093424, 1.9152065613971474};   // 2^(i / 16)
    const int64_t n = int64_t(y * 23.083120654223414 - 0.5);                                       // y * 16 / ln 2, to the nearest
    const double r = y - double(n) * 0.043321698784996581;
    const double e = 1.0 + r * (1.0 + r * (0.5 + r * (1.0 / 6 + r * (1.0 / 24 + r * (1.0 / 120)))));
    double scale;
    const uint64_t bits = uint64_t(1023 + (n >> 4)) << 52;
    std::memcpy(&scale, &bits, 8);
    return e * kT[n & 15] * scale;
}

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
        sat_rate_floor_ = db2lin(2.0f / sat_release_frames_) - 1;
        predelay_ = unsigned(0.006f * sr_);
        if (predelay_ > 1023) predelay_ = 1023;
        std::fill(std::begin(delay_), std::end(delay_), 0.0f);
        read_ = 0;
        write_ = int(predelay_);
        detector_average_ = 0;
        compressor_gain_ = 1;
        max_attack_diff_db_ = -1;
        frame_ = 0;
        last_div_ = State{};
        have_last_ = false;
        idle_ = false;
        zero_run_ = 0;
        skipped_ = 0;
    }
    // What silence brings the compressor to. After init() it does not stand there: it takes about 16,000 samples (a third of a second) until the
    // gain has settled, and what sounds in that time fades in. Run once where the scheduler is made, never on the audio thread.
    void learn_rest() {
        Compressor c;
        c.init(sr_);
        for (int i = 0; i < (1 << 19) && !c.idle_; ++i) c.process(0.0f);
        rest_ = c.last_div_;
        has_rest_ = c.idle_;
    }
    // A new game: nothing of the last sound is left, and the gain stands as after a long silence, so the first note is not faded in. The phase of
    // the divisions (frame_) goes on: what comes next is bit for bit what it is after real silence. Without learn_rest() the same as init().
    void rest() {
        if (!has_rest_) { init(sr_); return; }
        std::fill(std::begin(delay_), std::end(delay_), 0.0f);
        detector_average_ = rest_.avg; compressor_gain_ = rest_.gain; envelope_rate_ = rest_.env_rate;
        scaled_desired_gain_ = rest_.desired; max_attack_diff_db_ = rest_.max_diff;
        last_div_ = State{}; have_last_ = false; idle_ = false; zero_run_ = 0;
    }
    // state is live: copying a Compressor copies its delay line; reset by init()
    float makeup() const { return post_gain_; }
    unsigned predelay() const { return predelay_; }

    // one sample; division parameters (32 frames, aligned to frame 0) are refreshed on each division start
    float process(float x) {
        const bool pz = (x == 0.0f) && !std::signbit(x);   // bitwise +0.0f
        if (!pz) { zero_run_ = 0; idle_ = false; have_last_ = false; }
        if ((frame_ & 31) == 0) {
            const State s{detector_average_, compressor_gain_, envelope_rate_, scaled_desired_gain_, max_attack_diff_db_};
            // the state is bit-identical one division apart after >= 1024 +0.0f inputs: a verified fixed point
            if (pz && have_last_ && zero_run_ >= 1024 && std::memcmp(&s, &last_div_, sizeof s) == 0) idle_ = true;
            last_div_ = s;
            have_last_ = true;
            begin_division();
        }
        ++frame_;
        delay_[write_] = x;
        const float abs_input = std::fabs(x);
        float attenuation, rate;
        if (abs_input < linear_threshold_) {
            // below the threshold the static curve is the identity: attenuation is exactly 1 and the 2 dB
            // detector rate is a constant (the same float expression, evaluated once in init)
            attenuation = 1;
            rate = attenuation > detector_average_ ? sat_rate_floor_ : 1;
        } else {
            const float shaped = saturate(abs_input, k_);
            attenuation = abs_input <= 0.0001f ? 1 : shaped / abs_input;
            const float db_atten = std::max(2.0f, -lin2db(attenuation));
            const float db_per_frame = db_atten / sat_release_frames_;
            const float sat_release_rate = db2lin(db_per_frame) - 1;
            rate = attenuation > detector_average_ ? sat_release_rate : 1;
        }
        detector_average_ += (attenuation - detector_average_) * rate;
        detector_average_ = std::min(1.0f, detector_average_);
        if (!std::isfinite(detector_average_)) detector_average_ = 1;
        if (envelope_rate_ < 1) compressor_gain_ += (scaled_desired_gain_ - compressor_gain_) * envelope_rate_;
        else { compressor_gain_ *= envelope_rate_; compressor_gain_ = std::min(1.0f, compressor_gain_); }
        // sin(float(pi/2) * 1) rounds to exactly 1.0f, so an idle compressor needs no sine
        const float warp = compressor_gain_ == 1.0f ? 1.0f : float(std::sin(double(float(kPi / 2) * compressor_gain_)));
        const float y = delay_[read_] * (post_gain_ * warp);
        read_ = (read_ + 1) & 1023;
        write_ = (write_ + 1) & 1023;
        if (pz && zero_run_ < (1 << 30)) ++zero_run_;
        return y;
    }

    // n samples in place: what n calls of process() give, to within the last digits of a float (-130 dB: the sine of the gain is a polynomial
    // here). The detector and the gain feed back from sample to sample and stay one chain each; what they are multiplied into is done four at a time.
    void process_block(float* b, int n) {
        float g[32], past[32];
        for (int i = 0; i < n;) {
            const int m = std::min(n - i, 32 - int(frame_ & 31));       // to the end of this division
            float* x = b + i;
            int last = -1;                                               // the last input that is not bitwise +0.0f
            for (int k = 0; k < m; ++k) { uint32_t u; std::memcpy(&u, x + k, 4); if (u != 0) last = k; }
            const bool pz = last < 0 || [&] { uint32_t u; std::memcpy(&u, x, 4); return u == 0; }();
            if (!pz) { zero_run_ = 0; idle_ = false; have_last_ = false; }
            if ((frame_ & 31) == 0) {
                const State s{detector_average_, compressor_gain_, envelope_rate_, scaled_desired_gain_, max_attack_diff_db_};
                if (pz && have_last_ && zero_run_ >= 1024 && std::memcmp(&s, &last_div_, sizeof s) == 0) idle_ = true;
                last_div_ = s;
                have_last_ = true;
                begin_division();
            }
            frame_ += uint64_t(m);
            if (last >= 1) { idle_ = false; have_last_ = false; }
            zero_run_ = last >= 0 ? m - 1 - last : std::min(1 << 30, zero_run_ + m);
            float avg = detector_average_, gain = compressor_gain_;
            const float rate = envelope_rate_, want = scaled_desired_gain_;
            const bool attack = rate < 1;
            for (int k = 0; k < m; ++k) {
                const float a = std::fabs(x[k]);
                float att = 1, r;
                if (a < linear_threshold_) r = att > avg ? sat_rate_floor_ : 1;
                else {
                    const float shaped = saturate(a, k_);
                    att = a <= 0.0001f ? 1 : shaped / a;
                    if (!(att > avg)) r = 1;
                    else if (att > 0.7945f) r = sat_rate_floor_;            // less than 2 dB: the floor of the rate, without its logarithm and power
                    else r = db2lin(std::max(2.0f, -lin2db(att)) / sat_release_frames_) - 1;
                }
                avg += (att - avg) * r;
                avg = std::min(1.0f, avg);                                  // (also what a value that is not a number becomes)
                if (attack) gain += (want - gain) * rate; else { gain *= rate; gain = std::min(1.0f, gain); }
                g[k] = gain;
            }
            detector_average_ = avg; compressor_gain_ = gain;
            // the delay line: the new samples go in, those of 6 ms ago come out (at least 192 samples behind, so the two never meet)
            const int w1 = std::min(m, 1024 - write_), r1 = std::min(m, 1024 - read_);
            std::memcpy(delay_ + write_, x, size_t(w1) * sizeof(float));
            if (w1 < m) std::memcpy(delay_, x + w1, size_t(m - w1) * sizeof(float));
            const float* from = delay_ + read_;
            if (r1 < m) { std::memcpy(past, from, size_t(r1) * sizeof(float)); std::memcpy(past + r1, delay_, size_t(m - r1) * sizeof(float)); from = past; }
            kern::warp(from, g, post_gain_, x, m);
            read_ = (read_ + m) & 1023;
            write_ = (write_ + m) & 1023;
            i += m;
        }
    }

    // Idle skip (silence): true when the last >= 1024 inputs were +0.0f and the detector and gain sit at a fixed point.
    // On silence they converge to a point that is not gain 1 (the average sticks where (1 - avg) * rate falls below half
    // an ulp), so the "gain == 1" shortcut above never fires at idle and every idle sample would pay a sin.
    bool idle() const { return idle_; }
    // Equivalent to process(+0.0f) n times while idle(): all 1024 delay slots hold +0.0f, so every output is +0.0f and the
    // ring positions are interchangeable; the detector and gain are at a verified fixed point (their per-sample updates
    // are monotone, and they were bit-identical one division apart), so only the counters move.
    void skip(int n) {
        frame_ += uint64_t(n);
        skipped_ += n;
    }
    int64_t skipped() const { return skipped_; }

private:
    static float db2lin(float db) { return std::pow(10.0f, 0.05f * db); }
    static float lin2db(float x) { return x > 0 ? 20.0f * std::log10(x) : -1000.0f; }
    float knee_curve(float x, float k) const {
        if (x < linear_threshold_) return x;
        const float y = -k * (x - linear_threshold_);
        return linear_threshold_ + (1 - float(y > -700.0f ? exp_neg(double(y)) : std::exp(double(y)))) / k;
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
    float post_gain_ = 1, attack_frames_ = 0, sat_release_frames_ = 0, sat_rate_floor_ = 0;
    float a_ = 0, b_ = 0, c_ = 0, d_ = 0, e_ = 0;
    unsigned predelay_ = 264;
    float delay_[1024] = {};
    int read_ = 0, write_ = 264;
    float detector_average_ = 0, compressor_gain_ = 1, max_attack_diff_db_ = -1;
    float scaled_desired_gain_ = 1, envelope_rate_ = 1;
    uint64_t frame_ = 0;
    struct State { float avg, gain, env_rate, desired, max_diff; };   // the five floats that carry between divisions
    State last_div_{};
    State rest_{};           // learn_rest(): the fixed point of silence
    bool has_rest_ = false;
    bool have_last_ = false, idle_ = false;
    int zero_run_ = 0;       // consecutive inputs that were bitwise +0.0f (saturates at 1 << 30)
    int64_t skipped_ = 0;    // samples skipped (test hook)
};

// ---- BiquadFilterNode lowpass (Chromium platform/audio/biquad.cc): Q is in dB, the default is 1 ----
struct BiquadCoeffs {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};

inline BiquadCoeffs lowpass_coeffs(double fc_hz, int sample_rate, double q_db = 1.0) {
    BiquadCoeffs c;                                   // pass-through when fc is at or above Nyquist
    const double fc = fc_hz / (0.5 * sample_rate);    // normalised to Nyquist
    if (fc >= 1.0) return c;
    if (fc <= 0.0) { c.b0 = c.b1 = c.b2 = 0; return c; }
    const double res = std::pow(10.0, q_db / 20.0);
    const double w0 = kPi * fc, alpha = std::sin(w0) / (2 * res), cw = std::cos(w0), beta = (1 - cw) / 2;
    const double a0 = 1 + alpha;
    c.b0 = beta / a0;
    c.b1 = 2 * beta / a0;
    c.b2 = beta / a0;
    c.a1 = -2 * cw / a0;
    c.a2 = (1 - alpha) / a0;
    return c;
}

// |H(e^jw)| of a biquad at frequency f (for tests)
inline double biquad_magnitude(const BiquadCoeffs& c, double f, int sample_rate) {
    const double w = 2 * kPi * f / sample_rate;
    const std::complex<double> z1 = std::polar(1.0, -w), z2 = std::polar(1.0, -2 * w);
    return std::abs((c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2));
}

// ---- the audio.js gain automation (lines 110 to 114), one value per output frame, consecutive from t = 0 ----
//   setValueAtTime(0, t); linearRampToValueAtTime(peak, t + 3 ms); setValueAtTime(peak, t + 0.7 dur);
//   exponentialRampToValueAtTime(1e-4, t + dur); osc.stop(t + dur + 20 ms)
// Notes of 5 ms and longer (every game note) are the plain case. At ms 3 and 4 the events are ordered
// differently (hold start before the end of the attack) and at ms 1 and 2 the exponential ends before the attack
// does, so the gain then ramps back up to peak and holds to the stop: the web plays those as ~21 ms notes at
// full level. That is the reference behaviour, matched here (plan 3.4); the 20 ms tail is dropped otherwise (3.5).
struct Envelope {
    double peak = 0.1, d = 1, h = 0, a = 0, e = 0, emul = 1;
    bool in_exp = false;
    int64_t stop = 1;   // first frame at which the voice is gone

    void init(double peak_, int ms, int sample_rate) {
        peak = peak_;
        d = std::max(0.001, ms / 1000.0) * sample_rate;
        h = 0.7 * d;
        a = 0.003 * sample_rate;
        in_exp = false;
        emul = std::pow(0.0001 / peak, 1.0 / (d - h));
        stop = int64_t(std::ceil(d - 1e-9));
        if (d < a) stop = int64_t(std::ceil(d + 0.02 * sample_rate - 1e-9));
        if (stop < 1) stop = 1;
    }

    // The lead's legato envelope (plan_MUSIC_SLIDE 6, 7): a linear move from `from` to the peak over `lin_n` frames (the
    // 3 ms attack of a new voice from 0, or 5 ms from the held level of a continuation), then either today's hold to 70%
    // and exponential tail (the note's end at d), or, for a note slurred onward (HOLD), the peak until d + 60 ms and an
    // exponential release to 1e-4 over 30 ms. Plain notes never use it: init() and the branch of next() below are untouched.
    bool ext = false, hold = false;
    double from = 0, lin_n = 0, hold_end = 0, rel_n = 0;
    void init_ext(double peak_, double from_, int ms, bool hold_, double lin_ms, int sample_rate) {
        peak = peak_;
        ext = true;
        tail_mul = 0;
        hold = hold_;
        from = from_;
        d = std::max(0.001, ms / 1000.0) * sample_rate;
        h = 0.7 * d;
        lin_n = std::min(lin_ms * 0.001 * sample_rate, d);
        hold_end = d + 0.060 * sample_rate;
        rel_n = 0.030 * sample_rate;
        in_exp = false;
        stop = int64_t(std::ceil((hold ? hold_end + rel_n : d) - 1e-9));
        if (stop < 1) stop = 1;
    }
    // A soft tone (voice(wave + 8, vol)): up in a straight line over the first 40%, down to nothing over the rest. No edge anywhere.
    bool soft = false;
    void init_soft(double peak_, int ms, int sample_rate) {
        peak = peak_;
        ext = true;
        tail_mul = 0;
        soft = true;
        d = std::max(0.001, ms / 1000.0) * sample_rate;
        h = d;
        lin_n = 0.4 * d;
        stop = int64_t(std::ceil(d - 1e-9));
        if (stop < 1) stop = 1;
    }
    void init_pad(double peak_, int ms, int sample_rate) {
        peak = peak_;
        ext = true;
        tail_mul = 0;
        hold = true;
        from = 0.0;
        d = std::max(0.001, ms / 1000.0) * sample_rate;
        h = d;
        lin_n = std::min(0.045 * sample_rate, d);   // 45 ms soft pad attack
        hold_end = d;
        rel_n = 0.180 * sample_rate;                // 180 ms exponential release
        in_exp = false;
        stop = int64_t(std::ceil((hold_end + rel_n) - 1e-9));
        if (stop < 1) stop = 1;
    }
    double next_ext(int64_t t) const {
        const double x = double(t);
        if (soft) return x < lin_n ? peak * x / lin_n : (x < d ? peak * (d - x) / (d - lin_n) : 0.0);
        if (x < lin_n) return from + (peak - from) * x / lin_n;
        if (hold) {
            if (x < hold_end) return peak;
            if (x < hold_end + rel_n) return peak * std::pow(0.0001 / peak, (x - hold_end) / rel_n);
            return 0.0001;
        }
        if (x < h) return peak;
        if (x < d) return peak * std::pow(0.0001 / peak, (x - h) / (d - h));
        return 0.0001;
    }

    // The envelope from frame t on as one piece: a straight line v0 + k * dv, or (mul != 1) a decay v0 * mul^k, for the next n frames. None (n = 0) for
    // the notes of 1 to 4 ms, whose pieces overlap: those go frame by frame through next().
    struct Piece { double v0 = 0, dv = 0, mul = 1; int64_t n = 0; };
    Piece piece(int64_t t) {
        const double x = double(t);
        auto until = [&](double end) { return std::max<int64_t>(1, int64_t(std::ceil(end - 1e-9)) - t); };
        constexpr int64_t kForever = int64_t(1) << 40;
        if (!ext) {
            if (h < a) return {};
            if (x < a) return {peak * x / a, peak / a, 1, until(a)};
            if (x < h) return {peak, 0, 1, until(h)};
            if (x < d) return {peak * std::pow(0.0001 / peak, (x - h) / (d - h)), 0, emul, until(d)};
            return {0.0001, 0, 1, kForever};
        }
        if (soft) {
            if (x < lin_n) return {peak * x / lin_n, peak / lin_n, 1, until(lin_n)};
            if (x < d) return {peak * (d - x) / (d - lin_n), -peak / (d - lin_n), 1, until(d)};
            return {0, 0, 1, kForever};
        }
        if (x < lin_n) return {from + (peak - from) * x / lin_n, (peak - from) / lin_n, 1, until(lin_n)};
        const double down = hold ? hold_end : h, len = hold ? rel_n : d - h;
        if (x < down) return {peak, 0, 1, until(down)};
        if (x < down + len) {
            if (tail_mul == 0) tail_mul = std::pow(0.0001 / peak, 1.0 / len);
            return {peak * std::pow(0.0001 / peak, (x - down) / len), 0, tail_mul, until(down + len)};
        }
        return {0.0001, 0, 1, kForever};
    }
    double tail_mul = 0;      // the decay of the legato and pad tails, worked out when it is first needed

    double next(int64_t t) {
        if (ext) return next_ext(t);
        if (h >= a) {
            if (t < a) return peak * double(t) / a;
            if (t < h) return peak;
            if (t < d) {
                if (!in_exp) { in_exp = true; e = peak * std::pow(0.0001 / peak, (double(t) - h) / (d - h)); }
                else e *= emul;
                return e;
            }
            return 0.0001;
        }
        if (t < h) return 0;
        if (d >= a) {
            if (t < a) return peak;
            if (t < d) return peak * std::pow(0.0001 / peak, (double(t) - a) / (d - a));
            return 0.0001;
        }
        if (t < d) return peak * std::pow(0.0001 / peak, (double(t) - h) / (d - h));
        if (t < a) return 0.0001 + (peak - 0.0001) * (double(t) - d) / (a - d);
        return peak;
    }
};

}  // namespace ember::pocket::dsp
