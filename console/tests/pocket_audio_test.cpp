// SDL-free test of the native tick-timed audio scheduler (console/native/pocket_audio.hpp).
// A simulated 60 Hz main loop (jitter, occasional catch-up ticks) queues short notes while
// simulated devices pull blocks; onsets in the output must be exactly 735*N samples apart.
#include "alsa_hw.hpp"
#include "pocket_audio.hpp"
#include "audio_dsp_test.hpp"      // unit tests of the web-parity DSP (biquad, noise, band-limiting, envelope, compressor)
#include "audio_parity_test.hpp"   // native-vs-web A/B against Chromium-derived reference numbers
#include "slide_audio_test.hpp"    // the legato lead: HOLD and SLIDE records (plan_MUSIC_SLIDE T8)
#include "mix_fix_test.hpp"        // the repairs of the music mix (safety cut, new game, glue, mute)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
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
    int sr;
    AudioScheduler sch;
    // the timing tests locate onsets in the raw voices: no compressor, so no 6 ms pre-delay and no gain smoothing
    explicit Sim(int r) : sr(r), sch(r) { sch.set_master_stage(false); }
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
    const double us_per_sample = 1e6 / s.sr;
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

static bool spacing_ok(const std::vector<int64_t>& on, int n, int sr, size_t skip, const char* what) {
    if (sr % 60 == 0) return exact_spacing(on, AudioScheduler::tick_offset(n, sr), skip, what);
    if (on.size() < skip + 5) { std::printf("  %s: only %zu onsets\n", what, on.size()); return false; }
    const double step = double(n) * sr / 60.0;
    const int64_t lo = int64_t(std::floor(step)), hi = int64_t(std::ceil(step));
    for (size_t i = skip + 1; i < on.size(); ++i) {
        const int64_t d = on[i] - on[i - 1];
        if (d != lo && d != hi) { std::printf("  %s: onset %zu spacing %lld (want %lld or %lld)\n", what, i, (long long)d, (long long)lo, (long long)hi); return false; }
        const double drift = double(on[i] - on[skip]) - double(i - skip) * step;
        if (std::fabs(drift) >= 1.0) { std::printf("  %s: onset %zu drift %.3f\n", what, i, drift); return false; }
    }
    return true;
}

static const Device kDevices[] = {
    {"paired 512 (ANS13 dmix)", 512, 2, 1024},
    {"dmix 940.8/21.33ms (pairs + singles)", 512, 0, 940.8, true},
    {"single 940", 940, 1, 940},
    {"single 256", 256, 1, 256},
};

}  // namespace

