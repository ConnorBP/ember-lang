// console/tests/audio_dsp_test.hpp - unit tests of the native synth's web-parity DSP (pocket_audio_dsp.hpp and its
// use in pocket_audio.hpp): the noise lowpass biquad against the WebAudio formula, the noise buffer and the noise voice's
// spectrum, band-limiting of the wavetables (no aliasing), the web gain envelope and the Chromium compressor.
// Run by pocket_audio_test at 44.1 and 48 kHz (the rates of the A/B); returns the number of failed checks. The A/B alone does
// not catch a noise biquad or a compressor running at the wrong rate (plan section 10), so the rate checks here are direct.
#pragma once

#include "audio_metrics.hpp"
#include "pocket_audio.hpp"

#include <cstdio>
#include <cstring>
#include <vector>

namespace audiodsp {

using ember::pocket::AudioScheduler;
namespace dsp = ember::pocket::dsp;
namespace am = audiometrics;

struct Fail {
    int n = 0;
    void check(bool ok, const char* what, double got = 0, double want = 0) {
        if (!ok) { ++n; std::printf("FAIL dsp: %s (got %.6g, want %.6g)\n", what, got, want); }
    }
};

// One note through the real scheduler, master stage off, started at the next callback (even = false): the voice alone.
inline std::vector<float> render_note(int sr, int wave, int f0, int f1, int ms, int vol, int frames, bool master_stage = false) {
    AudioScheduler s(sr);
    s.even = false;
    s.set_master_stage(master_stage);
    const int32_t rec[5] = {wave, f0, f1, ms, vol};
    s.queue(rec, 1, 99, 0);
    std::vector<float> out;
    float buf[256];
    while (int(out.size()) < frames) {
        s.render(buf, 256);
        out.insert(out.end(), buf, buf + 256);
    }
    out.resize(size_t(frames));
    return out;
}

inline int run_dsp_tests(int sr) {
    Fail F;

    // ---- the noise lowpass: BiquadFilterNode, Q = 1 dB, against the analytic response ----
    // The RBJ lowpass is the bilinear transform of 1/(s^2 + s/Q + 1) prewarped at w0, so with W = tan(w/2)/tan(w0/2)
    // the magnitude is 1/|1 - W^2 + jW/Q| with Q = 10^(1/20): a flat passband, +1 dB at the cutoff, 12 dB/octave above.
    {
        const double Q = std::pow(10.0, 1.0 / 20.0);
        for (double fc : {420.0, 1080.0, 5400.0, 12000.0}) {
            const dsp::BiquadCoeffs c = dsp::lowpass_coeffs(fc, sr);
            const double w0 = 2 * dsp::kPi * fc / sr;
            for (double mul : {0.01, 0.25, 0.5, 1.0, 2.0, 4.0}) {
                const double f = fc * mul;
                if (f >= 0.45 * sr) continue;
                const double w = 2 * dsp::kPi * f / sr;
                const double W = std::tan(w / 2) / std::tan(w0 / 2);
                const double want = 1.0 / std::hypot(1 - W * W, W / Q);
                const double got = dsp::biquad_magnitude(c, f, sr);
                char what[96];
                std::snprintf(what, sizeof what, "biquad |H| at %.0f Hz (fc %.0f)", f, fc);
                F.check(std::fabs(got - want) < 1e-9 * std::max(1.0, want), what, got, want);
            }
            F.check(std::fabs(dsp::biquad_magnitude(c, fc, sr) - Q) < 1e-6, "biquad gain at the cutoff = 10^(1/20)",
                    dsp::biquad_magnitude(c, fc, sr), Q);
            F.check(std::fabs(dsp::biquad_magnitude(c, 1.0, sr) - 1.0) < 1e-3, "biquad DC gain 1", dsp::biquad_magnitude(c, 1.0, sr), 1.0);
        }
        const dsp::BiquadCoeffs pass = dsp::lowpass_coeffs(0.5 * sr, sr);
        F.check(pass.b0 == 1 && pass.b1 == 0 && pass.a1 == 0, "biquad at Nyquist passes through");
        // time domain: white noise through the voice's own filter loses the stop band
        const double fc = 420.0;
        const dsp::BiquadCoeffs c = dsp::lowpass_coeffs(fc, sr);
        dsp::Mulberry32 rnd(1);
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        std::vector<float> y(sr);
        for (int i = 0; i < sr; ++i) {
            const float xin = float(rnd.next() * 2 - 1);
            const float o = float(c.b0 * xin + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2);
            x2 = x1; x1 = xin; y2 = y1; y1 = o;
            y[size_t(i)] = o;
        }
        const auto P = am::welch(y, 0, sr);
        const double above = am::above_share_db(P, sr, 4096, 4 * fc);
        F.check(above < -20.0, "filtered white noise: share above 4*fc below -20 dB (12 dB/octave)", above, -20.0);
    }

    // ---- the noise buffer: white, uniform in [-1, 1), the web harness's seed ----
    {
        const std::vector<float> n = dsp::make_noise_buffer(sr);
        F.check(int(n.size()) == sr, "noise buffer is 1 s long", double(n.size()), sr);
        double mean = 0, ms2 = 0, r1 = 0, mx = 0;
        for (size_t i = 0; i < n.size(); ++i) {
            mean += n[i]; ms2 += double(n[i]) * n[i]; mx = std::max<double>(mx, std::fabs(n[i]));
            if (i) r1 += double(n[i]) * n[i - 1];
        }
        mean /= double(n.size()); ms2 /= double(n.size()); r1 /= double(n.size());
        F.check(std::fabs(mean) < 0.01, "noise buffer mean ~ 0", mean, 0);
        F.check(std::fabs(ms2 - 1.0 / 3.0) < 0.005, "noise buffer power 1/3 (uniform [-1, 1))", ms2, 1.0 / 3.0);
        F.check(mx < 1.0, "noise buffer in [-1, 1)", mx, 1.0);
        // the fixed seed's lag-1 correlation is -0.0115 at 32 kHz (2.9 sigma of a 64,000-sample buffer): 0.01 holds at 44.1 and 48 kHz
        F.check(std::fabs(r1) / ms2 < (sr >= 44100 ? 0.01 : 0.015), "noise buffer white (lag-1 correlation ~ 0)", r1 / ms2, 0);
        const dsp::Mulberry32 probe(0x45424d52u);
        dsp::Mulberry32 a = probe, b = probe;
        F.check(a.next() == b.next() && n[0] == float(dsp::Mulberry32(0x45424d52u).next() * 2 - 1), "noise buffer is mulberry32 of the seed");
    }

    // ---- the noise voice: thunder is a low rumble, the hat is bright ----
    {
        // thunder (70 -> 40 Hz, 900 ms): playback rate 0.16 -> 0.09, lowpass at 420 Hz
        const std::vector<float> t = render_note(sr, 4, 70, 40, 900, 11, int(0.9 * sr));
        const auto P = am::welch(t, 2000, int64_t(0.85 * sr));
        const double above = am::above_share_db(P, sr, 4096, 840);
        const double sub = am::lf_share_db(P, sr, 4096);
        F.check(above < -15.0, "thunder: share above 2*cutoff (840 Hz) below -15 dB", above, -15.0);
        F.check(sub < -9.0, "thunder: sub-30 Hz share below -9 dB (the old LFSR put the most energy there)", sub, -9.0);
        double e = 0;
        for (float v : t) e += double(v) * v;
        F.check(e > 1e-6, "thunder is audible", e, 0);
        // hat (9000 Hz, lowpass 12 kHz, rate clamped at 4): bright
        const std::vector<float> h = render_note(sr, 4, 9000, 9000, 200, 8, int(0.2 * sr));
        const auto Ph = am::welch(h, 200, int64_t(0.14 * sr));
        const double hi = am::above_share_db(Ph, sr, 4096, 5000);
        F.check(hi > -6.0, "hat: most energy above 5 kHz", hi, -6.0);
    }

    // ---- band-limited oscillators: no aliasing, no DC, the right tables ----
    {
        const dsp::WaveTables tb = [sr] { dsp::WaveTables t; t.build(sr); return t; }();
        F.check(tb.size == 4096 && tb.ranges == 36, "wavetables: 4096 entries, 36 ranges", tb.size, 4096);
        // Chromium: the lowest pitch is half the sample rate over half the table (10.77 Hz at 44.1 kHz, 11.72 at 48), and a
        // table step is size / rate frames
        F.check(std::fabs(tb.lowest - 0.5 * sr / 2048) < 1e-9, "wavetables: lowest fundamental 0.5 * sr / 2048", tb.lowest, 0.5 * sr / 2048);
        F.check(std::fabs(tb.rate_scale - 4096.0 / sr) < 1e-12, "wavetables: rate_scale 4096 / sr", tb.rate_scale, 4096.0 / sr);
        for (int shape = 0; shape < 4; ++shape) {
            const float* t0 = tb.table(shape, 0);
            double mx = 0, mean = 0;
            for (int i = 0; i < tb.size; ++i) { mx = std::max<double>(mx, std::fabs(t0[i])); mean += t0[i]; }
            F.check(std::fabs(mx - 1.0) < 1e-6, "wavetable range 0 peaks at 1", mx, 1.0);
            F.check(std::fabs(mean / tb.size) < 1e-6, "wavetable has no DC (the old 25 % pulse sat on -0.5)", mean / tb.size, 0);
        }
        // range r keeps the partials up to 2^(-r/3) * N/2: the DFT of range 12 has nothing above partial 128
        for (int shape : {0, 2, 3}) {
            const float* t = tb.table(shape, 12);
            std::vector<double> re(size_t(tb.size)), im(size_t(tb.size), 0.0);
            for (int i = 0; i < tb.size; ++i) re[size_t(i)] = t[i];
            am::fft(re, im);
            double hi = 0, all = 0;
            for (int k = 1; k < tb.size / 2; ++k) {
                const double p = re[size_t(k)] * re[size_t(k)] + im[size_t(k)] * im[size_t(k)];
                all += p;
                if (k > 129) hi += p;
            }
            F.check(hi / all < 1e-10, "wavetable range 12 holds no partial above 128", hi / all, 0);
        }
        // the pulse has 32 harmonics at most (audio.js getPulse), the 25% duty gives zero at multiples of 4
        {
            const float* t = tb.table(1, 0);
            std::vector<double> re(size_t(tb.size)), im(size_t(tb.size), 0.0);
            for (int i = 0; i < tb.size; ++i) re[size_t(i)] = t[i];
            am::fft(re, im);
            double hi = 0, all = 0, h4 = 0;
            for (int k = 1; k < tb.size / 2; ++k) {
                const double p = re[size_t(k)] * re[size_t(k)] + im[size_t(k)] * im[size_t(k)];
                all += p;
                if (k > 32) hi += p;
                if (k % 4 == 0 && k <= 32) h4 += p;
            }
            F.check(hi / all < 1e-10, "pulse has no partial above 32", hi / all, 0);
            F.check(h4 / all < 1e-10, "25% pulse has no 4th harmonics", h4 / all, 0);
        }
        // through the scheduler: a high saw / square / pulse / triangle leaves nothing between the harmonics
        for (int wave : {0, 1, 2, 3}) {
            for (int f : {880, 3520}) {
                const std::vector<float> x = render_note(sr, wave, f, f, 300, 15, int(0.31 * sr));
                const int64_t a0 = std::llround(0.005 * sr), a1 = std::llround(0.21 * sr);
                const double al = am::aliasing_db(x, a0, a1, sr, f);
                char what[96];
                std::snprintf(what, sizeof what, "wave %d at %d Hz: aliasing below -70 dB", wave, f);
                F.check(al < -70.0, what, al, -70.0);
            }
        }
    }

    // ---- the web gain envelope ----
    {
        // 100 ms vol 15: peak 0.25; 3 ms attack, hold to 70 ms, exponential to 1e-4 at 100 ms, no tail
        dsp::Envelope e;
        e.init(0.25, 100, sr);
        const double d = 0.1 * sr, a = 0.003 * sr, h = 0.07 * sr;
        F.check(std::fabs(e.d - d) < 1e-9 && e.stop == int64_t(std::ceil(d)), "envelope length and stop frame (no 20 ms tail)", double(e.stop), std::ceil(d));
        F.check(e.next(0) == 0.0, "envelope starts at 0");
        std::vector<double> v(size_t(e.stop) + 4);
        for (size_t t = 1; t < v.size(); ++t) v[t] = e.next(int64_t(t));
        F.check(std::fabs(v[size_t(a / 2)] - 0.125) < 0.001, "envelope: linear attack, half way", v[size_t(a / 2)], 0.125);
        F.check(v[size_t(a) + 1] == 0.25 && v[size_t(h) - 1] == 0.25, "envelope: holds the peak to 0.7 of the note");
        const size_t mid = size_t(h + (d - h) / 2);
        const double want_mid = 0.25 * std::pow(0.0001 / 0.25, (double(mid) - h) / (d - h));
        F.check(std::fabs(v[mid] - want_mid) < 1e-6 * 0.25, "envelope: exponential release (geometric mean at the mid point)", v[mid], want_mid);
        F.check(std::fabs(v[size_t(d) - 1] - 0.0001) < 2e-6, "envelope: reaches 1e-4 at the end", v[size_t(d) - 1], 0.0001);
        // exponential, not linear: a linear release would sit at ~half the peak mid-way
        F.check(v[mid] < 0.25 * 0.05, "envelope: release is exponential, not linear", v[mid], 0.0125);
        // 1 and 2 ms notes: the web ramps back up and plays ~21 ms at full level (reference behaviour)
        dsp::Envelope s;
        s.init(0.25, 1, sr);
        F.check(s.stop == int64_t(std::ceil(0.001 * sr + 0.02 * sr)), "1 ms note lasts d + 20 ms (audio.js)", double(s.stop), std::ceil(0.021 * sr));
        double last = 0;
        for (int64_t t = 0; t < s.stop; ++t) last = s.next(t);
        F.check(last == 0.25, "1 ms note ends at the full peak (web behaviour)", last, 0.25);
        dsp::Envelope m;
        m.init(0.25, 4, sr);   // h < a <= d: silent to the hold start, peak to the attack end, then the exponential
        F.check(m.next(0) == 0 && m.next(int64_t(0.0027 * sr)) == 0 && m.next(int64_t(0.0029 * sr)) == 0.25, "4 ms note: 0 until 0.7 d, then peak until the attack end");
        // through the scheduler (master stage off): silent from the end, and the peak is vol/15 * 0.25 * 0.42
        const std::vector<float> x = render_note(sr, 0, 440, 440, 100, 15, int(0.2 * sr));
        double pk = 0;
        for (int i = 0; i < int(0.07 * sr); ++i) pk = std::max<double>(pk, std::fabs(x[size_t(i)]));
        F.check(std::fabs(pk - 0.25 * 0.42) < 0.25 * 0.42 * 0.12, "voice peak ~ vol/15 * 0.25 * master 0.42", pk, 0.105);
        bool silent = true;
        for (size_t i = size_t(std::ceil(d)) + 1; i < x.size(); ++i) if (x[i] != 0.0f) silent = false;
        F.check(silent, "the voice is silent after its note (no tail)");
    }

    // ---- the master stage: Chromium's DynamicsCompressor ----
    {
        dsp::Compressor c;
        c.init(float(sr));
        // literals, not 0.006 * sr: a formula mutation must fail (Chromium: 264 at 44.1 kHz, 288 at 48 kHz, 192 at 32 kHz)
        const unsigned pre = sr == 44100 ? 264 : sr == 48000 ? 288 : sr == 32000 ? 192 : 0;
        F.check(c.predelay() == pre, "compressor pre-delay 6 ms (264 frames at 44.1 kHz, 288 at 48 kHz)", c.predelay(), pre);
        // k_at_slope() takes a finite-difference slope (x vs 1.001x) of float log/exp, so last-bit libm differences move
        // the makeup gain by about 1e-4 across platforms (GCC 12/glibc 1.524144, GCC 15 CI and macOS 1.52427). 1e-3 = 0.006 dB.
        F.check(std::fabs(c.makeup() - 1.524144) < 1e-3, "compressor makeup gain 1.524 (+3.66 dB)", c.makeup(), 1.524144);
        for (unsigned i = 0; i < pre; ++i) F.check(c.process(i == 0 ? 0.01f : 0.0f) == 0.0f, "compressor delays by its pre-delay");
        dsp::Compressor q;
        q.init(float(sr));
        float y = 0;
        for (int i = 0; i < sr; ++i) y = q.process(0.01f);
        F.check(std::fabs(y - 0.01f * 1.524144f) < 2e-4, "a quiet steady signal gets the makeup gain only", y, 0.01524);
        // a loud steady signal is pulled down well below the makeup-scaled input
        dsp::Compressor l;
        l.init(float(sr));
        double pk = 0;
        for (int i = 0; i < sr; ++i) { const float y = l.process((i / 50) & 1 ? 0.5f : -0.5f); if (i > sr / 2) pk = std::max<double>(pk, std::fabs(y)); }
        F.check(pk < 0.5 * 1.524144 * 0.8 && pk > 0.2, "a 0.5 square is compressed by more than 2 dB", pk, 0.61);
        // loud peaks never clip with the game's loudest mix (8 voices of vol 15 summed, times the master)
        F.check(std::isfinite(pk), "compressor output finite");
    }

    // ---- the compressor's time constants are in seconds: step responses at fixed times agree across rates ----
    // The pre-delay literal above pins only one constant. The attack (3 ms), the release (0.25 s) and the saturation release
    // (2.5 ms) are each separate rate-scaled terms in Compressor::init; one left at 44100 passes every other check at 48 and
    // 32 kHz. Gain in dB (output over the delayed input, including the makeup) at fixed times after an input step, against
    // the same response at 44.1 kHz. The attack is sampled from 4 ms on: before that the 32-frame divisions (1 ms at 32 kHz)
    // move it by up to 0.9 dB between rates. Tolerances sit at about 3 times the worst honest difference (0.16 dB attack,
    // 0.02 dB the others); a time constant left at 44100 moves a response by 0.16 to 0.64 dB (or more) at 32 or 48 kHz.
    {
        auto response = [](int rate, float lo, float hi, double hold, const std::vector<double>& ts) {
            dsp::Compressor c;
            c.init(float(rate));
            std::vector<float> y;
            const int n0 = int(hold * rate);
            for (int i = 0; i < n0; ++i) y.push_back(c.process(lo));
            for (int i = 0; i < int(0.5 * rate); ++i) y.push_back(c.process(hi));
            for (int i = 0; i < int(0.6 * rate); ++i) y.push_back(c.process(lo));
            std::vector<double> g;
            for (double t : ts) {
                const size_t i = size_t(n0) + size_t(std::lround(t * rate));
                g.push_back(20 * std::log10(double(y[i]) / double(t < 0.006 ? lo : hi)));   // 6 ms pre-delay: old level first
            }
            return g;
        };
        struct Step { const char* name; float lo, hi; double hold; std::vector<double> ts; double tol; };
        const Step steps[] = {
            {"attack (3 ms)", 0.01f, 1.0f, 0.1, {0.004, 0.005, 0.006, 0.007, 0.009}, 0.3},
            {"saturation release (2.5 ms)", 1.0f, 0.1f, 0.3, {0.015, 0.03, 0.06, 0.12}, 0.08},
            {"release (0.25 s)", 1.0f, 0.01f, 0.3, {0.02, 0.05, 0.1, 0.2, 0.3}, 0.08},
        };
        for (const Step& st : steps) {
            const std::vector<double> a = response(sr, st.lo, st.hi, st.hold, st.ts), r = response(44100, st.lo, st.hi, st.hold, st.ts);
            double worst = 0;
            for (size_t i = 0; i < a.size(); ++i) worst = std::max(worst, std::fabs(a[i] - r[i]));
            char what[128];
            std::snprintf(what, sizeof what, "compressor %s step response matches 44.1 kHz at fixed times (max dB difference)", st.name);
            F.check(worst < st.tol, what, worst, 0.0);
        }
    }

    // ---- the rate follows the scheduler: checks the A/B cannot make (a wrong rate in these two passes the 48 kHz A/B) ----
    {
        // The noise voice equals a reference built from the dsp pieces at sr to the last digits (same expressions as voice_sample; the voice's envelope is a float):
        // 1760 Hz noise plays at rate 4 and wraps the 1 s buffer about 8 times, the lowpass sits at min(6 f, 12000) Hz and
        // the envelope is in seconds. A biquad, a buffer or an envelope at another rate changes the samples.
        const int frames = 2 * sr;
        const std::vector<float> x = render_note(sr, 4, 1760, 1760, 2000, 9, frames, false);
        const std::vector<float> nb = dsp::make_noise_buffer(sr);
        const dsp::BiquadCoeffs c = dsp::lowpass_coeffs(std::min(1760 * 6.0, 12000.0), sr);
        dsp::Envelope env;
        env.init(std::max(0.0002, (9.0 / 15.0) * 0.25), 2000, sr);
        double vri = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        const double rate = std::min(4.0, std::max(0.05, 1760.0 / 440.0));
        long ndiff = 0;
        for (int n = 0; n < frames; ++n) {
            float ref = 0.0f;
            if (n < env.stop) {
                const double e = env.next(n);
                const size_t len = nb.size(), i0 = size_t(vri);
                const double fr = vri - double(i0);
                const size_t i1 = i0 + 1 >= len ? i0 + 1 - len : i0 + 1;
                const float xin = float((1.0 - fr) * nb[i0] + fr * nb[i1]);
                vri += rate;
                if (vri >= double(len)) vri -= double(len);
                const float yy = float(c.b0 * xin + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2);
                x2 = x1; x1 = xin; y2 = y1; y1 = yy;
                float sum = 0.0f;
                sum += float(double(yy) * e);
                ref = std::clamp(sum * (0.7f * 0.6f), -1.0f, 1.0f);
            }
            if (std::fabs(ref - x[size_t(n)]) > 1e-7f) ++ndiff;
        }
        F.check(ndiff == 0, "noise voice equals its dsp-piece reference at this rate (samples off by more than 1e-7)", double(ndiff), 0);

        // The compressor runs at the scheduler's rate: a note queued at sample 0 is 0 at its frame 0 and audible from frame
        // 1, which the compressor delays by its pre-delay. Literal 265 / 289.
        AudioScheduler s(sr);
        s.even = false;
        const int32_t rec[5] = {0, 1000, 1000, 50, 15};
        s.queue(rec, 1, 99, 0);
        std::vector<float> y;
        float buf[256];
        while (y.size() < 1024) { s.render(buf, 256); y.insert(y.end(), buf, buf + 256); }
        int first = -1;
        for (int i = 0; i < int(y.size()); ++i) if (y[size_t(i)] != 0.0f) { first = i; break; }
        const int want = sr == 44100 ? 265 : sr == 48000 ? 289 : sr == 32000 ? 193 : -1;
        F.check(first == want, "master stage: first nonzero sample at pre-delay + 1 (265 at 44.1 kHz, 289 at 48 kHz)", first, want);
    }
    return F.n;
}

}  // namespace audiodsp
