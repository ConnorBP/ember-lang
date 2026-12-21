// SDL-free test of the native tick-timed audio scheduler (console/native/pocket_audio.hpp).
// A simulated 60 Hz main loop (jitter, occasional catch-up ticks) queues short notes while
// simulated devices pull blocks; onsets in the output must be exactly 735*N samples apart.
#include "pocket_audio.hpp"

#include <algorithm>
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
    int group_period;   // samples of audio time between groups
};

struct Event { double t_us; int kind; int64_t frame; };   // kind 0 = render block, 1 = queue frame

struct Sim {
    AudioScheduler sch;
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
static void run(Sim& s, const Device& d, int frames, int note_every, bool catchup, int warm_ms = 400) {
    std::vector<Event> ev;
    const double us_per_sample = 1e6 / AudioScheduler::kSampleRate;
    const double total_us = warm_ms * 1000.0 + frames * (1e6 / 60.0) + 200000.0;
    const double group_us = d.group_period * us_per_sample;
    for (double g = 0; g < total_us; g += group_us)
        for (int k = 0; k < d.per_group; ++k) ev.push_back({g + k * 100.0, 0, 0});
    uint32_t rng = 12345;
    auto rnd = [&]() { rng = rng * 1664525u + 1013904223u; return (rng >> 8) & 0xffff; };
    for (int f = 0; f < frames; ++f) {
        double t = warm_ms * 1000.0 + f * (1e6 / 60.0) + (rnd() % 2500);   // up to 2.5 ms jitter
        if (catchup && f % 37 == 20) {  // stall 12 ms: this frame and the next arrive together
            ev.push_back({t + 12000.0, 1, f});
            ev.push_back({t + 12000.0 + 5.0, 1, f + 1});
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

    // 4) Stall longer than the lead (t < now) re-anchors; a start > 100 ms ahead re-anchors.
    {
        Sim s;
        s.sch.set_buffer_samples(512);
        for (int i = 0; i < 40; ++i) { s.render_block(512, i * 11610.0); }
        s.queue_note(10);
        for (int i = 0; i < 40; ++i) s.render_block(512, 1e6 + i);       // 464 ms stall
        const int64_t now_a = s.sch.position();
        s.queue_note(11);                                                // t < now
        for (int i = 0; i < 20; ++i) s.render_block(512, 2e6 + i);
        const int64_t now_b = s.sch.position();
        s.queue_note(11 + 30);                                           // 500 ms ahead: re-anchor
        for (int i = 0; i < 20; ++i) s.render_block(512, 3e6 + i);
        CHECK(s.onsets.size() == 3, "stall: %zu onsets", s.onsets.size());
        if (s.onsets.size() == 3) {
            const int lead = s.sch.lead_samples();
            CHECK(s.onsets[1] - 1 == now_a + lead, "stall re-anchors to now+lead");
            CHECK(s.onsets[2] - 1 == now_b + lead, "far-ahead start re-anchors to now+lead (%lld vs %lld)",
                  (long long)(s.onsets[2] - 1), (long long)(now_b + lead));
        }
    }

    // 5) clear_voices and mute drop pending notes (and the anchor).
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

    // 7) Voice stealing at the start sample: 9 simultaneous voices -> the oldest music voice goes.
    {
        Sim s;
        int32_t rec[5 * 9];
        for (int i = 0; i < 9; ++i) { rec[i * 5] = 0; rec[i * 5 + 1] = 400 + 100 * i; rec[i * 5 + 2] = rec[i * 5 + 1]; rec[i * 5 + 3] = 100; rec[i * 5 + 4] = 8; }
        s.sch.queue(rec, 9, 4, 0);   // records 4..8 are music
        for (int i = 0; i < 10; ++i) s.render_block(512, i);   // must not crash; all start together
        CHECK(!s.onsets.empty(), "voices played");
    }

    std::printf(g_fail ? "pocket_audio_test: %d FAILED\n" : "pocket_audio_test: ok\n", g_fail);
    return g_fail ? 1 : 0;
}