#define CHECKR(c, fmt, ...) CHECK(c, "[%d] " fmt, sr, ##__VA_ARGS__)
static void timing_tests(int sr) {
    const double pair_us = 1024.0 * 1e6 / sr;   // two 512-sample callbacks back to back, as dmix pairs them
    // 1) Exact spacing for every device, several note rates, with jitter and catch-up frames.
    for (const Device& d : kDevices) {
        for (int n : {1, 2, 3, 6}) {
            Sim s(sr);
            s.sch.set_buffer_samples(d.block);
            run(s, d, 600, n, true);
            char what[96];
            std::snprintf(what, sizeof what, "%s every %d", d.name, n);
            CHECKR(spacing_ok(s.onsets, n, sr, 0, what), "%s", what);
            CHECKR(s.onsets.size() >= size_t(600 / n) - 3, "%s: %zu onsets", what, s.onsets.size());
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
            Sim a(sr), b(sr);
            b.sch.even = false;
            a.sch.set_buffer_samples(512); b.sch.set_buffer_samples(512);
            run(a, kDevices[1], 900, c.every, false, 400, c.tick_us);
            run(b, kDevices[1], 900, c.every, false, 400, c.tick_us);
            const double sa = sd(a.onsets, 40), sb = sd(b.onsets, 40);
            CHECKR(sa <= sb * 1.10 + 20.0, "over budget %.1f ms every %d: sd even=%.0f old=%.0f samples",
                  c.tick_us / 1000.0, c.every, sa, sb);
            if (c.tick_us >= 17500) CHECKR(a.sch.unstable() || c.tick_us == 17500, "over budget %.1f ms: unstable flag", c.tick_us / 1000.0);
        }
        // A 60 Hz loop must stay on the anchor (never flagged) on the dmix pattern.
        Sim s(sr); s.sch.set_buffer_samples(512);
        run(s, kDevices[1], 900, 1, true);
        CHECKR(!s.sch.unstable(), "60 Hz must not be flagged unstable");
        CHECKR(spacing_ok(s.onsets, 1, sr, 0, "dmix 60 Hz"), "dmix 60 Hz exact");
    }

    // 1c) One audio underrun (an 80 ms burst of callbacks) must not wedge the scheduler: the lead
    // stays below the re-anchor window, and after the burst window passes it returns to normal.
    {
        Sim s(sr);
        s.sch.set_buffer_samples(512);
        double t = 0;
        auto pair = [&]() { s.render_block(512, t); s.render_block(512, t + 100); t += pair_us; };
        for (int i = 0; i < 40; ++i) pair();
        const int lead_normal = s.sch.lead_samples();
        for (int i = 0; i < 20; ++i) s.render_block(512, t + i * 10.0);      // 10240 samples back to back
        t += 1000;
        const int lead_hurt = s.sch.lead_samples();
        CHECKR(lead_hurt <= s.sch.base_lead() + s.sch.max_burst(), "lead %d capped", lead_hurt);
        CHECKR(lead_hurt + s.sch.max_burst() < s.sch.reanchor_ahead(), "lead leaves room");
        for (int i = 0; i < 700; ++i) pair();     // ~16 s of normal pairs: the burst window rolls over twice
        CHECKR(s.sch.lead_samples() == lead_normal, "lead back to %d (got %d)", lead_normal, s.sch.lead_samples());
    }
    // 1d) Burst of >= 4410 samples (suspend/resume): spacing recovers to exact.
    {
        Sim s(sr);
        s.sch.set_buffer_samples(512);
        double t = 0;
        for (int i = 0; i < 20; ++i) { s.render_block(512, t); s.render_block(512, t + 100); t += pair_us; }
        for (int i = 0; i < 12; ++i) s.render_block(512, t + i);   // 6144 samples at once
        run(s, kDevices[1], 300, 1, false, 0);
        CHECKR(!s.onsets.empty() && spacing_ok(s.onsets, 1, sr, s.onsets.size() > 30 ? 20 : 0, "after huge burst"), "exact after a huge burst");
    }

    // 2) Negative control: the old behaviour (start at the next callback) is not exact on the
    // paired-burst device.
    {
        Sim s(sr);
        s.sch.even = false;
        s.sch.set_buffer_samples(512);
        run(s, kDevices[0], 600, 1, false);
        CHECKR(!spacing_ok(s.onsets, 1, sr, 0, "even=0 control"), "old behaviour should snap to the callback grid");
    }

    // 3) Re-anchor when the frame goes backward: spacing is exact on each side; the first note
    // after the jump lands at now + lead (and not in the past).
    {
        Sim s(sr);
        const Device& d = kDevices[0];
        s.sch.set_buffer_samples(d.block);
        // warm up and measure bursts
        for (int i = 0; i < 40; ++i) { s.render_block(512, i * pair_us); s.render_block(512, i * pair_us + 100); }
        const int64_t now0 = s.sch.position();
        const int lead0 = s.sch.lead_samples();
        s.queue_note(1000);
        s.queue_note(1001);
        for (int i = 0; i < 4; ++i) { s.render_block(512, 1e6 + i); }
        s.queue_note(5);   // backward
        const int64_t now1 = s.sch.position();
        const int lead1 = s.sch.lead_samples();
        for (int i = 0; i < 20; ++i) { s.render_block(512, 2e6 + i * 12000.0); }
        CHECKR(s.onsets.size() == 3, "backward: %zu onsets", s.onsets.size());
        if (s.onsets.size() == 3) {
            CHECKR(s.onsets[1] - s.onsets[0] == s.sch.tick_offset(1), "backward first pair");
            const int lead = lead0;
            CHECKR(lead >= s.sch.base_lead() + 1024, "lead %d should include the measured 1024 burst", lead);
            CHECKR(s.onsets[0] - 1 == now0 + lead, "first anchor at now+lead (%lld vs %lld)",
                  (long long)s.onsets[0] - 1, (long long)(now0 + lead));
            CHECKR(s.onsets[2] - 1 == now1 + lead1, "re-anchor after backward frame (%lld vs %lld)",
                  (long long)s.onsets[2] - 1, (long long)(now1 + lead1));
        }
    }

    // 4) Stall longer than the lead (t < now) re-anchors; a start > 100 ms ahead re-anchors. The
    // frames are >= 120 ticks apart so the over-budget detector (two re-anchors within 2 s)
    // stays out of the way here.
    {
        Sim s(sr);
        s.sch.set_buffer_samples(512);
        for (int i = 0; i < 40; ++i) { s.render_block(512, i * 11610.0); }
        s.queue_note(10);
        const int stall_blocks = int(std::lround(200.0 * sr / 44100));   // 2.32 s: longer than the 130 ticks below
        for (int i = 0; i < stall_blocks; ++i) s.render_block(512, 1e6 + i);      // 2.3 s stall (102400 samples)
        const int64_t now_a = s.sch.position();
        const int lead_a = s.sch.lead_samples();
        s.queue_note(10 + 130);                                          // t = anchor + 95550 < now
        for (int i = 0; i < 20; ++i) s.render_block(512, 2e6 + i);
        const int64_t now_b = s.sch.position();
        const int lead_b = s.sch.lead_samples();
        s.queue_note(140 + 300);                                         // 5 s ahead: re-anchor
        for (int i = 0; i < 20; ++i) s.render_block(512, 3e6 + i);
        CHECKR(s.onsets.size() == 3, "stall: %zu onsets", s.onsets.size());
        CHECKR(!s.sch.unstable(), "isolated re-anchors must not flag over budget");
        if (s.onsets.size() == 3) {
            CHECKR(s.onsets[1] - 1 == now_a + lead_a, "stall re-anchors to now+lead");
            CHECKR(s.onsets[2] - 1 == now_b + lead_b, "far-ahead start re-anchors to now+lead (%lld vs %lld)",
                  (long long)(s.onsets[2] - 1), (long long)(now_b + lead_b));
        }
    }

    // 5) clear_voices and mute drop pending notes (clear_voices also drops the anchor).
    {
        Sim s(sr);
        s.sch.set_buffer_samples(512);
        s.queue_note(1);
        s.sch.clear_voices();
        for (int i = 0; i < 10; ++i) s.render_block(512, i);
        CHECKR(s.onsets.empty(), "clear_voices drops pending");
        s.queue_note(2);
        s.sch.muted.store(true);
        for (int i = 0; i < 10; ++i) s.render_block(512, 1000 + i);   // muted: clock still advances
        CHECKR(s.sch.position() == 20 * 512, "clock advances while muted");
        s.sch.muted.store(false);
        for (int i = 0; i < 10; ++i) s.render_block(512, 2000 + i);
        CHECKR(s.onsets.empty(), "mute drops pending");
        s.queue_note(3);
        for (int i = 0; i < 10; ++i) s.render_block(512, 3000 + i);
        CHECKR(s.onsets.size() == 1, "plays again after unmute");
    }

    // 5b) a new game begins on a clock of its own: after clear_voices the first note comes one lead after its tick, wherever the old game's anchor lay
    {
        Sim s(sr);
        s.sch.set_buffer_samples(512);
        s.queue_note(1000);
        for (int i = 0; i < 4; ++i) s.render_block(512, i);
        s.sch.clear_voices();
        s.queue_note(1001);
        CHECKR(s.sch.last_target_for_test() == s.sch.position() + s.sch.lead_samples(), "the first note of a new game: at %lld, want %lld",
               (long long)s.sch.last_target_for_test(), (long long)(s.sch.position() + s.sch.lead_samples()));
    }

    // 6) Pending queue overflow drops and counts, never blocks or allocates.
    {
        Sim s(sr);
        int32_t rec[5 * 40];
        for (int i = 0; i < 40; ++i) { rec[i * 5] = 0; rec[i * 5 + 1] = 500; rec[i * 5 + 2] = 500; rec[i * 5 + 3] = 5; rec[i * 5 + 4] = 3; }
        for (int f = 0; f < 10; ++f) s.sch.queue(rec, 40, 99, f);
        CHECKR(s.sch.dropped() == 400 - AudioScheduler::kMaxPending, "dropped %d", s.sch.dropped());
    }

    // 7) Voice stealing at the start sample: 8 long voices (4 music, 4 sfx), a 9th one tick later
    // must replace the OLDEST MUSIC voice at its start sample, not at queue time.
    {
        Sim s(sr);
        s.sch.set_buffer_samples(512);
        int32_t rec[5 * 8];
        for (int i = 0; i < 8; ++i) { rec[i * 5] = 0; rec[i * 5 + 1] = 200 * (i + 1); rec[i * 5 + 2] = rec[i * 5 + 1]; rec[i * 5 + 3] = 1000; rec[i * 5 + 4] = 3; }
        s.sch.queue(rec, 8, 4, 0);     // records 4..7 are music
        const int32_t ninth[5] = {0, 3000, 3000, 1000, 3};
        const int pre = int((s.sch.lead_samples() + s.sch.tick_offset(1) - 1) / 512);   // 4 at 44.1 and 48 kHz, 3 at 32 kHz
        for (int i = 0; i < pre; ++i) s.render_block(512, i);   // voices started (at the anchor, 529+512)
        s.sch.queue(ninth, 1, 99, 1);                          // starts 735 samples after the others
        std::vector<float> a;
        for (int i = 0; i < 12; ++i) { s.render_block(512, 10 + i); }
        // The output is a sum, so check via the voice count: render 8 voices for a while, a 9th must not
        // silence anything but the victim. Compare against a run without the 9th note.
        Sim r(sr);
        r.sch.set_buffer_samples(512);
        r.sch.queue(rec, 8, 4, 0);
        for (int i = 0; i < pre; ++i) r.render_block(512, i);
        for (int i = 0; i < 12; ++i) r.render_block(512, 10 + i);
        const int64_t s9 = int64_t(r.sch.lead_samples()) + r.sch.tick_offset(1);   // anchor (pos 0 + lead) + 735
        // Before the 9th start, both outputs are the same (stealing did not happen at queue time): to the last digits, for the runs in which the
        // voices are rendered are cut where a note starts.
        auto off = [&](int64_t k) { return std::fabs(s.out[size_t(k)] - r.out[size_t(k)]); };
        bool same_before = true;
        for (int64_t k = 0; k < s9 && k < int64_t(s.out.size()); ++k) if (off(k) > 2e-7f) { same_before = false; break; }
        CHECKR(same_before, "stealing must not happen before the 9th note's start sample");
        bool differs_after = false;
        for (int64_t k = s9; k < int64_t(s.out.size()) && k < s9 + 400; ++k) if (off(k) > 1e-3f) { differs_after = true; break; }
        CHECKR(differs_after, "the 9th note changes the mix from its start sample");
    }

    // 7b) ... and the victim is the music voice that has sounded longest, whatever place it has: an older effect stays, and so does a music voice
    // in an earlier place that began later.
    {
        Sim s(sr);
        s.sch.even = false;
        auto note = [&](int f, int ms, bool music) { const int32_t rec[5] = {0, f, f, ms, 3}; s.sch.queue(rec, 1, music ? 0 : 99, 1); s.render_block(64, 0); };
        for (int i = 0; i < 3; ++i) note(200 + i, 2000, false);      // three effects, the oldest of all
        note(300, 20, true);                                         // a short music note: its place (3) is free again soon
        for (int i = 0; i < 4; ++i) note(401 + i, 2000, true);       // places 4 to 7
        for (int i = 0; i < 40; ++i) s.render_block(64, 0);
        note(305, 2000, true);                                       // takes place 3, and is the youngest
        bool full = true;
        for (int v = 0; v < AudioScheduler::kMaxVoices; ++v) full = full && s.sch.voice_for_test(v).active;
        note(500, 2000, true);                                       // the ninth
        std::string left;
        for (int v = 0; v < AudioScheduler::kMaxVoices; ++v) left += std::to_string(int(s.sch.voice_for_test(v).f0)) + " ";
        CHECKR(full && left == "200 201 202 305 500 402 403 404 ", "the ninth note took the wrong place: %s", left.c_str());
    }

    // 8) Catch-up after a stall or a cart load: the main loop (accumulator, dt cap 0.1 s, at most 4
    // ticks per iteration, 4 ms of work per tick) runs the backlog back to back. The ticks that
    // cannot use the anchor start at the next callback without anchoring; the first tick without
    // backlog anchors. Afterwards the spacing is exact, the over-budget fallback never trips and
    // the delay is the normal lead, not the backlog.
    for (const Device& d : kDevices) {
        for (int every : {1, 8}) {
            for (double stall_ms : {60.0, 300.0}) {
                Sim s(sr);
                s.sch.set_buffer_samples(d.block);
                // device callbacks for the whole run
                std::vector<Event> ev;
                const double us_per_sample = 1e6 / sr;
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
                    wall += steps * 4000.0;      // the turn lasts as long as its ticks: the next one's come after them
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
                const int64_t from = int64_t(6.0 * sr);
                for (int64_t o : s.onsets) if (o >= from) tail.push_back(o);
                char what[128];
                std::snprintf(what, sizeof what, "catch-up %s every %d stall %.0f ms", d.name, every, stall_ms);
                CHECKR(!s.sch.unstable(), "%s: fallback tripped", what);
                CHECKR(spacing_ok(tail, every, sr, 0, what), "%s: spacing", what);
            }
        }
    }

    // 8b) A game whose pictures come slower than its ticks: the loop runs two or three ticks in one turn (30 and 20 pictures a second, 45 to 60 mixed,
    // 50 with no screen to wait for) or stands still for 50 ms now and then. Every note still comes at its tick's place on the clock, none at the next
    // callback, and the anchor never moves. (Two ticks in one turn were thought to drop it: TODO "Tick-Timed Note Starts", open point 4.)
    for (const Device& d : kDevices) {
        struct Loop { const char* name; double turn_ms[4]; };
        for (const Loop& lp : {Loop{"30 pictures", {33.34, 33.33, 33.33, 33.34}}, Loop{"20 pictures", {49.9, 50.1, 50.0, 50.0}}, Loop{"45 to 60 pictures", {16.7, 33.3, 16.7, 16.7}},
                               Loop{"50 pictures", {20.3, 19.7, 20.4, 19.6}}, Loop{"a turn of 50 ms in four", {16.7, 16.6, 50.0, 16.7}}}) {
            Sim s(sr);
            s.sch.set_buffer_samples(d.block);
            std::vector<Event> ev;
            std::vector<int> backlog;
            double deficit = 0;
            for (double g = 0; g < 16e6; g += d.group_period * 1e6 / sr) {
                int n_cb = d.per_group;
                if (d.dmix) { deficit += d.group_period; n_cb = int(deficit / d.block); deficit -= n_cb * d.block; }
                for (int k = 0; k < n_cb; ++k) ev.push_back({g + k * 100.0, 0, 0});
            }
            double wall = 400.0, accum = 0;
            for (int i = 0; wall < 15000; ++i) {
                const double turn = lp.turn_ms[i % 4], tick = 1000.0 / 60.0;
                wall += turn;
                accum += turn;
                for (int st = 0; accum >= tick && st < 4; ++st) {
                    accum -= tick;
                    ev.push_back({(wall + 2.0 * (st + 1)) * 1000.0, 1, int64_t(backlog.size())});
                    backlog.push_back(int(accum / tick));
                }
                accum = std::min(accum, tick);
            }
            std::stable_sort(ev.begin(), ev.end(), [](const Event& a, const Event& b) { return a.t_us < b.t_us; });
            std::vector<int64_t> at;
            const int32_t rec[5] = {0, 1000, 1000, 8, 15};
            for (const Event& e : ev) {
                if (e.kind == 0) { s.render_block(d.block, e.t_us); continue; }
                s.sch.queue(rec, 1, 99, e.frame, backlog[size_t(e.frame)]);
                at.push_back(s.sch.last_target_for_test());
            }
            // the first two seconds may still find the lead this loop needs; from there on each note stands one tick after the one before. (The device's
            // rhythm and the loop's drift against each other, so a later turn can be the worst one so far: one such step is allowed.)
            size_t off = 0;
            for (size_t i = 121; i < at.size(); ++i) if (at[i] < 0 || at[i - 1] < 0 || std::llabs(at[i] - at[i - 1] - s.sch.tick_offset(1)) > (sr % 60 ? 1 : 0)) ++off;
            const auto st = s.sch.starts();
            char what[128];
            std::snprintf(what, sizeof what, "%s on %s: %zu of %zu notes at a wrong distance, %lld late, %lld moves", lp.name, d.name, off, at.size(), (long long)st.late, (long long)st.moves);
            CHECKR(at.size() > 700 && off <= 3 && st.late <= 6 && !s.sch.unstable(), "%s", what);
            if (std::getenv("SHOW")) std::printf("  %d Hz: %s, %.1f ms\n", sr, what, st.delay_ms);
        }
    }

    // 8c) The lead such a loop needed does not stay for good: a turn of 50 ms every second for five seconds, then a minute without. The notes come later
    // for a while, the anchor creeps back without a step one could hear, and in the end there is nothing left of it.
    {
        Sim s(sr);
        s.sch.set_buffer_samples(256);
        const int32_t rec[5] = {0, 1000, 1000, 8, 15};
        double audio = 0, wall = 300;
        int64_t last = -1, widest = 0;
        int most = 0, end = -1;
        for (int f = 0; f < 4200; ++f) {
            wall += 1000.0 / 60.0;
            const double late = f < 300 && f % 60 == 50 ? 33.3 : f < 300 && f % 60 == 51 ? 16.6 : 0.0;   // three ticks at once
            while (audio <= wall + late) { s.render_block(256, audio * 1000.0); audio += 256 * 1000.0 / sr; }
            s.sch.queue(rec, 1, 99, f, late > 20 ? 2 : late > 0 ? 1 : 0);
            const int64_t t = s.sch.last_target_for_test();
            if (f > 320 && last >= 0) widest = std::max<int64_t>(widest, std::llabs(t - last - s.sch.tick_offset(1)));
            last = t;
            most = std::max(most, s.sch.extra_lead_for_test());
            end = s.sch.extra_lead_for_test();
        }
        CHECKR(most > sr / 200 && end == 0, "the extra lead: at most %d samples, %d at the end", most, end);
        CHECKR(widest > 0 && widest <= sr / AudioScheduler::kCreepDiv + 1, "the anchor creeps back in steps of up to %lld samples", (long long)widest);
    }

    // 9) exact grid with a known anchor: 61 consecutive ticks, one note each, never re-anchored
    {
        Sim s(sr);
        s.sch.set_buffer_samples(512);
        double t = 0;
        const double pair_us = 1024.0 * 1e6 / sr;
        for (int i = 0; i < 40; ++i) { s.render_block(512, t); s.render_block(512, t + 100); t += pair_us; }
        const int64_t now0 = s.sch.position();
        const int lead0 = s.sch.lead_samples();
        int k = 0;
        while (k <= 60) {
            if (s.sch.position() >= now0 + s.sch.tick_offset(k)) { s.queue_note(1000 + k); ++k; continue; }
            s.render_block(512, t); s.render_block(512, t + 100); t += pair_us;
        }
        for (int i = 0; i < 20; ++i) { s.render_block(512, t); s.render_block(512, t + 100); t += pair_us; }
        CHECKR(s.onsets.size() == 61, "grid: %zu onsets", s.onsets.size());
        CHECKR(!s.onsets.empty() && s.onsets[0] - 1 == now0 + lead0, "grid: first at now+lead");
        bool ok = s.onsets.size() == 61;
        for (size_t i = 0; ok && i < 61; ++i) if (s.onsets[i] - s.onsets[0] != (int64_t(i) * sr + 59) / 60) { std::printf("  grid %d: onset %zu at +%lld want +%lld\n", sr, i, (long long)(s.onsets[i]-s.onsets[0]), (long long)s.sch.tick_offset(int64_t(i))); ok = false; }
        CHECKR(ok, "grid exact");
        CHECKR(s.onsets.size() == 61 && s.onsets[60] - s.onsets[0] == sr, "60 ticks = 1 s exactly");
    }
}
#undef CHECKR

