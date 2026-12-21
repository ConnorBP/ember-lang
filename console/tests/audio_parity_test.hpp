// console/tests/audio_parity_test.hpp - the native-vs-web A/B test of the Ember Pocket synth, run by
// pocket_audio_test (docs/planning/plan_NATIVE_AUDIO_PARITY.md section 5).
//
// The web engine (web/console/audio.js in headless Chromium, OfflineAudioContext) rendered 35 probe notes and 60 s of
// Last Ember play; audio_parity_ref.inc holds the numbers measured from those renders (no audio is committed). Here the
// same records are rendered through the real AudioScheduler, fed one queue per tick and rendered in 512-frame
// callbacks as pocket_sdl.cpp does, and measured with the same metrics (audio_metrics.hpp). The thresholds sit above
// the web's own seed-to-seed spread and below every single-element regression (plan 5.2).
//
//   probes  P1 tonal level, P2 noise level, P3 tonal spectrum, P4 noise spectrum, P5 sub-30 Hz share, P6 envelope
//           tail share, P7 energy above the noise lowpass, P8 aliasing (master stage off)
//   stream  S1 mean A-weighted level, S2 mean level-removed spectrum distance, S3 share of windows over 3 dB
//
// Each probe is measured in its own window opened at the engine's own start sample (the scheduler's target:
// anchor + tick_offset(tick - anchor tick)); the web grid sits up to 127 frames away (128-frame render quanta).
//
// The A/B runs at 44.1 kHz and at 48 kHz (the rate the ANS13's dmix runs at and the default device rate), each against a
// Chromium render at that rate (audio_parity_ref.inc holds both).
#pragma once

#include "audio_metrics.hpp"
#include "pocket_audio.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "audio_parity_ref.inc"

