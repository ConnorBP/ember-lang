// slide_audio_test.hpp - tests of the native synth's legato lead (plan_MUSIC_SLIDE 7, T8): HOLD and SLIDE records.
// Header-only; included by pocket_audio_test.cpp. Each test has a deliberately broken variant (see the plan, T8 controls).
#pragma once
#include "pocket_audio.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace slidetest {

using ember::pocket::AudioScheduler;

struct Rec { int w, f0, f1, ms, vol, frame; };
constexpr int kHold = 8, kSlide = 16;
inline int glide(int ms) { return ms << 12; }

struct Run {
    int sr;
    std::vector<float> x;       // the raw voices (no master stage), kMaster still applied
    std::vector<int64_t> start; // start sample of each record
    int64_t start0 = 0;
    AudioScheduler* sch = nullptr;
};

// Queues the records (frame = the tick they are queued on) and renders `total_ms`. `after_queue` (optional) runs before rendering.
inline Run render(int sr, const std::vector<Rec>& recs, int total_ms, bool mask_flags = false) {
    Run r;
    r.sr = sr;
    static AudioScheduler* keep = nullptr;
    delete keep;
    keep = new AudioScheduler(sr);
    AudioScheduler& s = *keep;
    r.sch = keep;
    s.set_master_stage(false);
    s.set_buffer_samples(512);
    r.start0 = s.lead_samples();
    const int64_t total = int64_t(total_ms) * sr / 1000;
    r.x.assign(size_t(total), 0.0f);
    for (const Rec& q : recs) r.start.push_back(r.start0 + s.tick_offset(q.frame));
    // the game loop: each tick queues its records, then the audio thread renders up to the next tick
    int64_t pos = 0;
    for (int64_t k = 0; pos < total; ++k) {
        for (const Rec& q : recs) {
            if (q.frame != k) continue;
            const int32_t e[5] = {mask_flags ? (q.w & 7) : q.w, q.f0, q.f1, q.ms, q.vol};
            s.queue(e, 1, 0, k);
        }
        const int64_t upto = std::min<int64_t>(total, s.tick_offset(k + 1));
        while (pos < upto) {
            const int n = int(std::min<int64_t>(512, upto - pos));
            s.render(r.x.data() + pos, n);
            pos += n;
        }
    }
    return r;
}

inline double rms(const std::vector<float>& x, int64_t a, int64_t b) {
    a = std::max<int64_t>(a, 0);
    b = std::min<int64_t>(b, int64_t(x.size()));
    double s = 0;
    for (int64_t i = a; i < b; ++i) s += double(x[size_t(i)]) * x[size_t(i)];
    return b > a ? std::sqrt(s / double(b - a)) : 0.0;
}
inline double max_abs(const std::vector<float>& x, int64_t a, int64_t b) {
    double m = 0;
    for (int64_t i = std::max<int64_t>(a, 0); i < std::min<int64_t>(b, int64_t(x.size())); ++i) m = std::max(m, double(std::fabs(x[size_t(i)])));
    return m;
}
inline double max_step(const std::vector<float>& x, int64_t a, int64_t b) {
    double m = 0;
    for (int64_t i = std::max<int64_t>(a, 1); i < std::min<int64_t>(b, int64_t(x.size())); ++i) m = std::max(m, double(std::fabs(x[size_t(i)] - x[size_t(i - 1)])));
    return m;
}
// the lowest RMS over a window of `win_ms` (two periods of the note or more, so the waveform's own shape does not show) in
// [a, b), hopping by 1/4 of it: a re-attack leaves a gap of 20 ms, which this finds
inline double min_rms_win(const Run& r, int64_t a, int64_t b, double win_ms) {
    const int64_t w = std::max<int64_t>(2, int64_t(win_ms * r.sr / 1000.0)), hop = std::max<int64_t>(1, w / 4);
    double m = 1e9;
    for (int64_t i = a; i + w <= b; i += hop) m = std::min(m, rms(r.x, i, i + w));
    return m;
}
struct Pt { double t_s, cents; };   // time in seconds, cents above ref_hz
// rising zero crossings (linear interpolation) -> one frequency estimate per period at the period's midpoint
inline std::vector<Pt> pitch_track(const Run& r, double ref_hz, int64_t a, int64_t b) {
    std::vector<double> z;
    for (int64_t i = std::max<int64_t>(a, 1); i < std::min<int64_t>(b, int64_t(r.x.size())); ++i) {
        const double p = r.x[size_t(i - 1)], q = r.x[size_t(i)];
        if (p < 0 && q >= 0) z.push_back(double(i - 1) + (-p) / (q - p));
    }
    std::vector<Pt> out;
    for (size_t k = 1; k < z.size(); ++k) {
        const double f = r.sr / (z[k] - z[k - 1]);
        out.push_back({0.5 * (z[k] + z[k - 1]) / r.sr, 1200.0 * std::log2(f / ref_hz)});
    }
    return out;
}