// The ALSA hardware-stream lookup: in-memory snapshots (no /proc, nothing to clean up).
static void alsa_hw_tests() {
    using namespace ember::alsa_hw;
    CHECK(parse_rate("access: MMAP_INTERLEAVED\nformat: S32_LE\nrate: 44100 (44100/1)\nperiod_size: 512\n") == 44100, "hw_params rate parsed");
    CHECK(parse_rate("closed\n") == 0 && parse_rate("") == 0, "closed hw_params has no rate");
    CHECK(parse_owner_pid("state: RUNNING\nowner_pid   : 1475\ntrigger_time: 1\n") == 1475 && parse_owner_pid("closed\n") == 0, "status owner_pid parsed");
    const int me = 4242;
    // PipeWire holds card0 at 44100 before and after; the game's null-device stream never shows: not ours
    {
        const std::vector<Stream> before = {{"card0/pcm0p/sub0", 44100, 1475}, {"card1/pcm0p/sub0", 0, 0}};
        const Pick p = pick(before, before, me);
        CHECK(p.rate == 44100 && !p.own, "another process's running stream is only a fallback (rate %d own %d)", p.rate, int(p.own));
    }
    // a stream that went from closed to open is the game's even when another stream is open and sorts first
    {
        const std::vector<Stream> before = {{"card0/pcm0p/sub0", 44100, 1475}, {"card1/pcm0p/sub0", 0, 0}};
        const std::vector<Stream> after = {{"card0/pcm0p/sub0", 44100, 1475}, {"card1/pcm0p/sub0", 48000, 999}};
        const Pick p = pick(before, after, me);
        CHECK(p.rate == 48000 && p.own, "closed -> open wins (rate %d own %d)", p.rate, int(p.own));
    }
    // two streams opened at once: the one owned by this process
    {
        const std::vector<Stream> before = {{"card0/pcm0p/sub0", 0, 0}, {"card1/pcm0p/sub0", 0, 0}};
        const std::vector<Stream> after = {{"card0/pcm0p/sub0", 44100, 1475}, {"card1/pcm0p/sub0", 48000, me}};
        const Pick p = pick(before, after, me);
        CHECK(p.rate == 48000 && p.own, "owner_pid breaks a tie (rate %d own %d)", p.rate, int(p.own));
    }
    // a dmix another client already holds: open before and after, owned by this process by pid only
    {
        const std::vector<Stream> held = {{"card0/pcm0p/sub0", 48000, me}};
        const Pick p = pick(held, held, me);
        CHECK(p.rate == 48000 && p.own, "owner_pid alone identifies it (rate %d own %d)", p.rate, int(p.own));
        CHECK(pick({}, {}, me).rate == 0, "nothing open: unknown");
    }
}