namespace audioparity {

using ember::pocket::AudioScheduler;
namespace am = audiometrics;

struct TickEv {
    int tick = 0, frame = 0, music_from = 0;
    std::vector<int32_t> recs;
};

struct Rendered {
    std::vector<float> raw;     // the scheduler's output from its first sample
    int64_t anchor = -1;        // output index of the first audible note's start sample
    int anchor_tick = 0;
    int sr = 0;
    int64_t skipped = 0;        // samples the compressor's idle skip passed over
};

constexpr double kPad = 0.1;

// The limits of the A/B. Only P3 differs by rate, and only for the one probe with Chromium's start quirk (p3_quirk).
struct Limits {
    double p1 = 0.3, p2 = 2.0, p3 = 1.0, p3_quirk = 1.0, p4 = 3.5, p5 = 10.0, p6 = 1.5, p7 = 3.0, p8 = -70.0, s1 = 0.3, s2 = 0.6, s3 = 2.0;
};
inline Limits limits_for(int rate) {
    Limits L;
    // 48 kHz: Chromium starts every note 64 frames into a render quantum and runs an oscillator's first 64 frames at the
    // default 440 Hz (18 frames at 44.1 kHz); not replicated (plan 3.7). Measured: the 13 ms arp_pulse784 reads 1.38 dB
    // (the port with Chromium's quirks: 0.0; without them: 1.4). Every single-element regression still fails another
    // check at 48 kHz (plan section 10).
    // Only arp_pulse784 needs it; the next worst 48 kHz probe (coin_pulse) reads 0.57, so every other probe keeps 1.0.
    if (rate == 48000) L.p3_quirk = 1.6;
    return L;
}

// A simulated 60 Hz loop and a device with 512-frame callbacks (the ANS13's dmix blocks), as pocket_audio_render.
inline Rendered render_events(const std::vector<TickEv>& ticks, int last_tick, bool master_stage, int sr,
                              bool idle_skip = true) {
    AudioScheduler sch(sr);
    sch.set_master_stage(master_stage);
    sch.set_idle_skip(idle_skip);
    sch.set_buffer_samples(512);
    Rendered r;
    r.sr = sr;
    const double cb_s = 512.0 / sr;
    int64_t block = 0;
    float buf[512];
    auto render_until = [&](double wall) {
        while (double(block) * cb_s <= wall) {
            sch.note_callback(512, int64_t(double(block) * cb_s * 1e9));
            sch.render(buf, 512);
            r.raw.insert(r.raw.end(), buf, buf + 512);
            ++block;
        }
    };
    for (const TickEv& t : ticks) {
        render_until(kPad + double(t.tick) / 60.0);
        const int n = int(t.recs.size() / 5);
        if (r.anchor < 0 && n > 0) {
            bool audible = false;
            for (int i = 0; i < n; ++i) if (t.recs[size_t(i) * 5 + 4] > 0) audible = true;
            if (audible) { r.anchor = sch.position() + sch.lead_samples(); r.anchor_tick = t.tick; }
        }
        sch.queue(t.recs.data(), n, std::min(t.music_from, n), t.tick, 0);
    }
    render_until(kPad + double(last_tick) / 60.0 + 2.5);
    r.skipped = sch.idle_skipped();
    return r;
}

inline int64_t native_start(const Rendered& r, int tick) {
    return r.anchor + AudioScheduler::tick_offset(tick - r.anchor_tick, r.sr);
}

struct ProbeMeasure {
    double rms = 0, alevel = 0, lf = 0, tail = 0, above = 0;
    am::Bands bands{};
};

inline ProbeMeasure measure_probe(const std::vector<float>& x, int64_t st, const ParityProbe& p, int kSr) {
    const double dur = p.ms / 1000.0, span = dur + 0.02 + 0.03;
    const int64_t from = st, to = st + int64_t(std::llround(span * kSr));
    const int nfft = 4096;
    ProbeMeasure m;
    const std::vector<double> P = am::welch(x, from, to, nfft);
    m.bands = am::bands_db(P, kSr, nfft);
    m.rms = am::rms_db(x, from, to);
    m.alevel = am::a_level(m.bands.v);
    m.lf = am::lf_share_db(P, kSr, nfft);
    m.tail = am::tail_share_db(x, st, p.ms, kSr);
    if (p.wave == 4) m.above = am::above_share_db(P, kSr, nfft, p.cutoff);
    return m;
}

struct Results {
    int fails = 0;
    void check(bool ok, const char* what) {
        if (!ok) { ++fails; std::printf("FAIL parity: %s\n", what); }
    }
};

// returns the number of failed checks
inline int run_parity_tests(const ParityRate& PR, bool verbose = true) {
    Results R;
    const int kSr = PR.rate;
    const Limits L = limits_for(kSr);
    const ParityProbe* kParityProbes = PR.probes;
    const int nprobes = PR.nprobes;

    // ---- probes ----
    std::vector<TickEv> pt;
    int last = 0;
    for (int i = 0; i < nprobes; ++i) {
        const ParityProbe& p = kParityProbes[i];
        TickEv t;
        t.tick = t.frame = p.tick;
        t.music_from = p.music_from;
        t.recs = {p.wave, p.f0, p.f1, p.ms, p.vol};
        pt.push_back(t);
        last = std::max(last, p.tick);
    }
    const Rendered on = render_events(pt, last, true, kSr);
    const Rendered off = render_events(pt, last, false, kSr);   // the aliasing check sees the voices alone

    struct Worst { double v = 0; const char* name = ""; };
    Worst p1, p2, p3, p3q, p4, p5, p6, p7, p8;
    p5.v = -1e9; p8.v = -1e9;
    auto upd = [](Worst& w, double v, const char* name) { if (v > w.v) { w.v = v; w.name = name; } };
    for (int i = 0; i < nprobes; ++i) {
        const ParityProbe& p = kParityProbes[i];
        const ProbeMeasure m = measure_probe(on.raw, native_start(on, p.tick), p, kSr);
        const bool noise = p.wave == 4;
        const double drms = std::fabs(m.rms - p.rms);
        const double dband = am::band_distance(p.bands, m.bands.v);
        upd(noise ? p2 : p1, drms, p.name);
        upd(noise ? p4 : (std::strcmp(p.name, "arp_pulse784") == 0 ? p3q : p3), dband, p.name);
        upd(p5, m.lf - std::max<double>(p.lf, -60.0), p.name);
        upd(p6, std::fabs(m.tail - p.tail), p.name);
        if (noise) upd(p7, std::fabs(m.above - p.above), p.name);
        if (!noise && p.f0 == p.f1) {
            const int64_t st = native_start(off, p.tick);
            const int64_t a0 = st + std::llround(0.005 * kSr), a1 = st + std::llround(p.ms / 1000.0 * 0.7 * kSr);
            if (a1 - a0 > 2048) upd(p8, am::aliasing_db(off.raw, a0, a1, kSr, p.f0), p.name);
        }
        if (verbose && std::getenv("EMBER_PARITY_VERBOSE")) {
            std::printf("  %-14s @%d w%d dRMS %+5.2f dA %+5.2f band %5.2f lf %+6.1f/%+6.1f tail %+5.2f\n", p.name, kSr, p.wave,
                        m.rms - p.rms, m.alevel - p.alevel, dband, m.lf, p.lf, m.tail - p.tail);
        }
    }
    char msg[200];
    auto rep = [&](const char* id, const Worst& w, double lim, const char* what, bool le = true) {
        std::snprintf(msg, sizeof msg, "%s@%d %s: worst %.2f (%s) vs limit %.2f", id, kSr, what, w.v, w.name, lim);
        if (verbose) std::printf("  parity %s\n", msg);
        R.check(le ? w.v <= lim : w.v >= lim, msg);
    };
    rep("P1", p1, L.p1, "tonal probes |RMS - web| (dB)");
    rep("P2", p2, L.p2, "noise probes |RMS - web| (dB)");
    rep("P3", p3, L.p3, "tonal probes 1/3-octave distance (dB)");
    rep("P3q", p3q, L.p3_quirk, "arp_pulse784 (13 ms: Chromium's 64-frame start quirk) 1/3-octave distance (dB)");
    rep("P4", p4, L.p4, "noise probes 1/3-octave distance (dB)");
    rep("P5", p5, L.p5, "sub-30 Hz share excess over web (dB)");
    rep("P6", p6, L.p6, "|energy share after 0.7 of the note - web| (dB)");
    rep("P7", p7, L.p7, "noise |share above the lowpass cutoff - web| (dB)");
    rep("P8", p8, L.p8, "aliasing of constant-pitch tonal probes, master stage off (dB)");

    // ---- stream: 60 s of normal Last Ember play ----
    std::vector<TickEv> st;
    for (const int32_t* q = kParityStream; q[0] >= 0;) {
        TickEv t;
        t.tick = q[0]; t.frame = q[1]; t.music_from = q[2];
        const int n = q[3];
        t.recs.reserve(size_t(n) * 5);  // a loop, not assign(): GCC 12 -Wnonnull false positive on an empty range
        for (int k = 0; k < n * 5; ++k) t.recs.push_back(q[4 + k]);
        q += 4 + n * 5;
        st.push_back(std::move(t));
    }
    const Rendered sr = render_events(st, kParityStreamTicks + 1, true, kSr);
    // align the anchor to the web render's start frame of that tick (ceil128 play + 12 ms), as the web grid is
    const double T = kPad + double(sr.anchor_tick) / 60.0;
    const int64_t play = int64_t(std::ceil(T * kSr / 128.0 - 1e-12)) * 128;
    const int64_t want = int64_t(std::ceil((double(play) / kSr + 0.012) * kSr - 1e-9));
    const int64_t shift = want - sr.anchor;
    std::vector<float> o(sr.raw.size(), 0.0f);
    for (size_t i = 0; i < o.size(); ++i) {
        const int64_t j = int64_t(i) - shift;
        if (j >= 0 && j < int64_t(sr.raw.size())) o[i] = sr.raw[size_t(j)];
    }
    const int64_t win = std::llround(0.4 * kSr);
    double sum_da = 0, sum_shape = 0;
    int nw = 0, over3 = 0;
    for (int w = 0; w < PR.window_count; ++w) {
        const int64_t s0 = int64_t(w) * win;
        if (PR.windows[w][0] <= -900.0f || s0 + win > int64_t(o.size())) continue;
        double bw[am::kBands];
        for (int b = 0; b < am::kBands; ++b) bw[b] = PR.windows[w][b];
        const am::Bands bo = am::bands_db(am::welch(o, s0, s0 + win), kSr, 4096);
        const double da = am::a_level(bo.v) - am::a_level(bw);
        double bs[am::kBands];
        for (int b = 0; b < am::kBands; ++b) bs[b] = bo.v[b] - da;   // the level difference removed
        const double dist = am::band_distance(bw, bo.v);
        sum_da += da;
        sum_shape += am::band_distance(bw, bs);
        if (dist > 3.0) ++over3;
        ++nw;
    }
    const double mean_da = nw ? sum_da / nw : 99, mean_shape = nw ? sum_shape / nw : 99, share3 = nw ? 100.0 * over3 / nw : 100;
    if (verbose) std::printf("  parity@%d stream: %d windows, dA %+.2f dB, shape %.2f dB, windows over 3 dB %.1f%%\n", kSr, nw, mean_da, mean_shape, share3);
    std::snprintf(msg, sizeof msg, "S1@%d stream mean A-level difference %+.2f dB (limit +-%.1f)", kSr, mean_da, L.s1);
    R.check(nw > 100 && std::fabs(mean_da) <= L.s1, msg);
    std::snprintf(msg, sizeof msg, "S2@%d stream level-removed 1/3-octave distance %.2f dB (limit %.1f)", kSr, mean_shape, L.s2);
    R.check(nw > 100 && mean_shape <= L.s2, msg);
    std::snprintf(msg, sizeof msg, "S3@%d stream windows over 3 dB: %.1f %% (limit %.0f)", kSr, share3, L.s3);
    R.check(nw > 100 && share3 <= L.s3, msg);
    return R.fails;
}

// The compressor's idle skip (TODO e) is bit-exact: the 35-probe stream (mostly silence between notes) rendered with and
// without it must be bitwise equal, and most of it must have been skipped (about 86 %).
inline int run_idle_skip_tests(const ParityRate& PR, bool verbose = true) {
    Results R;
    std::vector<TickEv> pt;
    int last = 0;
    for (int i = 0; i < PR.nprobes; ++i) {
        const ParityProbe& p = PR.probes[i];
        TickEv t;
        t.tick = t.frame = p.tick;
        t.music_from = p.music_from;
        t.recs = {p.wave, p.f0, p.f1, p.ms, p.vol};
        pt.push_back(t);
        last = std::max(last, p.tick);
    }
    const Rendered a = render_events(pt, last, true, PR.rate, true);
    const Rendered b = render_events(pt, last, true, PR.rate, false);
    char msg[160];
    const bool same = a.raw.size() == b.raw.size() && std::memcmp(a.raw.data(), b.raw.data(), a.raw.size() * sizeof(float)) == 0;
    std::snprintf(msg, sizeof msg, "idle skip@%d: output bitwise equal with and without the skip", PR.rate);
    R.check(same, msg);
    const double share = a.raw.empty() ? 0.0 : double(a.skipped) / double(a.raw.size());
    if (verbose) std::printf("  parity@%d idle skip: %.1f %% of %zu samples skipped, bitwise %s\n", PR.rate, 100.0 * share, a.raw.size(), same ? "equal" : "DIFFERENT");
    std::snprintf(msg, sizeof msg, "idle skip@%d: more than 50 %% of the probe stream skipped (%.1f %%)", PR.rate, 100.0 * share);
    R.check(share > 0.5 && b.skipped == 0, msg);
    return R.fails;
}

// Both rates of audio_parity_ref.inc.
inline int run_parity_tests_all(bool verbose = true) {
    int f = 0;
    for (const ParityRate& r : kParityRates) f += run_parity_tests(r, verbose) + run_idle_skip_tests(r, verbose);
    return f;
}

}  // namespace audioparity