#define SL_CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

inline int run_slide_tests(int sr) {
    int fails = 0;
    // one tick later than the held note's end + 20 ms: ms 400 -> the next onset is 420 ms, tick 25 (416.7 ms)
    const int ms = 400, tiek = 25;
    // (a) no retrigger and (b) phase continuity: a tie of a triangle 440 Hz
    {
        const Run r = render(sr, {{2 | kHold, 440, 440, ms, 8, 0}, {2 | kSlide | glide(60), 440, 440, ms, 8, tiek}}, 1000);
        const int64_t j = r.start[1];
        const double held = rms(r.x, r.start[0] + sr / 10, r.start[0] + sr / 5);
        const double lo = min_rms_win(r, j - sr / 100, j + sr / 100, 5.0);
        SL_CHECK(held > 0.01 && lo >= 0.8 * held, "a tie keeps the level across the joint: min 5 ms RMS %.5f vs held %.5f (sr %d)", lo, held, sr);
        const double steady = max_step(r.x, j - sr * 30 / 1000, j - sr * 5 / 1000);
        const double across = max_step(r.x, j - sr / 1000, j + sr / 1000);
        SL_CHECK(across <= 1.5 * steady, "no phase break at the joint: max step %.5f vs steady %.5f (sr %d)", across, steady, sr);
        // the voice count: one voice carried the whole phrase
        int active = 0;
        for (int v = 0; v < 8; ++v) if (r.sch->voice_for_test(v).active) ++active;
        SL_CHECK(active <= 1, "a tie uses one voice, %d active (sr %d)", active, sr);
    }
    // (c) glide curve and (d) glide time: triangle 440 -> 660 over 120 ms, then held
    {
        const int G = 120;
        const Run r = render(sr, {{2 | kHold, 440, 440, ms, 8, 0}, {2 | kSlide | glide(G), 440, 660, ms, 8, tiek}}, 1000);
        const int64_t j = r.start[1];
        const double t0 = double(j) / sr;
        const auto trk = pitch_track(r, 660.0, j - 2, j + int64_t(sr) * (G + 60) / 1000);
        double worst = 0;
        int n = 0;
        for (const Pt& p : trk) {
            const double u = (p.t_s - t0) * 1000.0;            // ms since the slide's onset
            if (u < 4.0 || u > G - 6.0) continue;
            const double want = 1200.0 * std::log2(440.0 * std::pow(1.5, u / G) / 660.0);
            worst = std::max(worst, std::fabs(p.cents - want));
            ++n;
        }
        SL_CHECK(n > 30 && worst <= 10.0, "the glide is linear in log frequency: worst %.1f cents over %d points (sr %d)", worst, n, sr);
        double early = -1e9, late_worst = 0;
        int nl = 0;
        for (const Pt& p : trk) {
            const double u = (p.t_s - t0) * 1000.0;
            if (u >= G - 8.0 && u <= G - 5.0) early = std::max(early, p.cents);
            if (u >= G + 1.5 && u <= G + 55.0) { late_worst = std::max(late_worst, std::fabs(p.cents)); ++nl; }
        }
        SL_CHECK(early < -12.0, "the pitch is not at f1 before t + G - 2 ms: %.1f cents at G - 6 ms (sr %d)", early, sr);
        SL_CHECK(nl > 20 && late_worst <= 5.0, "from t + G the pitch is within 5 cents of f1: worst %.1f over %d points (sr %d)", late_worst, nl, sr);
    }
    // glide 0 is a legato step: no attack, the pitch changes at once
    {
        const Run r = render(sr, {{2 | kHold, 523, 523, ms, 8, 0}, {2 | kSlide | glide(0), 523, 587, ms, 8, tiek}}, 1000);
        const int64_t j = r.start[1];
        const double held = rms(r.x, r.start[0] + sr / 10, r.start[0] + sr / 5);
        SL_CHECK(min_rms_win(r, j - sr / 100, j + sr / 100, 5.0) >= 0.8 * held, "glide 0: the level holds (sr %d)", sr);
        const auto trk = pitch_track(r, 587.0, j + sr / 100, j + sr / 20);
        double w = 0;
        for (const Pt& p : trk) w = std::max(w, std::fabs(p.cents));
        SL_CHECK(!trk.empty() && w < 8.0, "glide 0: the new pitch holds from the onset (%.1f cents, sr %d)", w, sr);
    }
    // (e) a HOLD with no continuation releases by itself: nothing sounds after ms + 95 ms, and it does sound until ms + 55 ms
    {
        const Run r = render(sr, {{0 | kHold, 330, 330, 200, 8, 0}}, 900);
        const int64_t a = r.start[0];
        const double held = rms(r.x, a + sr / 20, a + sr / 10);
        SL_CHECK(held > 0.01, "a HOLD voice sounds (%.5f)", held);
        SL_CHECK(rms(r.x, a + sr * 250 / 1000, a + sr * 255 / 1000) >= 0.8 * held, "it holds its peak until ms + 60 ms (sr %d)", sr);
        SL_CHECK(max_abs(r.x, a + sr * 295 / 1000, a + sr * 800 / 1000) < 0.001 * max_abs(r.x, a, a + sr / 5), "no energy after ms + 95 ms (sr %d)", sr);
    }
    // (f) a SLIDE with no held voice starts an attacked note that glides
    {
        const Run r = render(sr, {{2 | kSlide | glide(100), 440, 880, ms, 8, 0}}, 900);
        const int64_t a = r.start[0];
        const double steady = rms(r.x, a + sr * 150 / 1000, a + sr * 250 / 1000);
        SL_CHECK(rms(r.x, a, a + sr * 2 / 1000) < 0.5 * steady, "a fallback SLIDE has an attack (sr %d)", sr);
        const auto trk = pitch_track(r, 880.0, a + sr / 100, a + sr * 80 / 1000);
        SL_CHECK(!trk.empty() && trk.front().cents < -900 && trk.back().cents > -400, "and it glides f0 -> f1 (%.0f -> %.0f cents, sr %d)", trk.empty() ? 0.0 : trk.front().cents, trk.empty() ? 0.0 : trk.back().cents, sr);
    }
    // another wave falls back too: two attacks
    {
        const Run r = render(sr, {{2 | kHold, 440, 440, ms, 8, 0}, {0 | kSlide | glide(60), 440, 660, ms, 8, tiek}}, 1000);
        const int64_t j = r.start[1];
        SL_CHECK(rms(r.x, j, j + sr * 2 / 1000) < 0.9 * rms(r.x, j + sr * 100 / 1000, j + sr * 200 / 1000) + 1e-9, "a wave mismatch is a fresh voice (sr %d)", sr);
    }
    // (g) a continued voice is the newest: with 7 other music voices the ninth start steals the oldest of those, never the lead
    {
        std::vector<Rec> recs = {{0 | kHold, 300, 300, 1500, 8, 0}};
        for (int i = 0; i < 7; ++i) recs.push_back({2, 200 + 150 * i, 200 + 150 * i, 1900, 4, 0});
        recs.push_back({0 | kSlide | glide(40), 300, 450, 1500, 8, 6});   // continues voice 0, 100 ms in
        recs.push_back({2, 3000, 3000, 1000, 4, 12});                      // the ninth start
        const Run r = render(sr, recs, 600);
        bool lead = false, first_other = false, ninth = false;
        for (int v = 0; v < 8; ++v) {
            const auto& vc = r.sch->voice_for_test(v);
            if (!vc.active) continue;
            if (vc.wave == 0 && vc.f1 == 450.0) lead = true;
            if (vc.wave == 2 && vc.f1 == 200.0) first_other = true;
            if (vc.wave == 2 && vc.f1 == 3000.0) ninth = true;
        }
        SL_CHECK(lead && ninth && !first_other, "the ninth voice steals the oldest other voice, not the continued lead (lead %d ninth %d oldest-other %d, sr %d)", lead, ninth, first_other, sr);
    }
    // (i) a tie across 3 records of 1.5 s holds level and pitch at both joints
    {
        // ms 1500 -> the next onset 1520 ms = tick 91.2; frames 91 and 182
        const Run r = render(sr, {{2 | kHold, 392, 392, 1500, 8, 0}, {2 | kSlide | kHold | glide(60), 392, 392, 1500, 8, 91}, {2 | kSlide | glide(60), 392, 392, 1500, 8, 182}}, 4200);
        const double held = rms(r.x, r.start[0] + sr / 2, r.start[0] + sr * 6 / 10);
        for (int k = 1; k <= 2; ++k) {
            const int64_t j = r.start[size_t(k)];
            SL_CHECK(min_rms_win(r, j - sr / 100, j + sr / 100, 5.0) >= 0.8 * held, "tie joint %d keeps the level (sr %d)", k, sr);
            const auto trk = pitch_track(r, 392.0, j - sr / 50, j + sr / 50);
            double w = 0;
            for (const Pt& p : trk) w = std::max(w, std::fabs(p.cents));
            SL_CHECK(!trk.empty() && w < 6.0, "tie joint %d keeps the pitch (%.1f cents, sr %d)", k, w, sr);
        }
    }
    return fails;
}

}  // namespace slidetest