// F3: the oscillator's wrap (dsp::wrap_phase, with the step clamped as pocket_audio.hpp does) must give the very same double as the expression it
// replaced, v - floor(v / size) * size, at every sample. First on single positions over the whole domain [0, 2 size) with its edges; then as the synth
// runs it: a position stepped by min(f, sr / 2) * size / sr for every frequency the console accepts (20 to 20,000 Hz, steps of every size), at the three
// table sizes, the two sequences compared bit for bit at every sample.
static void wrap_phase_tests() {
    auto bits = [](double d) { uint64_t u; std::memcpy(&u, &d, 8); return u; };
    uint64_t seed = 88172645463325252ull;
    auto next = [&seed]() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; };
    auto unit = [&next]() { return double(next() >> 11) / 9007199254740992.0; };   // [0, 1)
    long bad = 0, n = 0;
    for (int size : {2048, 4096, 16384}) {
        const double s = double(size);
        std::vector<double> v = {0.0, 1e-300, 0.5, s * 0.5, s, std::nextafter(s, 0.0), std::nextafter(s, 1e9), 1.5 * s, std::nextafter(1.5 * s, 0.0),
                                 std::nextafter(2 * s, 0.0)};
        for (int i = 0; i < 400000; ++i) { const double u = unit(); v.push_back(u * 2 * s); v.push_back(s * (1.0 + (u - 0.5) * 1e-12)); }
        for (double x : v) {
            const double want = x - std::floor(x / size) * size, got = ember::pocket::dsp::wrap_phase(x, size);
            ++n;
            if (bits(want) != bits(got) && ++bad <= 5) std::printf("wrap_phase(%.17g, %d) = %.17g, the old expression gives %.17g\n", x, size, got, want);
        }
    }
    for (int sr : {32000, 44100, 48000, 96000}) {
        const int size = sr <= 24000 ? 2048 : sr <= 88200 ? 4096 : 16384;
        const double rate_scale = double(size) / sr;
        for (int k = 0; k < 400; ++k) {
            const double f = k < 40 ? 20.0 + k * 500.0 : (k < 80 ? 20000.0 - (k - 40) : 20.0 + unit() * 19980.0);
            double a = 0, b = 0;
            for (int i = 0; i < 4000 && bad < 5; ++i) {
                const double step = std::min(f, 0.5 * sr) * rate_scale;
                a += step; a -= std::floor(a / size) * size;                                                     // the old code
                b = ember::pocket::dsp::wrap_phase(b + std::fmax(0.0, step), size);                             // the new code
                ++n;
                if (bits(a) != bits(b)) { ++bad; std::printf("wrap differs: sr %d f %.3f sample %d: %.17g vs %.17g\n", sr, f, i, a, b); }
            }
        }
    }
    CHECK(bad == 0, "F3: dsp::wrap_phase equals v - floor(v / size) * size bit for bit (%ld positions, %ld differ)", n, bad);
}

