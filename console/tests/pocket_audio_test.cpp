// SDL-free test of the native tick-timed audio scheduler (console/native/pocket_audio.hpp).
// A simulated 60 Hz main loop (jitter, occasional catch-up ticks) queues short notes while
// simulated devices pull blocks; onsets in the output must be exactly 735*N samples apart.
#include "pocket_audio.hpp"
#include "audio_dsp_test.hpp"      // unit tests of the web-parity DSP (biquad, noise, band-limiting, envelope, compressor)
#include "audio_parity_test.hpp"   // native-vs-web A/B against Chromium-derived reference numbers

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using ember::pocket::AudioScheduler;

static int g_fail = 0;
#define CHECK(c, ...)                                                   \
    do {                                                                \
        if (!(c)) {                                                     \
            ++g_fail;                                                   \
            std::printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #c);    \
            std::printf(__VA_ARGS__);                                   \
            std::printf("\n");                                          \
        }                                                               \
    } while (0)

namespace {

struct Device {
    const char* name;
    int block;          // samples per callback
    int per_group;      // callbacks fired back to back per group
    double group_period;   // samples of audio time between groups
    bool dmix = false;     // consume group_period samples per group: fire block-sized callbacks while the deficit >= block
};

struct Event { double t_us; int kind; int64_t frame; };   // kind 0 = render block, 1 = queue frame

struct Sim {
    AudioScheduler sch;
    // the timing tests locate onsets in the raw voices: no compressor, so no 6 ms pre-delay and no gain smoothing
    Sim() { sch.set_master_stage(false); }
    std::vector<float> out;
    std::vector<int64_t> onsets;   // sample index of the first nonzero sample after silence
    int64_t last_nonzero = -100000;

    void render_block(int n, double t_us) {
        std::vector<float> buf(static_cast<size_t>(n), 0.0f);
        sch.note_callback(n, int64_t(t_us * 1000.0));
        sch.render(buf.data(), n);
        for (int i = 0; i < n; ++i) {
            const int64_t idx = int64_t(out.size());
            out.push_back(buf[size_t(i)]);
            if (buf[size_t(i)] != 0.0f) {
                if (idx - last_nonzero > 200) onsets.push_back(idx);
                last_nonzero = idx;
            }
        }
    }
    void queue_note(int64_t frame) {
        // one short square note, 8 ms: gaps between consecutive ticks stay silent
        const int32_t rec[5] = {0, 1000, 1000, 8, 15};
        sch.queue(rec, 1, 99, frame);
    }
};

// Run a simulation. note_every: queue a note every N frames. catchup: now and then a 20 ms
// stall followed by two frames queued back to back. Returns the onsets.
static void run(Sim& s, const Device& d, int frames, int note_every, bool catchup, int warm_ms = 400,
                double tick_us = 1e6 / 60.0) {
    std::vector<Event> ev;
    const double us_per_sample = 1e6 / AudioScheduler::kSampleRate;
    const double total_us = warm_ms * 1000.0 + frames * tick_us + 200000.0;
    const double group_us = d.group_period * us_per_sample;
    double deficit = 0;
    for (double g = 0; g < total_us; g += group_us) {
        int n_cb = d.per_group;
        if (d.dmix) { deficit += d.group_period; n_cb = int(deficit / d.block); deficit -= n_cb * d.block; }
        for (int k = 0; k < n_cb; ++k) ev.push_back({g + k * 100.0, 0, 0});
    }
    uint32_t rng = 12345;
    auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return (rng >> 8) & 0xffff; };
    for (int f = 0; f < frames; ++f) {
        double t = warm_ms * 1000.0 + f * tick_us + (rnd() % 2500);   // up to 2.5 ms jitter
        if (catchup && f % 37 == 20) {  // stall: this frame and the next arrive together
            // The lead (12 ms + one burst) absorbs a stall only while the rendered clock sits at the
            // low end of its burst cycle; on the dmix pattern the stall must stay under ~6 ms.
            const double stall_us = d.dmix ? 5000.0 : 12000.0;
            ev.push_back({t + stall_us, 1, f});
            ev.push_back({t + stall_us + 5.0, 1, f + 1});
            ++f;
            continue;
        }
        ev.push_back({t, 1, f});
    }
    std::stable_sort(ev.begin(), ev.end(), [](const Event& a, const Event& b) { return a.t_us < b.t_us; });
    for (const Event& e : ev) {
        if (e.kind == 0) s.render_block(d.block, e.t_us);
        else if (e.frame % note_every == 0) s.queue_note(e.frame);
    }
}

