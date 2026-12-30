// mix_fix_test.hpp - tests of the repairs of the music mix in the native scheduler (docs/audit, H3 H4 H6 H7 M6 M7 M8 and the mute):
// the safety cut's crossfade, a new game without the last one's state, the glue that keeps running until its envelopes settled, the
// lead's fallback sound, the re-arm of the cut, the idle skip with the reverb on, and a mute that leaves no old notes.
// Header-only; included by pocket_audio_test.cpp (which has CHECK). Every test fails on the code before the repair.
#pragma once
#include "pocket_audio.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <chrono>
#include <thread>
#include <atomic>

namespace mixfix {

using ember::pocket::AudioScheduler;

// every call of the clock moves it by `step`, so every filter call looks that slow
struct Clock { int64_t t = 0, step = 0; };
inline int64_t now(void* u) { auto* c = static_cast<Clock*>(u); c->t += c->step; return c->t; }

// A hook whose parts are easy to read in the samples: the lane halves its input, the reverb returns a constant while it is asked, the
// glue multiplies by (1 - 0.5 * env) where env is a kick envelope (a counter change sets it to 1; it decays by `decay` per sample).
struct Hook : ember::pocket::LaneHook {
    bool lanes_ok = true;
    float rev_const = 0.0f, glue_gain = 1.0f;
    double env = 0.0, decay = 0.9996;
    uint32_t seen_trig = 0;
    int resets = 0, glue_resets = 0, lane_calls = 0, rev_calls = 0, glue_calls = 0, starts = 0;
    bool available(int, int) const override { return lanes_ok; }
    void start(int, const int32_t*, double, bool) override { ++starts; }
    void process(int, float* b, int n) override { ++lane_calls; for (int i = 0; i < n; ++i) b[i] *= 0.5f; }
    bool reverb_available() const override { return true; }
    bool glue_available() const override { return true; }
    void reverb_process(const float*, float* out, int n, int, int) override { ++rev_calls; for (int i = 0; i < n; ++i) out[i] = rev_const; }
    void glue_process(float* b, int n, int, int, int duck, int, uint32_t trig) override {
        ++glue_calls;
        if (trig != seen_trig) { seen_trig = trig; if (trig > 0 && duck > 0) env = 1.0; }   // as bus_glue.ember: a change to 0 is learned, it is no hit
        for (int i = 0; i < n; ++i) { b[i] *= float(glue_gain * (1.0 - 0.5 * env)); env *= decay; }
    }
    void reset() override { ++resets; env = 0.0; seen_trig = 0; }
    void glue_reset() override { ++glue_resets; env = 0.0; seen_trig = 0; }
};

constexpr int kLaneBit = 1 << 22;

// one record: wave, f0, f1, ms, vol; `flags` are field 0 bits above the wave
inline void rec(std::vector<int32_t>& v, int wave, int flags, int f, int ms, int vol) {
    v.push_back(wave | flags); v.push_back(f); v.push_back(f); v.push_back(ms); v.push_back(vol);
}

inline int run_mix_fix_tests(int sr) {
    int fails = 0;
    auto check = [&](bool ok, const char* what, double a = 0, double b = 0) {
        if (!ok) { ++fails; std::printf("FAIL mix_fix@%d: %s (%g %g)\n", sr, what, a, b); }
    };
    const int32_t filt[24] = {1, 1000, 0, 0, 1, 0, 0, 0, 1, 1000, 0, 0, 1, 0, 0, 0, 1, 1000, 0, 0, 1, 0, 0, 0};
    // mix row: reverb size, damp, return 15, sends 15 on lead/bass/arp/pad/snare, glue preset 0 / mix 0, duck 15, release 100 ms, kick counter
    auto mixrow = [](int rev, int glue, int duck, uint32_t trig, int32_t* m) {
        std::memset(m, 0, 16 * sizeof(int32_t));
        m[0] = rev ? 8 : -1; m[1] = 8; m[2] = rev ? 15 : 0;
        for (int k = 3; k <= 7; ++k) m[k] = rev ? 15 : 0;
        m[8] = glue ? 2 : 0; m[9] = glue ? 10 : 0; m[11] = duck; m[12] = 100; m[13] = int32_t(trig);
    };
    auto render = [&](AudioScheduler& s, int n, std::vector<float>& out) {
        std::vector<float> b(size_t(n), 0.0f);
        s.note_callback(n, 0);
        s.render(b.data(), n);
        out.insert(out.end(), b.begin(), b.end());
    };

    // H3: the chunk in which the safety cut fades lets the lane voices drop to 0 for the rest of the chunk. After the repair the lane's
    // voice goes on dry: from the sample where the fade is over the output is what a scheduler with no filter plays.
    {
        Hook h; Clock c; c.step = 100000000;
        AudioScheduler s(sr), ref(sr);
        for (AudioScheduler* x : {&s, &ref}) { x->set_master_stage(false); x->even = false; }
        s.set_lane_hook(&h, 3, 0.6, 1); s.set_clock_for_test(now, &c);
        std::vector<int32_t> n; rec(n, 0, kLaneBit, 220, 1500, 15);
        s.queue(n.data(), 1, 0, 1, 0, filt); ref.queue(n.data(), 1, 0, 1, 0, nullptr);
        std::vector<float> a, r;
        render(s, 512, a); render(ref, 512, r);                       // the cut trips at the end of this block
        check(s.filters_cut(), "the cut did not trip");
        a.clear(); r.clear();
        render(s, 512, a); render(ref, 512, r);                       // the fade chunk
        double worst = 0, rms = 0;
        for (int i = 256; i < 512; ++i) { worst = std::max(worst, double(std::fabs(a[size_t(i)] - r[size_t(i)]))); rms += double(r[size_t(i)]) * r[size_t(i)]; }
        check(rms > 1e-3, "H3: the reference note is silent", rms);
        check(worst == 0.0, "H3: after the fade of its chunk the lane does not play dry", worst);
    }
    // H4: the reverb tail and the glue give way over the same fade, not with a step; the glue is not marked as ringing after the cut
    {
        Hook h; Clock c; c.step = 100000000; h.rev_const = 0.3f; h.decay = 1.0;
        AudioScheduler s(sr), ref(sr);
        for (AudioScheduler* x : {&s, &ref}) { x->set_master_stage(false); x->even = false; }
        s.set_lane_hook(&h, 3, 0.6, 1); s.set_clock_for_test(now, &c);
        int32_t m[16]; mixrow(1, 0, 0, 0, m);
        std::vector<int32_t> n; rec(n, 0, 2 << 5, 220, 1500, 15);   // a music bass note with a send
        s.queue(n.data(), 1, 0, 1, 0, nullptr, m); ref.queue(n.data(), 1, 0, 1, 0, nullptr, nullptr);
        std::vector<float> a, r;
        render(s, 512, a); render(ref, 512, r);
        check(s.filters_cut(), "H4: the cut did not trip");
        a.clear(); r.clear();
        render(s, 512, a); render(ref, 512, r);
        const float want = 0.3f * 0.7f * 0.6f;   // the return of the reverb at the master gain
        auto rv = [&](int i) { return double(a[size_t(i)] - r[size_t(i)]); };
        check(rv(0) > 0.9 * double(want), "H4: the reverb does not start the fade at its level", rv(0), want);
        check(std::fabs(rv(128) - 0.5 * double(want)) < 0.06 * double(want), "H4: the reverb does not fade linearly", rv(128), 0.5 * double(want));
        double after = 0; for (int i = 256; i < 512; ++i) after = std::max(after, std::fabs(rv(i)));
        check(after == 0.0, "H4: the reverb is still there after the fade", after);
    }
    {
        Hook h; Clock c; c.step = 100000000; h.decay = 1.0;
        AudioScheduler s(sr), ref(sr);
        for (AudioScheduler* x : {&s, &ref}) { x->set_master_stage(false); x->even = false; }
        s.set_lane_hook(&h, 3, 0.6, 1); s.set_clock_for_test(now, &c);
        int32_t m[16]; mixrow(0, 1, 15, 1, m);        // glue on, ducking on, a kick already counted: env = 1, the glue halves the sum
        std::vector<int32_t> n; rec(n, 0, 5 << 5, 220, 1500, 15);   // (a kick lane record: the counter of its row is a kick)
        s.queue(n.data(), 1, 0, 1, 0, nullptr, m); ref.queue(n.data(), 1, 0, 1, 0, nullptr, nullptr);
        std::vector<float> a, r;
        render(s, 512, a); render(ref, 512, r);
        check(s.filters_cut(), "H4: glue: the cut did not trip");
        a.clear(); r.clear();
        render(s, 512, a); render(ref, 512, r);
        double q0 = double(a[100]) / double(r[100]);
        double q1 = double(a[200]) / double(r[200]);
        check(r[100] != 0.0f && r[200] != 0.0f, "H4: glue: the reference sample is 0");
        check(q0 > 0.5 && q0 < 0.9 && q1 > q0, "H4: the glued sum does not give way to the dry one over the fade", q0, q1);
        double after = 0; for (int i = 256; i < 512; ++i) after = std::max(after, double(std::fabs(a[size_t(i)] - r[size_t(i)])));
        check(after == 0.0, "H4: the glue still acts after the fade", after);
        render(s, 512, a);                                            // the first chunk after the fade
        check(!s.glue_ringing_for_test(), "H4: the glue is marked as ringing after the cut");
    }
    // H6: a new game: the hook is reset, the master compressor's 6 ms pre-delay is empty (the last game's samples do not come out)
    {
        Hook h;
        AudioScheduler s(sr);
        s.set_lane_hook(&h); s.even = false;
        std::vector<int32_t> n; rec(n, 0, 0, 220, 1500, 15);
        s.queue(n.data(), 1, 0, 1, 0, nullptr);
        std::vector<float> a;
        render(s, 1024, a);
        s.clear_voices();
        check(h.resets == 1, "H6: clear_voices does not reset the filters", h.resets);
        a.clear(); render(s, 512, a);
        double loud = 0; for (float v : a) loud = std::max(loud, double(std::fabs(v)));
        check(loud == 0.0, "H6: the last game's samples come out of the compressor's delay", loud);
    }
    // H6: and the first note of the new game sounds as after a long silence, bit for bit: a compressor set back to its very beginning would fade
    // the first third of a second in (its gain needs about 16,000 samples to settle). The same after a mute.
    for (int way = 0; way < 2; ++way) {
        AudioScheduler s(sr), ref(sr), young(sr);
        for (AudioScheduler* x : {&s, &ref, &young}) x->even = false;
        std::vector<int32_t> n; rec(n, 0, 0, 220, 1500, 15);
        std::vector<float> a, r, y;
        s.queue(n.data(), 1, 0, 1, 0, nullptr);
        render(s, 65536, a); render(ref, 65536, r);                   // a loud game here, silence there
        if (way == 0) { s.clear_voices(); ref.clear_voices(); }
        else for (AudioScheduler* x : {&s, &ref}) { std::vector<float> m; x->muted = true; render(*x, 512, m); x->muted = false; }
        a.clear(); r.clear();
        for (AudioScheduler* x : {&s, &ref, &young}) x->queue(n.data(), 1, 0, 3, 0, nullptr);
        render(s, 8192, a); render(ref, 8192, r); render(young, 8192, y);
        double worst = 0, pa = 0, py = 0;
        for (int i = 0; i < 8192; ++i) { worst = std::max(worst, double(std::fabs(a[size_t(i)] - r[size_t(i)]))); pa = std::max(pa, double(std::fabs(a[size_t(i)]))); }
        for (int i = 0; i < 1024; ++i) py = std::max(py, double(std::fabs(y[size_t(i)])));
        double pa0 = 0; for (int i = 0; i < 1024; ++i) pa0 = std::max(pa0, double(std::fabs(a[size_t(i)])));
        check(pa > 0.05, "H6: the new game's first note is silent", pa);
        check(worst == 0.0, "H6: the first note after a change of game differs from one after a long silence", worst);
        check(pa0 > 1.5 * py, "H6 control: a compressor at its beginning does not fade in", pa0 / py);
    }
    // H7: after the music has stopped the glue runs until its envelopes have settled (the stub's kick envelope decays by 0.9996 per sample)
    {
        Hook h; h.decay = 0.9996;
        AudioScheduler s(sr); s.set_lane_hook(&h); s.even = false; s.set_master_stage(false);
        int32_t m[16]; mixrow(0, 1, 15, 1, m);
        std::vector<int32_t> n; rec(n, 0, 5 << 5, 220, 50, 15);
        s.queue(n.data(), 1, 0, 1, 0, nullptr, m);
        std::vector<float> a;
        const int blocks = int(0.30 * sr / 512);
        for (int b = 0; b < blocks; ++b) render(s, 512, a);
        check(h.env < 0.03, "H7: the duck envelope is frozen while the music is silent", h.env, 0.03);
        for (int b = 0; b < int(2.0 * sr / 512); ++b) render(s, 512, a);
        const int calls = h.glue_calls;
        for (int b = 0; b < 8; ++b) render(s, 512, a);
        check(h.glue_calls == calls && !s.glue_ringing_for_test(), "H7: the glue runs for ever in silence", h.glue_calls, calls);
    }
    // H9 (native): the kick counter follows the console's, 0 included: a tune that ends at counter 1 and a next one whose first kick is 1 again
    {
        Hook h; h.decay = 0.9999;
        AudioScheduler s(sr); s.set_lane_hook(&h); s.even = false; s.set_master_stage(false);
        std::vector<int32_t> n; rec(n, 0, 2 << 5, 220, 2000, 15);
        std::vector<int32_t> kk; rec(kk, 0, 5 << 5, 220, 20, 1);   // a kick record
        int32_t m[16]; mixrow(0, 1, 15, 0, m);
        s.queue(n.data(), 1, 0, 1, 0, nullptr, m);
        std::vector<float> a;
        mixrow(0, 1, 15, 1, m); s.queue(kk.data(), 1, 0, 2, 0, nullptr, m); render(s, 512, a);   // the first tune's kick
        h.env = 0.0;
        mixrow(0, 1, 15, 0, m); s.queue(nullptr, 0, 0, 3, 0, nullptr, m); render(s, 512, a);   // the tune stops: counter 0
        mixrow(0, 1, 15, 1, m); s.queue(kk.data(), 1, 0, 4, 0, nullptr, m); render(s, 512, a);   // the next tune's first kick
        check(h.env > 0.5, "H9: the next tune's first kick (counter 1 again) does not duck", h.env);
    }
    // H9 (native), the other way: a section without ducking (the console sends counter 0 then) and one with ducking again: the old
    // counter comes back, and without a kick in that tick it is not a hit
    {
        Hook h; h.decay = 0.9999;
        AudioScheduler s(sr); s.set_lane_hook(&h); s.even = false; s.set_master_stage(false);
        std::vector<int32_t> n; rec(n, 0, 2 << 5, 220, 2000, 15);
        std::vector<int32_t> kk; rec(kk, 0, 5 << 5, 220, 20, 1);
        int32_t m[16]; mixrow(0, 1, 15, 2, m);                     // glue on, ducking on, two kicks so far
        s.queue(n.data(), 1, 0, 1, 0, nullptr, m);
        std::vector<float> a;
        render(s, 512, a);
        mixrow(0, 1, 15, 3, m); s.queue(kk.data(), 1, 0, 2, 0, nullptr, m); render(s, 512, a);   // the third kick
        check(h.env > 0.5, "H9: the kick did not duck", h.env);
        mixrow(0, 1, 0, 0, m); s.queue(nullptr, 0, 0, 3, 0, nullptr, m); render(s, 512, a);    // a section without ducking: the console sends counter 0
        h.env = 0.0;
        mixrow(0, 1, 15, 3, m); s.queue(nullptr, 0, 0, 4, 0, nullptr, m); render(s, 512, a);   // ducking comes back, the counter is 3 again, no kick in this tick
        check(h.env == 0.0, "H9: the counter that comes back with the ducking is taken for a kick", h.env);
        // a step from one counter above 0 to the next is a kick also when its record was not queued (the game muted the drum lane)
        mixrow(0, 1, 15, 4, m); s.queue(nullptr, 0, 0, 5, 0, nullptr, m); render(s, 512, a);
        check(h.env > 0.5, "H9: a counter step with a muted drum lane does not duck", h.env);
        // a tune with one kick so far (counter 1) and the next tune, started in the very tick of its first kick: the counter is 1
        // again and never showed its 0, but the tick holds a kick record
        Hook h2; h2.decay = 0.999;
        AudioScheduler s2(sr); s2.set_lane_hook(&h2); s2.even = false; s2.set_master_stage(false);
        mixrow(0, 0, 15, 1, m); s2.queue(kk.data(), 1, 0, 1, 0, nullptr, m);
        for (int b = 0; b < int(0.5 * sr / 512); ++b) render(s2, 512, a);
        h2.env = 0.0;
        s2.queue(kk.data(), 1, 0, 2, 0, nullptr, m); render(s2, 512, a);                         // the next tune's first kick: counter 1 again
        check(h2.env > 0.5, "H9: the first kick of a tune that starts in the tick of its kick, with the old tune's counter, does not duck", h2.env);
    }
    // The next tune in the same game: its counter starts at 0 again and its first note is no kick. Nothing ducks (the 0 is no hit).
    {
        Hook h; h.decay = 0.999;
        AudioScheduler s(sr); s.set_lane_hook(&h); s.even = false; s.set_master_stage(false);
        std::vector<int32_t> n; rec(n, 0, 2 << 5, 220, 2000, 15);
        std::vector<int32_t> kk; rec(kk, 0, 5 << 5, 220, 20, 1);
        int32_t m[16]; mixrow(0, 0, 15, 5, m);
        s.queue(kk.data(), 1, 0, 1, 0, nullptr, m);
        std::vector<float> a;
        for (int b = 0; b < int(1.0 * sr / 512); ++b) render(s, 512, a);                       // the first tune, its fifth kick long over
        mixrow(0, 0, 15, 0, m); s.queue(n.data(), 1, 0, 2, 0, nullptr, m); render(s, 512, a);   // the next tune's first note, counter 0
        check(h.env < 0.01, "tune change: the next tune's first note is ducked though no kick sounded", h.env);
        mixrow(0, 0, 15, 1, m); s.queue(kk.data(), 1, 0, 3, 0, nullptr, m); render(s, 512, a);
        check(h.env > 0.5, "tune change: the next tune's first kick does not duck", h.env);
    }
    // A tune that ends at counter 1 with its mix going off (nothing runs the glue then), a pause, and a next tune whose first tick has
    // a kick (counter 1 again): the kick ducks, and the duck the first tune was stopped in is not waiting for the second one.
    {
        Hook h; h.decay = 0.99999;
        AudioScheduler s(sr); s.set_lane_hook(&h); s.even = false; s.set_master_stage(false);
        std::vector<int32_t> n; rec(n, 0, 5 << 5, 220, 100, 15);
        int32_t m[16]; mixrow(0, 0, 15, 1, m);
        s.queue(n.data(), 1, 0, 1, 0, nullptr, m);
        std::vector<float> a; render(s, 512, a);
        check(h.env > 0.5, "pause: the first tune's kick did not duck", h.env);
        mixrow(0, 0, 0, 0, m); s.queue(nullptr, 0, 0, 2, 0, nullptr, m);                        // the tune stops: the mix goes off
        for (int b = 0; b < int(1.0 * sr / 512); ++b) render(s, 512, a);
        check(h.glue_resets == 1 && h.env == 0.0, "pause: the glue keeps the duck it was stopped in", h.env, h.glue_resets);
        std::vector<int32_t> n2; rec(n2, 0, 5 << 5, 220, 2000, 15);
        h.env = 0.0;
        mixrow(0, 0, 15, 1, m); s.queue(n2.data(), 1, 0, 3, 0, nullptr, m); render(s, 512, a);  // the next tune's first tick has a kick: counter 1, as the old tune's last
        check(h.env > 0.5, "pause: the next tune's first kick (counter 1 again) does not duck", h.env);
    }
    // The unmute in a running tune: the counter went on while muted, the glue was reset by the mute. No duck without a kick.
    {
        Hook h; h.decay = 0.9999;
        AudioScheduler s(sr); s.set_lane_hook(&h); s.even = false; s.set_master_stage(false);
        std::vector<int32_t> n; rec(n, 0, 2 << 5, 220, 300, 15);
        std::vector<int32_t> kk; rec(kk, 0, 5 << 5, 220, 20, 1);
        int32_t m[16]; mixrow(0, 0, 15, 7, m);
        s.queue(n.data(), 1, 0, 1, 0, nullptr, m);
        std::vector<float> a; render(s, 512, a);
        s.muted.store(true); render(s, 512, a);
        mixrow(0, 0, 15, 9, m); s.queue(nullptr, 0, 0, 2, 0, nullptr, m); render(s, 512, a);    // two kicks while muted
        s.muted.store(false);
        s.queue(n.data(), 1, 0, 3, 0, nullptr, m); render(s, 512, a);                            // the first note after the unmute, no kick
        check(h.glue_calls > 0 && h.env == 0.0, "unmute: the first note is ducked though no kick sounded", h.env);
        mixrow(0, 0, 15, 10, m); s.queue(kk.data(), 1, 0, 4, 0, nullptr, m); render(s, 512, a);
        check(h.env > 0.5, "unmute: the next kick does not duck", h.env);
    }
    // M6: a lead that cannot join its lane plays the tune's fallback sound (here a triangle, wave 2)
    {
        Hook h; h.lanes_ok = false;
        AudioScheduler s(sr); s.set_lane_hook(&h); s.even = false;
        std::vector<int32_t> n; rec(n, 3, kLaneBit | AudioScheduler::kHold | (3 << 24) | (6 << 27), 330, 400, 15);   // saw, held; fallback triangle at 6
        s.queue(n.data(), 1, 0, 1, 0, filt);
        std::vector<float> a; render(s, 256, a);
        int w = -1; for (int i = 0; i < 8; ++i) if (s.voice_for_test(i).active) w = s.voice_for_test(i).wave;
        check(w == 2, "M6: a lead with no lane does not play its fallback wave", w, 2);
    }
    // M7: under music that never pauses with reverb/glue on, the re-armed cut lifts and fades the shared effects back in (resets first);
    // an active filtered lane voice still holds the cut until the lane voice ends.
    {
        Hook h; Clock c; c.step = 100000000; h.rev_const = 0.8f; h.glue_gain = 0.5f;
        AudioScheduler s(sr); s.set_master_stage(false); s.even = false;
        s.set_lane_hook(&h, 3, 0.6, 1); s.set_clock_for_test(now, &c);
        int32_t m[16]; mixrow(1, 1, 0, 0, m);
        bool cut_at_7s = true, saw_cut = false;
        float max_lift_jump = 0.0f, prev_s = 0.0f;
        bool was_cut = false; int after_lift = -1;
        const int total = int(11.0 * sr / 512);
        for (int b = 0; b < total; ++b) {
            const double t = double(b) * 512.0 / sr;
            if (b % int(sr / 512) == 0) { std::vector<int32_t> n; rec(n, 2, 2 << 5, 220, 2000, 15); s.queue(n.data(), 1, 0, b, 0, nullptr, m); }
            if (t > 1.0) c.step = 1;
            std::vector<float> x; render(s, 512, x);
            const bool now_cut = s.filters_cut();
            if (now_cut) saw_cut = true;
            if (was_cut && !now_cut) after_lift = 0;
            if (after_lift >= 0 && after_lift < 1024) {
                for (float v : x) { max_lift_jump = std::max(max_lift_jump, std::fabs(v - prev_s)); prev_s = v; ++after_lift; }
            } else if (!x.empty()) {
                prev_s = x.back();
            }
            was_cut = now_cut;
            if (b == int(7.0 * sr / 512)) cut_at_7s = now_cut;
        }
        check(saw_cut && s.filter_trips() >= 1, "M7: the cut did not trip", s.filter_trips());
        check(!cut_at_7s, "M7: the cut did not lift under continuous music with reverb/glue on");
        check(h.resets >= 1, "M7: the filters are not reset before the cut lifts", h.resets);
        check(after_lift >= 256 && max_lift_jump < 0.05f, "M7: lifting under continuous music stepped instead of fading in", max_lift_jump, 0.05);
    }
    // M7b: an active filtered lane voice (extended by legato kSlide) still holds the cut until it ends
    {
        Hook h; Clock c; c.step = 100000000;
        AudioScheduler s(sr); s.set_master_stage(false); s.even = false;
        s.set_lane_hook(&h, 3, 0.6, 1); s.set_clock_for_test(now, &c);
        bool cut_at_7s = false, cut_end = true;
        const int total = int(12.0 * sr / 512);
        for (int b = 0; b < total; ++b) {
            const double t = double(b) * 512.0 / sr;
            if (b == 0) {
                std::vector<int32_t> n; rec(n, 0, kLaneBit | AudioScheduler::kHold | (2 << 5), 220, 2000, 15);
                s.queue(n.data(), 1, 0, b, 0, filt);
            } else if (t < 8.5 && b % int(sr / 512) == 0) {
                std::vector<int32_t> n; rec(n, 0, kLaneBit | AudioScheduler::kHold | AudioScheduler::kSlide | (2 << 5), 220, 2000, 15);
                s.queue(n.data(), 1, 0, b, 0, filt);
            }
            if (t > 1.0) c.step = 1;
            std::vector<float> x; render(s, 512, x);
            if (b == int(7.0 * sr / 512)) cut_at_7s = s.filters_cut();
        }
        cut_end = s.filters_cut();
        check(s.filter_trips() >= 1, "M7b: the cut did not trip", s.filter_trips());
        check(cut_at_7s, "M7b: the cut lifted under a sounding filtered lane voice");
        check(!cut_end, "M7b: the cut did not lift after the lane voice ended");
    }
    // M8: a reverb that is on but has nothing to say does not keep the compressor from skipping silence
    {
        Hook h;
        AudioScheduler s(sr); s.set_lane_hook(&h); s.even = false;
        int32_t m[16]; mixrow(1, 0, 0, 0, m);
        std::vector<int32_t> n; rec(n, 0, 2 << 5, 220, 100, 15);
        s.queue(n.data(), 1, 0, 1, 0, nullptr, m);
        std::vector<float> a;
        for (int b = 0; b < int(3.0 * sr / 512); ++b) render(s, 512, a);
        check(s.idle_skipped() > int64_t(sr), "M8: silence under an enabled reverb is not skipped", double(s.idle_skipped()), double(sr));
    }
    // mute: no old notes after the unmute, and a mix that comes while muted is kept
    {
        Hook h;
        AudioScheduler s(sr); s.set_lane_hook(&h); s.even = false;
        std::vector<int32_t> n; rec(n, 0, 0, 220, 1500, 15);
        s.queue(n.data(), 1, 0, 1, 0, nullptr);
        std::vector<float> a; render(s, 512, a);
        s.muted.store(true); render(s, 512, a);
        int32_t m[16]; mixrow(1, 0, 0, 0, m);
        std::vector<int32_t> n2; rec(n2, 0, 2 << 5, 220, 100, 15);
        s.queue(n2.data(), 1, 0, 2, 0, nullptr, m);                 // muted: the note is dropped, the mix is kept
        s.muted.store(false);
        a.clear(); render(s, 1024, a);
        double loud = 0; for (float v : a) loud = std::max(loud, double(std::fabs(v)));
        check(loud == 0.0, "mute: an old note sounds after the unmute", loud);
        s.queue(n2.data(), 1, 0, 3, 0, nullptr, nullptr);
        render(s, 512, a);
        check(h.rev_calls > 0, "mute: the mix that came while muted was thrown away", h.rev_calls);
    }
    // M9: the audio callback never waits for the main thread: a thread that holds the lock for 300 ms (the main thread descheduled in the
    // middle of a queue()) costs one silent block, not 300 ms; the old state is kept and the clock catches up
    {
        AudioScheduler s(sr); s.set_master_stage(false); s.even = false;
        std::vector<int32_t> n; rec(n, 0, 0, 220, 1500, 15);
        s.queue(n.data(), 1, 0, 1, 0, nullptr);
        std::vector<float> a; render(s, 512, a);
        const double before = double(std::fabs(a[300]));
        std::atomic<bool> held{false};
        std::thread t([&] { std::lock_guard<std::mutex> lk(s.mutex_for_test()); held = true; std::this_thread::sleep_for(std::chrono::milliseconds(300)); });
        while (!held) std::this_thread::yield();
        std::vector<float> b(512, 1.0f);
        const auto t0 = std::chrono::steady_clock::now();
        s.render(b.data(), 512);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        double loud = 0; for (float v : b) loud = std::max(loud, double(std::fabs(v)));
        t.join();
        check(ms < 50.0, "M9: the audio callback waited for the lock", ms, 50.0);
        check(loud == 0.0 && s.lock_misses() == 1, "M9: the skipped block is not silence or not counted", loud, double(s.lock_misses()));
        std::vector<float> c; render(s, 512, c);
        check(s.position() == 1536, "M9: the clock did not run on over the skipped block", double(s.position()), 1536);
        double loud2 = 0; for (float v : c) loud2 = std::max(loud2, double(std::fabs(v)));
        check(loud2 > 0.0 && before >= 0.0, "M9: the note that sounded before the skipped block is gone", loud2);
    }
    return fails;
}

}  // namespace mixfix