// The voice blocks (a voice rendered in runs of up to 64 frames, in float and with a position of 32 bits) against the same scheduler rendering frame by
// frame in double: no sample of the raw sum may be off by more than -55 dB of the loudest, the whole difference must lie 90 dB below the sound.
// Notes of every wave, with sweeps, slides, holds, pads, lane-less music and sound effects, over odd block sizes that cut notes in the middle.
// A deterministic stand-in for the lane filters, the reverb and the glue (stateful, so the order of the sums shows in the result).
struct StubHook : ember::pocket::LaneHook {
    float lp[3] = {0, 0, 0}, rv[4] = {0, 0, 0, 0};
    long lane_n = 0, rev_n = 0, glue_n = 0;
    bool available(int, int) const override { return true; }
    void start(int, const int32_t*, double, bool) override {}
    void process(int l, float* b, int n) override { lane_n += n; for (int i = 0; i < n; ++i) { lp[l] = 0.6f * lp[l] + 0.4f * b[i]; b[i] = lp[l] + 0.1f * b[i]; } }
    bool reverb_available() const override { return true; }
    bool glue_available() const override { return true; }
    void reverb_process(const float* in, float* out, int n, int, int) override {
        rev_n += n;
        for (int i = 0; i < n; ++i) { out[i] = 0.5f * rv[3] + in[i]; rv[3] = rv[2]; rv[2] = rv[1]; rv[1] = rv[0]; rv[0] = out[i] * 0.7f; }
    }
    void glue_process(float* b, int n, int, int, int, int, uint32_t) override { glue_n += n; for (int i = 0; i < n; ++i) b[i] *= 0.85f; }
};


static void voice_block_tests() {
    uint64_t seed = 0x2545F4914F6CDD1Dull;
    auto next = [&seed]() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; };
    long total = 0, loud = 0, lane_n = 0, rev_n = 0, glue_n = 0;
    long cut_n = 0, one_n = 0, other_n = 0;
    uint64_t s3 = 0xD1B54A32D192ED03ull;
    auto cut = [&s3]() { s3 ^= s3 << 13; s3 ^= s3 >> 7; s3 ^= s3 << 17; return s3; };
    double raw_d = 0, raw_s = 0, raw_max = 0, raw_top = 0, full_d = 0, full_s = 0;
    for (int sr : {44100, 48000, 32000}) {
        for (int variant = 0; variant < 8; ++variant) {
            AudioScheduler a(sr), b(sr), c(sr), one(sr);      // c and one: as a, but what a renders in one call they render in pieces, one of them frame by frame
            b.set_block_voices(false);
            StubHook ha, hb, hc, h1;
            const bool hooked = variant >= 4;
            if (hooked) { a.set_lane_hook(&ha); b.set_lane_hook(&hb); c.set_lane_hook(&hc); one.set_lane_hook(&h1); for (AudioScheduler* x : {&a, &b, &c, &one}) x->set_clock_for_test([](void*) -> int64_t { return 0; }, nullptr); }
            const int32_t filt[24] = {1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0};
            const int32_t mixrow[16] = {3, 5, 8, 6, 6, 6, 6, 6, 4, 4, 0, 3, 100, 0, 0, 0};
            if (variant & 1) for (AudioScheduler* x : {&a, &b, &c, &one}) x->set_master_stage(false);
            uint64_t s2 = seed + uint64_t(variant) * 977 + uint64_t(sr);
            auto nx = [&s2]() { s2 ^= s2 << 13; s2 ^= s2 >> 7; s2 ^= s2 << 17; return s2; };
            std::vector<float> oa, ob, oc, o1;
            int64_t frame = 1;
            for (int blk = 0; blk < 260; ++blk) {
                if (blk % 3 == 0) {
                    int32_t rec[5 * 4];
                    const int cnt = 1 + int(nx() % 4);
                    for (int k = 0; k < cnt; ++k) {
                        const int wave = int(nx() % 5);
                        int f0 = 20 + int(nx() % 4000), f1 = (nx() % 3 == 0) ? 20 + int(nx() % 4000) : f0;
                        int e0 = wave | (int(nx() % 7) << AudioScheduler::kMixLaneShift);
                        if (nx() % 5 == 0) e0 |= AudioScheduler::kSlide;
                        if (nx() % 5 == 0) e0 |= AudioScheduler::kHold;
                        if (variant >= 2 && nx() % 4 == 0 && wave < 4) e0 |= AudioScheduler::kPad;
                        if (variant >= 6 && nx() % 4 == 0) e0 |= AudioScheduler::kSoft;
                        if (hooked && nx() % 3 == 0 && wave < 4) e0 |= int(1 + nx() % 3) << AudioScheduler::kLaneShift;
                        rec[k * 5 + 0] = e0; rec[k * 5 + 1] = f0; rec[k * 5 + 2] = f1;
                        rec[k * 5 + 3] = 1 + int(nx() % 400); rec[k * 5 + 4] = 1 + int(nx() % 15);
                    }
                    const int mf = int(nx() % 3);
                    for (AudioScheduler* x : {&a, &b, &c, &one}) x->queue(rec, cnt, mf, frame, 0, hooked ? filt : nullptr, hooked ? mixrow : nullptr);
                    ++frame;
                }
                const int n = 1 + int(nx() % 1500);
                std::vector<float> xa(static_cast<size_t>(n), 0.0f), xb(static_cast<size_t>(n), 0.0f);
                for (AudioScheduler* x : {&a, &b, &c, &one}) x->note_callback(n, int64_t(blk) * 1000000);
                a.render(xa.data(), n); b.render(xb.data(), n);
                std::vector<float> xc(static_cast<size_t>(n), 0.0f), x1(static_cast<size_t>(n), 0.0f);
                for (int k = 0; k < n;) { const int m = std::min(n - k, 1 + int(cut() % (blk % 5 == 0 ? 7 : 211))); c.render(xc.data() + k, m); k += m; }
                for (int k = 0; k < n; ++k) one.render(x1.data() + k, 1);
                oc.insert(oc.end(), xc.begin(), xc.end()); o1.insert(o1.end(), x1.begin(), x1.end());
                oa.insert(oa.end(), xa.begin(), xa.end()); ob.insert(ob.end(), xb.begin(), xb.end());
            }
            lane_n += ha.lane_n; rev_n += ha.rev_n; glue_n += ha.glue_n;
            for (size_t i = 0; i < oa.size(); ++i) { if (std::memcmp(&oa[i], &oc[i], 4) != 0) ++cut_n; if (std::memcmp(&oa[i], &o1[i], 4) != 0) ++one_n; if (std::memcmp(&oa[i], &ob[i], 4) != 0) ++other_n; }
            total += long(oa.size());
            for (size_t i = 0; i < oa.size(); ++i) {
                const double d = double(oa[i]) - ob[i], v = ob[i];
                if (variant & 1) { raw_d += d * d; raw_s += v * v; raw_max = std::max(raw_max, std::fabs(d)); raw_top = std::max(raw_top, std::fabs(v)); }
                else { full_d += d * d; full_s += v * v; }
                if (oa[i] != 0.0f) ++loud;
            }
        }
    }
    (void)seed; (void)next;
    CHECK(loud > 100000, "voice blocks: the test sound is not silent (%ld loud samples)", loud);
    CHECK(lane_n > 10000 && rev_n > 10000 && glue_n > 10000, "voice blocks: the filter, reverb and glue branches ran (%ld %ld %ld samples)", lane_n, rev_n, glue_n);
    const double raw = 10 * std::log10(raw_d / raw_s), peak = 20 * std::log10(raw_max / raw_top), full = 10 * std::log10(full_d / full_s);
    std::printf("voice blocks against frame by frame, %ld samples: %.1f dB without the master stage (largest single difference %.1f dB), %.1f dB with it\n", total, raw, peak, full);
    // exact: the sound does not depend on how the caller cuts it (the music plugin's bounce, and "stop and play again", rest on this)
    std::printf("the same sound in other pieces: %ld of %ld samples differ, frame by frame %ld; control, the voices by the other arithmetic: %ld\n", cut_n, total, one_n, other_n);
    CHECK(cut_n == 0, "voice blocks: blocks of any size give the same bits (%ld samples differ)", cut_n);
    CHECK(one_n == 0, "voice blocks: one frame at a time gives the same bits (%ld samples differ)", one_n);
    CHECK(other_n > 1000, "voice blocks, control: the comparison of bits sees another arithmetic (%ld samples)", other_n);
    CHECK(raw < -120 && peak < -95, "voice blocks: a voice in runs sounds as frame by frame (%.1f dB, largest %.1f dB)", raw, peak);
    CHECK(full < -120, "voice blocks: also behind the master compressor (%.1f dB)", full);
}