static bool exact_spacing(const std::vector<int64_t>& on, int64_t step, size_t skip, const char* what) {
    if (on.size() < skip + 5) { std::printf("  %s: only %zu onsets\n", what, on.size()); return false; }
    bool ok = true;
    for (size_t i = skip + 1; i < on.size(); ++i) {
        if (on[i] - on[i - 1] != step) {
            if (ok) std::printf("  %s: onset %zu spacing %lld (want %lld)\n", what, i,
                                (long long)(on[i] - on[i - 1]), (long long)step);
            ok = false;
        }
    }
    return ok;
}

static const Device kDevices[] = {
    {"paired 512 (ANS13 dmix)", 512, 2, 1024},
    {"dmix 940.8/21.33ms (pairs + singles)", 512, 0, 940.8, true},
    {"single 940", 940, 1, 940},
    {"single 256", 256, 1, 256},
};

}  // namespace

int main() {
    // 1) Exact spacing for every device, several note rates, with jitter and catch-up frames.
    for (const Device& d : kDevices) {
        for (int n : {1, 2, 3, 6}) {
            Sim s;
            s.sch.set_buffer_samples(d.block);
            run(s, d, 600, n, true);
            char what[96];
            std::snprintf(what, sizeof what, "%s every %d", d.name, n);
            CHECK(exact_spacing(s.onsets, 735LL * n, 0, what), "%s", what);
            CHECK(s.onsets.size() >= size_t(600 / n) - 3, "%s: %zu onsets", what, s.onsets.size());
        }
    }

    // 1b) Over-budget loops (17.5 / 31.8 / 59.8 ms per tick, a note every tick, and every 4 ticks
    // at 20 ms): the scheduler must notice and fall back, so the spacing is no worse than the old
    // behaviour (std deviation of the onset spacing within 10% + 20 samples).
    {
        auto sd = [](const std::vector<int64_t>& on, size_t skip) {
            double m = 0, v = 0; size_t n = 0;
            for (size_t i = skip + 1; i < on.size(); ++i) { m += double(on[i] - on[i - 1]); ++n; }
            if (!n) return 0.0;
            m /= double(n);
            for (size_t i = skip + 1; i < on.size(); ++i) { double d = double(on[i] - on[i - 1]) - m; v += d * d; }
            return std::sqrt(v / double(n));
        };
        struct Case { double tick_us; int every; };
        for (const Case& c : {Case{17500, 1}, Case{20000, 4}, Case{31800, 1}, Case{59800, 1}}) {
            // note_every is in frames; the spacing is compared in samples, so the same notes are
            // queued in both runs and only the scheduling differs.
            Sim a, b;
            b.sch.even = false;
            a.sch.set_buffer_samples(512); b.sch.set_buffer_samples(512);
            run(a, kDevices[1], 900, c.every, false, 400, c.tick_us);
            run(b, kDevices[1], 900, c.every, false, 400, c.tick_us);
            const double sa = sd(a.onsets, 40), sb = sd(b.onsets, 40);
            CHECK(sa <= sb * 1.10 + 20.0, "over budget %.1f ms every %d: sd even=%.0f old=%.0f samples",
                  c.tick_us / 1000.0, c.every, sa, sb);
            if (c.tick_us >= 17500) CHECK(a.sch.unstable() || c.tick_us == 17500, "over budget %.1f ms: unstable flag", c.tick_us / 1000.0);
        }
        // A 60 Hz loop must stay on the anchor (never flagged) on the dmix pattern.
        Sim s; s.sch.set_buffer_samples(512);
        run(s, kDevices[1], 900, 1, true);
        CHECK(!s.sch.unstable(), "60 Hz must not be flagged unstable");
        CHECK(exact_spacing(s.onsets, 735, 0, "dmix 60 Hz"), "dmix 60 Hz exact");
    }

    // 1c) One audio underrun (an 80 ms burst of callbacks) must not wedge the scheduler: the lead
    // stays below the re-anchor window, and after the burst window passes it returns to normal.
    {
        Sim s;
        s.sch.set_buffer_samples(512);
        double t = 0;
        auto pair = [&]() { s.render_block(512, t); s.render_block(512, t + 100); t += 23219.0; };
        for (int i = 0; i < 40; ++i) pair();
        const int lead_normal = s.sch.lead_samples();
        for (int i = 0; i < 20; ++i) s.render_block(512, t + i * 10.0);      // 10240 samples back to back
        t += 1000;
        const int lead_hurt = s.sch.lead_samples();
        CHECK(lead_hurt <= AudioScheduler::kBaseLead + AudioScheduler::kMaxBurst, "lead %d capped", lead_hurt);
        CHECK(lead_hurt + AudioScheduler::kMaxBurst < AudioScheduler::kReanchorAhead, "lead leaves room");
        for (int i = 0; i < 700; ++i) pair();     // ~16 s of normal pairs: the burst window rolls over twice
        CHECK(s.sch.lead_samples() == lead_normal, "lead back to %d (got %d)", lead_normal, s.sch.lead_samples());
    }
    // 1d) Burst of >= 4410 samples (suspend/resume): spacing recovers to exact.
    {
        Sim s;
        s.sch.set_buffer_samples(512);
        double t = 0;
        for (int i = 0; i < 20; ++i) { s.render_block(512, t); s.render_block(512, t + 100); t += 23219.0; }
        for (int i = 0; i < 12; ++i) s.render_block(512, t + i);   // 6144 samples at once
        run(s, kDevices[1], 300, 1, false, 0);
        CHECK(!s.onsets.empty() && exact_spacing(s.onsets, 735, s.onsets.size() > 30 ? 20 : 0, "after huge burst"), "exact after a huge burst");
    }

    // 2) Negative control: the old behaviour (start at the next callback) is not exact on the
    // paired-burst device.
    {
        Sim s;
        s.sch.even = false;
        s.sch.set_buffer_samples(512);
        run(s, kDevices[0], 600, 1, false);
        CHECK(!exact_spacing(s.onsets, 735, 0, "even=0 control"), "old behaviour should snap to the callback grid");
    }

    // 3) Re-anchor when the frame goes backward: spacing is exact on each side; the first note
    // after the jump lands at now + lead (and not in the past).
    {
        Sim s;
        const Device& d = kDevices[0];
        s.sch.set_buffer_samples(d.block);
        // warm up and measure bursts
        for (int i = 0; i < 40; ++i) { s.render_block(512, i * 23219.0); s.render_block(512, i * 23219.0 + 100); }
        const int64_t now0 = s.sch.position();
        const int lead0 = s.sch.lead_samples();
        s.queue_note(1000);
        s.queue_note(1001);
        for (int i = 0; i < 4; ++i) { s.render_block(512, 1e6 + i); }
        s.queue_note(5);   // backward
        const int64_t now1 = s.sch.position();
        const int lead1 = s.sch.lead_samples();
        for (int i = 0; i < 20; ++i) { s.render_block(512, 2e6 + i * 12000.0); }
        CHECK(s.onsets.size() == 3, "backward: %zu onsets", s.onsets.size());
        if (s.onsets.size() == 3) {
            CHECK(s.onsets[1] - s.onsets[0] == 735, "backward first pair");
            const int lead = lead0;
            CHECK(lead >= 529 + 1024, "lead %d should include the measured 1024 burst", lead);
            CHECK(s.onsets[0] - 1 == now0 + lead, "first anchor at now+lead (%lld vs %lld)",
                  (long long)s.onsets[0] - 1, (long long)(now0 + lead));
            CHECK(s.onsets[2] - 1 == now1 + lead1, "re-anchor after backward frame (%lld vs %lld)",
                  (long long)s.onsets[2] - 1, (long long)(now1 + lead1));
        }
    }

    // 4) Stall longer than the lead (t < now) re-anchors; a start > 100 ms ahead re-anchors. The
    // frames are >= 120 ticks apart so the over-budget detector (two re-anchors within 2 s)
    // stays out of the way here.
    {
        Sim s;
        s.sch.set_buffer_samples(512);
        for (int i = 0; i < 40; ++i) { s.render_block(512, i * 11610.0); }
        s.queue_note(10);
        for (int i = 0; i < 200; ++i) s.render_block(512, 1e6 + i);      // 2.3 s stall (102400 samples)
        const int64_t now_a = s.sch.position();
        const int lead_a = s.sch.lead_samples();
        s.queue_note(10 + 130);                                          // t = anchor + 95550 < now
        for (int i = 0; i < 20; ++i) s.render_block(512, 2e6 + i);
        const int64_t now_b = s.sch.position();
        const int lead_b = s.sch.lead_samples();
        s.queue_note(140 + 300);                                         // 5 s ahead: re-anchor
        for (int i = 0; i < 20; ++i) s.render_block(512, 3e6 + i);
        CHECK(s.onsets.size() == 3, "stall: %zu onsets", s.onsets.size());
        CHECK(!s.sch.unstable(), "isolated re-anchors must not flag over budget");
        if (s.onsets.size() == 3) {
            CHECK(s.onsets[1] - 1 == now_a + lead_a, "stall re-anchors to now+lead");
            CHECK(s.onsets[2] - 1 == now_b + lead_b, "far-ahead start re-anchors to now+lead (%lld vs %lld)",
                  (long long)(s.onsets[2] - 1), (long long)(now_b + lead_b));
        }
    }

    // 5) clear_voices and mute drop pending notes (clear_voices also drops the anchor).
    {
        Sim s;
        s.sch.set_buffer_samples(512);
        s.queue_note(1);
        s.sch.clear_voices();
        for (int i = 0; i < 10; ++i) s.render_block(512, i);
        CHECK(s.onsets.empty(), "clear_voices drops pending");
        s.queue_note(2);
        s.sch.muted.store(true);
        for (int i = 0; i < 10; ++i) s.render_block(512, 1000 + i);   // muted: clock still advances
        CHECK(s.sch.position() == 20 * 512, "clock advances while muted");
        s.sch.muted.store(false);
        for (int i = 0; i < 10; ++i) s.render_block(512, 2000 + i);
        CHECK(s.onsets.empty(), "mute drops pending");
        s.queue_note(3);
        for (int i = 0; i < 10; ++i) s.render_block(512, 3000 + i);
        CHECK(s.onsets.size() == 1, "plays again after unmute");
    }

    // 6) Pending queue overflow drops and counts, never blocks or allocates.
    {
        Sim s;
        int32_t rec[5 * 40];
        for (int i = 0; i < 40; ++i) { rec[i * 5] = 0; rec[i * 5 + 1] = 500; rec[i * 5 + 2] = 500; rec[i * 5 + 3] = 5; rec[i * 5 + 4] = 3; }
        for (int f = 0; f < 10; ++f) s.sch.queue(rec, 40, 99, f);
        CHECK(s.sch.dropped() == 400 - AudioScheduler::kMaxPending, "dropped %d", s.sch.dropped());
    }

    // 7) Voice stealing at the start sample: 8 long voices (4 music, 4 sfx), a 9th one tick later
    // must replace the OLDEST MUSIC voice at its start sample, not at queue time.
    {
        Sim s;
        s.sch.set_buffer_samples(512);
        int32_t rec[5 * 8];
        for (int i = 0; i < 8; ++i) { rec[i * 5] = 0; rec[i * 5 + 1] = 200 * (i + 1); rec[i * 5 + 2] = rec[i * 5 + 1]; rec[i * 5 + 3] = 1000; rec[i * 5 + 4] = 3; }
        s.sch.queue(rec, 8, 4, 0);     // records 4..7 are music
        const int32_t ninth[5] = {0, 3000, 3000, 1000, 3};
        for (int i = 0; i < 4; ++i) s.render_block(512, i);   // voices started (at the anchor, 529+512)
        s.sch.queue(ninth, 1, 99, 1);                          // starts 735 samples after the others
        std::vector<float> a;
        for (int i = 0; i < 12; ++i) { s.render_block(512, 10 + i); }
        // The output is a sum, so check via the voice count: render 8 voices for a while, a 9th must not
        // silence anything but the victim. Compare against a run without the 9th note.
        Sim r;
        r.sch.set_buffer_samples(512);
        r.sch.queue(rec, 8, 4, 0);
        for (int i = 0; i < 4; ++i) r.render_block(512, i);
        for (int i = 0; i < 12; ++i) r.render_block(512, 10 + i);
        const int64_t s9 = int64_t(r.sch.lead_samples()) + 735;   // anchor (pos 0 + lead) + 735
        // Before the 9th start, both outputs are identical (stealing did not happen at queue time).
        bool same_before = true;
        for (int64_t k = 0; k < s9 && k < int64_t(s.out.size()); ++k) if (s.out[size_t(k)] != r.out[size_t(k)]) { same_before = false; break; }
        CHECK(same_before, "stealing must not happen before the 9th note's start sample");
        bool differs_after = false;
        for (int64_t k = s9; k < int64_t(s.out.size()) && k < s9 + 400; ++k) if (s.out[size_t(k)] != r.out[size_t(k)]) { differs_after = true; break; }
        CHECK(differs_after, "the 9th note changes the mix from its start sample");
    }

    // 8) Catch-up after a stall or a cart load: the main loop (accumulator, dt cap 0.1 s, at most 4
    // ticks per iteration, 4 ms of work per tick) runs the backlog back to back. The ticks that
    // cannot use the anchor start at the next callback without anchoring; the first tick without
    // backlog anchors. Afterwards the spacing is exact, the over-budget fallback never trips and
    // the delay is the normal lead, not the backlog.
    for (const Device& d : kDevices) {
        for (int every : {1, 8}) {
            for (double stall_ms : {60.0, 300.0}) {
                Sim s;
                s.sch.set_buffer_samples(d.block);
                // device callbacks for the whole run
                std::vector<Event> ev;
                const double us_per_sample = 1e6 / AudioScheduler::kSampleRate;
                const double total_us = 12e6;
                double deficit = 0;
                for (double g = 0; g < total_us; g += d.group_period * us_per_sample) {
                    int n_cb = d.per_group;
                    if (d.dmix) { deficit += d.group_period; n_cb = int(deficit / d.block); deficit -= n_cb * d.block; }
                    for (int k = 0; k < n_cb; ++k) ev.push_back({g + k * 100.0, 0, 0});
                }
                // main loop: wall-clock iterations every 1 ms; stall once at 3 s
                const double tick_us = 1e6 / 60.0;
                double accum = 0, prev = 0, wall = 0;
                int64_t frame = 0;
                bool stalled = false;
                std::vector<double> q_us;      // queue time per tick
                std::vector<int> q_backlog;
                std::vector<int64_t> q_frame;
                while (wall < 10e6) {
                    wall += 1000.0;
                    if (!stalled && wall >= 3e6) { wall += stall_ms * 1000.0; stalled = true; }
                    double dt = std::min((wall - prev) / 1e6, 0.1);
                    prev = wall;
                    accum += dt;
                    int steps = 0;
                    while (accum >= tick_us / 1e6 && steps < 4) {
                        accum -= tick_us / 1e6;
                        ++steps;
                        ev.push_back({wall + steps * 4000.0, 1, frame});
                        q_backlog.push_back(int(std::min(accum / (tick_us / 1e6), 8.0)));
                        ++frame;
                    }
                }
                std::stable_sort(ev.begin(), ev.end(), [](const Event& a, const Event& b) { return a.t_us < b.t_us; });
                for (const Event& e : ev) {
                    if (e.kind == 0) { s.render_block(d.block, e.t_us); continue; }
                    // find the backlog of this tick: queue events are in frame order
                    const int bl = q_backlog[size_t(e.frame)];
                    if (e.frame % every == 0) {
                        const int32_t rec[5] = {0, 1000, 1000, 8, 15};
                        s.sch.queue(rec, 1, 99, e.frame, bl);
                    }
                }
                // Onsets after the stall settles (last 5 s) must be exactly spaced.
                std::vector<int64_t> tail;
                const int64_t from = int64_t(6.0 * AudioScheduler::kSampleRate);
                for (int64_t o : s.onsets) if (o >= from) tail.push_back(o);
                char what[128];
                std::snprintf(what, sizeof what, "catch-up %s every %d stall %.0f ms", d.name, every, stall_ms);
                CHECK(!s.sch.unstable(), "%s: fallback tripped", what);
                CHECK(exact_spacing(tail, 735LL * every, 0, what), "%s: spacing", what);
            }
        }
    }

    // web-parity synth: unit tests, then the A/B against the web engine (plan_NATIVE_AUDIO_PARITY.md)
    g_fail += audiodsp::run_dsp_tests();
    g_fail += audioparity::run_parity_tests();

    std::printf(g_fail ? "pocket_audio_test: %d FAILED\n" : "pocket_audio_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