// The loops of pocket_audio_kern.hpp: the vector form and the plain one give the same bits (on a machine without NEON both are the plain one and
// this only runs it), and each does what its plain words say.
static void kern_tests() {
    namespace kern = ember::pocket::kern;
    uint64_t seed = 0x9E3779B97F4A7C15ull;
    auto next = [&seed]() { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; };
    auto unit = [&next]() { return float(double(next() >> 11) / 9007199254740992.0 * 2.0 - 1.0); };
    const auto& tb = ember::pocket::detail::shared_for(48000).tables;
    long bad = 0, runs = 0;
    auto same = [&](const void* a, const void* b, size_t n) { ++runs; if (std::memcmp(a, b, n) != 0) ++bad; };
    double worst = 0;
    for (int round = 0; round < 4000; ++round) {
        const int n = 4 * (1 + int(next() % 16)), odd = 1 + int(next() % 64);
        float x[64], y[64], g[64], a[64], b[64], tfs[64];
        for (int k = 0; k < 64; ++k) { x[k] = unit(); y[k] = unit(); g[k] = std::fabs(unit()); tfs[k] = std::fabs(unit()); }
        kern::Tone t{};
        const int shape = int(next() % 4), range = int(next() % uint64_t(tb.ranges - 1));
        t.hi = tb.table(shape, range); t.lo = tb.table(shape, range + 1);
        t.ph = uint32_t(next()); t.inc = uint32_t(next() >> 34); t.tf = std::fabs(unit()); t.bits = 12;
        if (round & 1) { t.dinc = uint32_t(int32_t(next() >> 50) - 8192); t.tfs = tfs; }
        kern::tone(t, a, n); kern::tone_plain(t, b, n); same(a, b, size_t(n) * 4);
        // the same reading in double, to see that the loop does what it says
        uint32_t ph = t.ph, inc = t.inc;
        for (int k = 0; k < n; ++k) {
            const double pos = double(ph) / double(1u << 20), fr = pos - std::floor(pos), tf = t.tfs ? tfs[k] : t.tf;
            const size_t i = size_t(pos), j = (i + 1) & 4095;
            const double want = (1 - tf) * ((1 - fr) * t.hi[i] + fr * t.hi[j]) + tf * ((1 - fr) * t.lo[i] + fr * t.lo[j]);
            worst = std::max(worst, std::fabs(want - b[k]));
            ph += inc; inc += t.dinc;
        }
        std::memcpy(a, x, sizeof a); std::memcpy(b, x, sizeof b); kern::ramp(a, n, g[0], y[0] * 0.01f); kern::ramp_plain(b, n, g[0], y[0] * 0.01f); same(a, b, sizeof a);
        std::memcpy(a, x, sizeof a); std::memcpy(b, x, sizeof b); kern::decay(a, n, g, 0.99f); kern::decay_plain(b, n, g, 0.99f); same(a, b, sizeof a);
        kern::warp(x, g, 1.7f, a, odd); kern::warp_plain(x, g, 1.7f, b, odd); same(a, b, size_t(odd) * 4);
        for (int k = 0; k < odd; ++k) worst = std::max(worst, std::fabs(double(x[k]) * double(1.7f) * std::sin(1.5707963267948966 * double(g[k])) - b[k]));
        std::memcpy(a, x, sizeof a); std::memcpy(b, x, sizeof b); kern::add(a, y, odd); kern::add_plain(b, y, odd); same(a, b, sizeof a);
        std::memcpy(a, x, sizeof a); std::memcpy(b, x, sizeof b); kern::add_scaled(a, y, 0.3f, odd); kern::add_scaled_plain(b, y, 0.3f, odd); same(a, b, sizeof a);
        kern::sum_scaled(a, x, y, 0.42f, odd); kern::sum_scaled_plain(b, x, y, 0.42f, odd); same(a, b, size_t(odd) * 4);
        for (int k = 0; k < 64; ++k) a[k] = b[k] = x[k] * 1.5f;
        kern::clip(a, odd); kern::clip_plain(b, odd); same(a, b, sizeof a);
        const float p = kern::peak(x, odd), q = kern::peak_plain(x, odd); same(&p, &q, 4);
        int32_t ia[128], ib[128];
        for (int k = 0; k < 64; ++k) y[k] = k % 9 == 0 ? (k & 1 ? 1.0f : -1.0f) * (1.0f + std::fabs(y[k])) : k == 5 ? std::nanf("") : k == 6 ? 1.0f : k == 7 ? -1.0f : y[k];
        kern::stereo32(y, ia, odd); kern::stereo32_plain(y, ib, odd); same(ia, ib, size_t(odd) * 8);
    }
    CHECK(bad == 0, "kern: the vector loops give the plain ones' bits (%ld of %ld runs differ)", bad, runs);
    CHECK(worst < 1e-6, "kern: table reading and gain are right (worst %.3g)", worst);
    int32_t s[6];
    const float e[3] = {1.0f, -1.0f, 0.5f};
    kern::stereo32(e, s, 3);
    CHECK(s[0] == INT32_MAX && s[1] == INT32_MAX && s[2] == INT32_MIN && s[3] == INT32_MIN && s[4] == 1073741824 && s[5] == s[4], "kern: full scale and half of it as 32 bits");
}

// The compressor in runs against the compressor sample by sample: the same output to the last digits of a float, silent parts and the idle state included.
static void compressor_block_tests() {
    namespace dsp = ember::pocket::dsp;
    for (int sr : {32000, 44100, 48000, 96000}) {
        dsp::Compressor p, q;
        p.init(float(sr)); q.init(float(sr));
        unsigned s = 1;
        auto next = [&s]() { s = s * 1664525u + 1013904223u; return s >> 8; };
        double worst = 0, ph = 0, top = 0;
        long n = 0, idle = 0, differ = 0;
        for (int b = 0; b < 4000; ++b) {
            float x[700];
            const int k = 1 + int(next() % 700);
            const double am = (b / 200) % 5 == 4 ? 0.0 : 0.05 * ((b / 200) % 5 + 1) * (b % 7 ? 1 : 3);
            for (int i = 0; i < k; ++i) { ph += 0.0137; x[i] = am == 0.0 ? 0.0f : float(am * std::sin(ph * 6.28) + am * 0.3 * std::sin(ph * 41)); }
            if (am == 0.0 && b % 200 == 190) x[int(next() % unsigned(k))] = 0.3f;      // one sample in the middle of the silence, when the compressor has come to rest
            float y[700];
            std::memcpy(y, x, sizeof(float) * size_t(k));
            q.process_block(y, k);
            for (int i = 0; i < k; ++i) { const float r = p.process(x[i]); worst = std::max(worst, std::fabs(double(r) - y[i])); top = std::max(top, std::fabs(double(r))); }
            n += k;
            if (p.idle()) ++idle;
            if (p.idle() != q.idle()) ++differ;
        }
        CHECK(top > 0.3 && worst < 1e-6, "compressor: in runs as sample by sample at %d Hz (largest difference %.3g of %.3g in %ld samples)", sr, worst, top, n);
        CHECK(idle > 50 && differ == 0, "compressor: it falls idle at the same blocks at %d Hz (%ld idle, %ld differ)", sr, idle, differ);
    }
    double rel = 0;
    for (double y = 0; y > -60; y -= 0.00137) rel = std::max(rel, std::fabs(dsp::exp_neg(y) / std::exp(y) - 1));
    CHECK(rel < 1e-12, "compressor: its exponential is right (relative error %.3g)", rel);
}

// The loudness choice of the settings screen: the user's gain is a plain factor on the master gain (volume 7 is 1.0 and leaves the sound as it was).
static void user_gain_test() {
    auto peak_with = [](float g) {
        AudioScheduler a(48000);
        a.set_master_stage(false);
        a.user_gain.store(g);
        const int32_t rec[5] = {0, 440, 440, 200, 15};
        a.queue(rec, 1, 99, 1);
        float pk = 0.0f;
        for (int blk = 0; blk < 40; ++blk) {
            std::vector<float> x(512, 0.0f);
            a.note_callback(512, int64_t(blk) * 10000000);
            a.render(x.data(), 512);
            for (float v : x) pk = std::max(pk, std::fabs(v));
        }
        return pk;
    };
    const float full = peak_with(1.0f), half = peak_with(0.5f), none = peak_with(0.0f);
    CHECK(full > 0.01f, "user gain: the test note is not silent (%g)", double(full));
    CHECK(std::fabs(half - full * 0.5f) < full * 0.02f, "user gain: half is half (%g of %g)", double(half), double(full));
    CHECK(none == 0.0f, "user gain: volume 0 is silent (%g)", double(none));
}

// Soft tones, voice(wave + 8, vol): no edge anywhere, a pool of their own that never cuts a note and is never stolen from, gone with a mute and a new game.
static float max_jump(const std::vector<float>& x) { float j = 0.0f; for (size_t i = 1; i < x.size(); ++i) j = std::max(j, std::fabs(x[i] - x[i - 1])); return j; }
static std::vector<float> soft_play(AudioScheduler& a, const std::vector<int32_t>& rec, int samples, int64_t frame = 1) {
    a.queue(rec.data(), int(rec.size() / 5), 99, frame);
    std::vector<float> out;
    for (int k = 0; k * 512 < samples; ++k) { std::vector<float> x(512, 0.0f); a.note_callback(512, int64_t(k) * 10000000); a.render(x.data(), 512); out.insert(out.end(), x.begin(), x.end()); }
    return out;
}
static void soft_tone_tests() {
    const int S = AudioScheduler::kSoft, sr = 48000;
    for (int wave = 0; wave < 5; ++wave) {
        // the first 8 ms and the last 8 ms of a second-long tone against its middle: a soft one is nearly nothing there, a hard one is at its full level in the first
        float part[2][3];
        for (int soft = 0; soft < 2; ++soft) {
            AudioScheduler a(sr); a.set_master_stage(false);
            const std::vector<float> x = soft_play(a, {wave | (soft ? S : 0), 300, 300, 1000, 15}, sr + 8192);
            size_t i0 = 0; while (i0 < x.size() && x[i0] == 0.0f) ++i0;
            auto pk = [&](size_t f, size_t n) { float p = 0.0f; for (size_t i = f; i < f + n && i < x.size(); ++i) p = std::max(p, std::fabs(x[i])); return p; };
            part[soft][0] = pk(i0, 384); part[soft][1] = pk(i0 + size_t(sr * 4 / 10) - 384, 768); part[soft][2] = pk(i0 + size_t(sr) - 384, 768);
        }
        CHECK(part[1][1] > 0.03f && part[1][0] < part[1][1] * 0.06f && part[1][2] < part[1][1] * 0.06f, "soft tone, wave %d: it begins and ends at nothing (%g, middle %g, %g)", wave, double(part[1][0]), double(part[1][1]), double(part[1][2]));
        CHECK(part[0][0] > part[0][1] * 0.3f, "soft tone, control: the same record without the flag begins at full level (%g of %g)", double(part[0][0]), double(part[0][1]));
    }
    {   // ten seconds are ten seconds; without the flag a note ends at two
        AudioScheduler a(sr), b(sr); a.set_master_stage(false); b.set_master_stage(false);
        const std::vector<float> x = soft_play(a, {2 | S, 200, 200, 99999, 15}, sr * 11), y = soft_play(b, {2, 200, 200, 99999, 15}, sr * 11);
        auto last = [](const std::vector<float>& v) { size_t i = v.size(); while (i > 0 && std::fabs(v[i - 1]) < 1e-5f) --i; return double(i) / 48000.0; };
        CHECK(last(x) > 9.9 && last(x) < 10.2 && last(y) < 2.1, "soft tone: ten seconds at most (%g), a note two (%g)", last(x), last(y));
    }
    {   // the pools: nine soft tones and eight notes at once: four soft ones sound, and all eight notes
        AudioScheduler a(sr); a.set_master_stage(false);
        std::vector<int32_t> rec;
        for (int k = 0; k < 9; ++k) rec.insert(rec.end(), {2 | S, 100 + k, 100 + k, 3000, 5});
        for (int k = 0; k < 8; ++k) rec.insert(rec.end(), {0, 500 + k, 500 + k, 1500, 5});
        soft_play(a, rec, 8192);
        int notes = 0, soft = 0; bool order = true;
        for (int v = 0; v < AudioScheduler::kMaxVoices; ++v) notes += a.voice_for_test(v).active && a.voice_for_test(v).f0 >= 500 ? 1 : 0;
        for (int v = 0; v < AudioScheduler::kMaxSoftVoices; ++v) { soft += a.soft_voice_for_test(v).active ? 1 : 0; order = order && a.soft_voice_for_test(v).f0 == 100 + v; }
        CHECK(notes == 8 && soft == 4 && order, "soft tone: its own pool of four, the first four sound and no note is cut (%d notes, %d soft)", notes, soft);
        // a ninth note takes a note's place, never a soft tone's
        soft_play(a, {0, 900, 900, 500, 5}, 2048, 2);
        soft = 0; for (int v = 0; v < AudioScheduler::kMaxSoftVoices; ++v) soft += a.soft_voice_for_test(v).active ? 1 : 0;
        CHECK(soft == 4, "soft tone: a ninth note steals none of them (%d)", soft);
        a.muted.store(true); { std::vector<float> x(512, 1.0f); a.render(x.data(), 512); float pk = 0; for (float v : x) pk = std::max(pk, std::fabs(v)); CHECK(pk == 0.0f, "soft tone: muted is silent (%g)", double(pk)); }
        a.muted.store(false); { std::vector<float> x(48000, 1.0f); a.render(x.data(), 48000); float pk = 0; for (float v : x) pk = std::max(pk, std::fabs(v)); CHECK(pk == 0.0f, "soft tone: and gone after the unmute (%g)", double(pk)); }
        soft_play(a, {4 | S, 300, 300, 3000, 15}, 8192, 3); a.clear_voices();
        { std::vector<float> x(4096, 1.0f); a.render(x.data(), 4096); float pk = 0; for (float v : x) pk = std::max(pk, std::fabs(v)); CHECK(pk == 0.0f, "soft tone: a new game begins without it (%g)", double(pk)); }
    }
    {   // beside music through the glue and the reverb it goes round both: the same samples with and without the music's effects
        auto with = [&](bool fx) {
            AudioScheduler a(sr); a.set_master_stage(false); StubHook h;
            const int32_t mixrow[16] = {3, 5, 8, 6, 6, 6, 6, 6, 4, 4, 0, 3, 100, 0, 0, 0};
            if (fx) { a.set_lane_hook(&h); a.set_clock_for_test([](void*) -> int64_t { return 0; }, nullptr); }
            const int32_t rec[5] = {2 | S, 200, 260, 900, 9};
            a.queue(rec, 1, 99, 1, 0, nullptr, fx ? mixrow : nullptr);
            std::vector<float> x(48000, 0.0f); a.render(x.data(), 48000); return x;
        };
        const std::vector<float> x = with(false), y = with(true); long d = 0; float pk = 0; for (size_t i = 0; i < x.size(); ++i) { if (std::fabs(x[i] - y[i]) > 1e-7f) ++d; pk = std::max(pk, std::fabs(x[i])); }
        CHECK(d == 0 && pk > 0.02f, "soft tone: the music's effects do not touch it (%ld samples differ, peak %g)", d, double(pk));
    }
    {   // two gusts of noise one after the other are not the same noise
        AudioScheduler a(sr); a.set_master_stage(false);
        const std::vector<float> x = soft_play(a, {4 | S, 300, 300, 200, 15}, sr / 2, 1), y = soft_play(a, {4 | S, 300, 300, 200, 15}, sr / 2, 40);
        size_t i = 0, j = 0; while (i < x.size() && x[i] == 0.0f) ++i; while (j < y.size() && y[j] == 0.0f) ++j;
        double e = 0, s = 0; for (size_t k = 0; k < 8000 && i + k < x.size() && j + k < y.size(); ++k) { e += double(x[i + k] - y[j + k]) * double(x[i + k] - y[j + k]); s += double(x[i + k]) * double(x[i + k]); }
        CHECK(s > 0 && e > s * 0.5, "soft tone: the second gust is another noise (%g of %g)", e, s);
    }
    CHECK(max_jump({0.0f, 0.5f}) == 0.5f, "soft tone: the measure of a jump works");
}

// The game's thread does not wait for a block in work, and nothing it says meanwhile is lost or comes in another order.
static void inbox_tests() {
    const int32_t rec[5] = {0, 440, 440, 20, 5};
    {   // a block that is held up in the middle of its work until queue() has come back: with one lock for both it never would
        struct Gate { std::atomic<bool> inside{false}, queued{false}, in_vain{false}; } g;
        StubHook h;
        AudioScheduler a(48000);
        a.set_lane_hook(&h);
        a.set_clock_for_test([](void* u) -> int64_t {
            auto& gt = *static_cast<Gate*>(u);
            if (gt.inside.exchange(true)) return 0;
            for (int i = 0; i < 10000 && !gt.queued.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!gt.queued.load()) gt.in_vain.store(true);
            return 0;
        }, &g);
        std::vector<float> buf(512);
        std::thread sound([&] { a.render(buf.data(), 512); });
        while (!g.inside.load()) std::this_thread::yield();
        for (int f = 1; f <= 3; ++f) a.queue(rec, 1, 0, f);
        g.queued.store(true);
        sound.join();
        CHECK(!g.in_vain.load() && a.posted() == 3, "queue() waited for the block in work (%lld ticks left their notes)", (long long)a.posted());
        // they were taken in at the end of that block, as if they had been queued after it: at the places a scheduler of its own gives them
        AudioScheduler b(48000);
        b.render(buf.data(), 512);
        for (int f = 1; f <= 3; ++f) b.queue(rec, 1, 0, f);
        CHECK(a.last_target_for_test() == b.last_target_for_test() && a.last_target_for_test() > 0, "a note that was left starts at %lld, want %lld", (long long)a.last_target_for_test(), (long long)b.last_target_for_test());
    }
    for (bool even : {true, false}) {   // two threads at full speed: every tick's note sounds once
        AudioScheduler a(48000);
        a.even = even;
        a.set_master_stage(false);
        std::atomic<bool> done{false};
        std::thread sound([&] { std::vector<float> buf(128); while (!done.load()) a.render(buf.data(), 128); });
        const int total = 20000;
        for (int f = 1; f <= total; ++f) {
            a.queue(rec, 1, 0, f);
            while (f % 64 == 0 && a.begun_for_test() + 64 < uint64_t(f)) std::this_thread::yield();
        }
        done.store(true);
        sound.join();
        std::vector<float> buf(512);
        for (int i = 0; i < 40; ++i) a.render(buf.data(), 512);
        CHECK(a.begun_for_test() == uint64_t(total) && a.dropped() == 0, "two threads: %llu of %d notes began, %d dropped (%lld left in the inbox on the way)", (unsigned long long)a.begun_for_test(), total, a.dropped(), (long long)a.posted());
        std::printf("  two threads, even=%d: %lld of %d ticks found a block in work\n", int(even), (long long)a.posted(), total);
    }
}

int main() {
    user_gain_test();
    inbox_tests();
    soft_tone_tests();
    const int lit[3][5] = {{44100, 735, 529, 1500, 4410}, {48000, 800, 576, 1632, 4800}, {32000, 534, 384, 1088, 3200}};
    for (const auto& L : lit) {
        AudioScheduler a(L[0]);
        CHECK(a.tick_offset(1) == L[1] && a.base_lead() == L[2] && a.max_burst() == L[3] && a.reanchor_ahead() == L[4] && a.tick_offset(60) == L[0], "constants at %d: %lld %d %d %d", L[0], (long long)a.tick_offset(1), a.base_lead(), a.max_burst(), a.reanchor_ahead());
    }
    for (int sr : {32000, 44100, 48000, 96000}) {
        bool ok = true;
        for (int64_t k = -1000; k <= 200000 && ok; ++k) {
            const int64_t num = k * sr; int64_t want = num / 60; if (num % 60 > 0) ++want;
            if (AudioScheduler::tick_offset(k, sr) != want) { ok = false; std::printf("  tick_offset(%lld, %d) = %lld want %lld\n", (long long)k, sr, (long long)AudioScheduler::tick_offset(k, sr), (long long)want); }
        }
        CHECK(ok, "tick_offset exact at %d", sr);
    }
    alsa_hw_tests();
    wrap_phase_tests();
    voice_block_tests();
    kern_tests();
    compressor_block_tests();
    for (int sr : {44100, 48000, 32000}) timing_tests(sr);
    // web-parity synth: unit tests, then the A/B against the web engine (plan_NATIVE_AUDIO_PARITY.md)
    for (int sr : {44100, 48000, 32000}) g_fail += audiodsp::run_dsp_tests(sr);
    g_fail += audioparity::run_parity_tests_all();
    for (int sr : {44100, 48000, 32000}) g_fail += slidetest::run_slide_tests(sr);
    for (int sr : {44100, 48000, 32000}) g_fail += mixfix::run_mix_fix_tests(sr);

    std::printf(g_fail ? "pocket_audio_test: %d FAILED\n" : "pocket_audio_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
