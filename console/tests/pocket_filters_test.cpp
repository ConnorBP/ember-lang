// pocket_filters_test: the lane filters of the native console music (console/native/pocket_filters.hpp) under the real
// scheduler, with controls. docs/planning/plan_FILTER_LAB.md 6.1, plan_MUSIC_FILTERS.md.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "pocket_filters.hpp"

using ember::pocket::AudioScheduler;
using ember::pocket::EmberLaneFilters;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static const int kRate = 48000;

static void rec(std::vector<int32_t>& v, int w, int f0, int f1, int ms, int vol) {
    v.push_back(w); v.push_back(f0); v.push_back(f1); v.push_back(ms); v.push_back(vol);
}
static int32_t lane_w(int wave, int lane) { return wave | ((lane + 1) << 22); }
// the fallback sound of a filtered bass (field 0 bits 24-30): wave + 1, volume
static int32_t dry_bits(int wave, int vol) { return ((wave + 1) << 24) | (vol << 27); }
// settings row: type, cut, res, env, dec, drive, key, 0
static void row(int32_t* f, int lane, int type, int cut, int res, int env, int dec, int drive, int key) {
    int32_t* r = f + lane * 8;
    r[0] = type; r[1] = cut; r[2] = res; r[3] = env; r[4] = dec; r[5] = drive; r[6] = key; r[7] = 0;
}

struct Run {
    std::vector<float> out;
    double load = 0; bool cut = false; int64_t fns = 0;
    int lane_of_voice[8] = {};
};

// Renders `secs` seconds in 512-sample callbacks; at tick t (60 Hz) queues notes[t]. Fake clock when `slow_ns` > 0: each call
// of the clock advances by slow_ns, so every filter call looks that slow.
struct FakeClock { int64_t t = 0, step = 0; };
static int64_t fake_now(void* u) { auto* c = static_cast<FakeClock*>(u); c->t += c->step; return c->t; }

static Run render(const std::vector<std::vector<int32_t>>& ticks, const int32_t* filters, double secs, EmberLaneFilters* hook,
                  int max_lanes = 3, int64_t clock_step = 1) {
    AudioScheduler s(kRate);
    s.set_buffer_samples(512);
    FakeClock fc;
    fc.step = clock_step;
    if (hook) s.set_lane_hook(hook, max_lanes);
    if (hook) s.set_clock_for_test(fake_now, &fc);
    Run r;
    const int blocks = int(secs * kRate / 512.0);
    size_t ti = 0;
    float buf[512];
    for (int b = 0; b < blocks; ++b) {
        const double wall = double(b) * 512.0 / kRate;
        while (ti < ticks.size() && double(ti) / 60.0 <= wall) {
            const auto& t = ticks[ti];
            if (!t.empty()) s.queue(t.data(), int(t.size() / 5), 0, int64_t(ti), 0, filters);
            ++ti;
        }
        s.note_callback(512, int64_t(wall * 1e9));
        s.render(buf, 512);
        r.out.insert(r.out.end(), buf, buf + 512);
    }
    r.load = s.filter_load(); r.cut = s.filters_cut(); r.fns = s.filter_ns_total();
    for (int v = 0; v < 8; ++v) r.lane_of_voice[v] = s.voice_for_test(v).lane;
    return r;
}

static double rms(const std::vector<float>& v, size_t a, size_t b) {
    double s = 0; for (size_t i = a; i < b && i < v.size(); ++i) s += double(v[i]) * v[i];
    return std::sqrt(s / double(std::max<size_t>(1, std::min(b, v.size()) - a)));
}
static double hf(const std::vector<float>& v, size_t a, size_t b) {   // energy of the first difference: a crude high-frequency measure
    double s = 0; for (size_t i = a + 1; i < b && i < v.size(); ++i) { const double d = double(v[i]) - v[i - 1]; s += d * d; }
    return std::sqrt(s / double(std::max<size_t>(1, std::min(b, v.size()) - a)));
}
static size_t ndiff(const std::vector<float>& a, const std::vector<float>& b) {
    size_t n = 0; for (size_t i = 0; i < a.size() && i < b.size(); ++i) if (std::memcmp(&a[i], &b[i], 4) != 0) ++n;
    return n + (a.size() > b.size() ? a.size() - b.size() : b.size() - a.size());
}

int main() {
    EmberLaneFilters hook;
    std::string err;
    const int quality = std::getenv("FILTER_Q") ? std::atoi(std::getenv("FILTER_Q")) : 1;
    CHECK(hook.init(kRate, quality, err) && hook.wait_ready(), "init: %s", hook.errors().c_str());
    std::printf("  made 4 scripts x 3 lanes (build-time code) in %.3f ms (quality %d)\n", hook.init_ms(), quality);
    for (int t = 1; t <= 8; ++t) CHECK(hook.available(0, t) && hook.available(1, t) && hook.available(2, t), "type %d available", t);
    CHECK(!hook.available(0, 0) && !hook.available(0, 9) && !hook.available(3, 1), "types 0 and 9 and lane 3 are not available");

    // a bass line: a saw note every 12 ticks (200 ms, 220 ms long), lane 1 (bass) filtered with squelch
    std::vector<std::vector<int32_t>> plain(120), filt(120);
    for (int t = 0; t < 120; t += 12) {
        rec(plain[t], 3, 110, 110, 213, 10);
        rec(filt[t], int(lane_w(3, 1)), 110, 110, 213, 10);
    }
    int32_t f_squelch[24] = {}, f_flat[24] = {}, f_env[24] = {};
    row(f_squelch, 1, 8, 400, 11, 0, 200, 4, 0);
    row(f_flat, 1, 8, 400, 11, 0, 200, 4, 0);
    row(f_env, 1, 8, 200, 11, 15, 150, 4, 0);

    // 1. no lane bits, with the hook set: bit-identical to no hook (a tune without a filter sounds exactly as today)
    const Run d0 = render(plain, nullptr, 2.0, nullptr);
    const Run d1 = render(plain, f_squelch, 2.0, &hook);
    CHECK(ndiff(d0.out, d1.out) == 0, "plain stream with the hook set differs in %zu samples", ndiff(d0.out, d1.out));
    CHECK(d1.fns == 0, "the plain stream called the filter");
    // 2. lane bits but no hook: also today's sound (the records' extra bits are ignored)
    const Run d2 = render(filt, f_squelch, 2.0, nullptr);
    CHECK(ndiff(d0.out, d2.out) == 0, "lane bits without a hook differ in %zu samples", ndiff(d0.out, d2.out));
    // 3. filtered: different, finite, not silent, and softer in the highs (a low-pass on a saw)
    const Run f1 = render(filt, f_squelch, 2.0, &hook);
    bool fin = true; for (float x : f1.out) if (!std::isfinite(x)) fin = false;
    CHECK(fin, "non finite output");
    CHECK(ndiff(d0.out, f1.out) > 1000, "filtered stream equals the dry one");
    CHECK(rms(f1.out, 0, f1.out.size()) > 0.005, "filtered stream is silent (rms %g)", rms(f1.out, 0, f1.out.size()));
    CHECK(hf(f1.out, 4800, 90000) < 0.8 * hf(d0.out, 4800, 90000), "no high-frequency loss: %g vs %g", hf(f1.out, 4800, 90000), hf(d0.out, 4800, 90000));
    // 4. a control: another cutoff gives another sound; the same settings give the same bits (deterministic)
    int32_t f_open[24] = {}; row(f_open, 1, 8, 4000, 11, 0, 200, 4, 0);
    EmberLaneFilters hook2; CHECK(hook2.init(kRate, quality, err) && hook2.wait_ready(), "init2");
    const Run f2 = render(filt, f_open, 2.0, &hook2);
    CHECK(hf(f2.out, 4800, 90000) > 1.2 * hf(f1.out, 4800, 90000), "a higher cutoff is not brighter: %g vs %g", hf(f2.out, 4800, 90000), hf(f1.out, 4800, 90000));
    EmberLaneFilters hook3; CHECK(hook3.init(kRate, quality, err) && hook3.wait_ready(), "init3");
    const Run f3 = render(filt, f_flat, 2.0, &hook3);
    CHECK(ndiff(f1.out, f3.out) == 0, "two runs of the same settings differ in %zu samples", ndiff(f1.out, f3.out));
    // 5. the envelope opens the filter at each onset: brighter right after the onset than late in the note
    EmberLaneFilters hook4; CHECK(hook4.init(kRate, quality, err) && hook4.wait_ready(), "init4");
    const Run e1 = render(filt, f_env, 2.0, &hook4);
    double early = 0, late = 0; int cnt = 0;
    for (int k = 2; k < 8; ++k) {   // notes at tick 12k: onset sample = 12k * 800 plus the scheduler's lead
        const size_t on = size_t(k * 12) * 800 + 1200;
        early += hf(e1.out, on, on + 2400); late += hf(e1.out, on + 6000, on + 8400); ++cnt;
    }
    CHECK(early > 1.5 * late, "the envelope does not open the filter at the onset: early %g late %g", early / cnt, late / cnt);
    CHECK(hf(e1.out, 0, e1.out.size()) > hf(f1.out, 0, f1.out.size()), "the env 15 run is not brighter than env 0");
    // 6. lanes beyond max_lanes play dry: three lanes at once with a limit of 2
    std::vector<std::vector<int32_t>> three(10);
    rec(three[0], int(lane_w(3, 0)), 440, 440, 400, 8); rec(three[0], int(lane_w(3, 1)), 110, 110, 400, 8); rec(three[0], int(lane_w(1, 2)), 880, 880, 400, 5);
    int32_t f3l[24] = {}; row(f3l, 0, 1, 2000, 3, 0, 100, 0, 0); row(f3l, 1, 8, 500, 5, 0, 100, 0, 0); row(f3l, 2, 6, 3000, 2, 0, 100, 0, 0);
    {
        AudioScheduler s(kRate); EmberLaneFilters h; h.init(kRate, quality, err); h.wait_ready(); s.set_lane_hook(&h, 2);
        s.queue(three[0].data(), 3, 0, 1, 0, f3l); float b[512]; for (int k = 0; k < 6; ++k) s.render(b, 512);
        int dry = 0, wet = 0; for (int v = 0; v < 8; ++v) { if (!s.voice_for_test(v).active) continue; (s.voice_for_test(v).lane ? wet : dry)++; }
        CHECK(wet == 2 && dry == 1, "max 2 lanes: %d filtered %d dry", wet, dry);
    }
    // 7. the safety cut: a clock that makes every filter call look slow cuts; the real clock on the same stream does not
    {
        const Run slow = render(filt, f_squelch, 3.0, &hook3, 3, 20000000);
        CHECK(slow.cut, "a slow filter did not trip the safety cut");
        const Run fast = render(filt, f_squelch, 3.0, &hook3, 3, 1);
        CHECK(!fast.cut, "a fast filter tripped the safety cut (load %g)", fast.load);
        bool f = true; for (float x : slow.out) if (!std::isfinite(x) || std::fabs(x) > 1.0f) f = false;
        CHECK(f, "the cut run is not finite and bounded");
        // after the cut and its fade, the notes that follow are the dry sound: compare the last second with the dry render
        const Run dry = render(plain, nullptr, 3.0, nullptr);
        const size_t from = 100000;
        std::vector<float> a(slow.out.begin() + long(from), slow.out.end()), b(dry.out.begin() + long(from), dry.out.end());
        double e = 0; for (size_t i = 0; i < a.size() && i < b.size(); ++i) e = std::max(e, double(std::fabs(a[i] - b[i])));
        CHECK(e < 0.01, "after the cut the sound is not the dry one (max difference %g)", e);
    }
    // 8. nothing keeps running when the lane is silent: a note, then a second of nothing, costs no filter time at the end
    {
        std::vector<std::vector<int32_t>> one(2); rec(one[0], int(lane_w(3, 1)), 110, 110, 100, 10);
        const Run a = render(one, f_squelch, 1.0, &hook3), b2 = render(one, f_squelch, 3.0, &hook3);
        CHECK(b2.fns < a.fns * 2, "the idle lane keeps running: %lld ns for 1 s, %lld for 3 s", (long long)a.fns, (long long)b2.fns);
    }
    // 9. the cut is not for good: after a cool-down with no filtered voice left it is lifted once, so a trip while the cart was
    //    still compiling does not leave the session on the dry bass; a second trip stays (until the next cart)
    {
        auto run9 = [&](bool stay_slow, int* trips, bool* cut_end, bool* sticky, int* late_lane) {
            AudioScheduler s(kRate); s.set_buffer_samples(512);
            FakeClock fc; fc.step = 20000000;
            s.set_lane_hook(&hook3, 3); s.set_clock_for_test(fake_now, &fc);
            const int blocks = int(14.0 * kRate / 512.0);
            float buf[512]; *late_lane = -1;
            for (int b = 0; b < blocks; ++b) {
                const double wall = double(b) * 512.0 / kRate;
                if (wall >= 2.0 && !stay_slow) fc.step = 1;          // the machine recovers after 2 s
                int tick = int(wall * 60.0), prev = int(double(b - 1) * 512.0 / kRate * 60.0);
                for (int t = std::max(0, prev + (b ? 1 : 0)); t <= tick; ++t) {
                    const bool early = t < 120 && t % 12 == 0, late = t >= 60 * 11 && t % 12 == 0;   // bass notes in 0-2 s, again from 11 s
                    if (early || late) { int32_t r[5]; std::vector<int32_t> v; rec(v, int(lane_w(3, 1)), 110, 110, 213, 10); s.queue(v.data(), 1, 0, int64_t(t), 0, f_squelch); (void)r; }
                }
                s.note_callback(512, int64_t(wall * 1e9));
                s.render(buf, 512);
                if (wall >= 12.0) for (int v = 0; v < 8; ++v) if (s.voice_for_test(v).active) *late_lane = std::max(*late_lane, s.voice_for_test(v).lane);
            }
            *trips = s.filter_trips(); *cut_end = s.filters_cut(); *sticky = s.filters_sticky();
        };
        int trips, late; bool cut_end, sticky;
        run9(false, &trips, &cut_end, &sticky, &late);
        CHECK(trips == 1 && !cut_end, "a recovered machine: the cut should trip once and lift (trips %d, still cut %d)", trips, int(cut_end));
        CHECK(late > 0, "the bass after the cool-down is still dry (lane %d)", late);
        run9(true, &trips, &cut_end, &sticky, &late);
        CHECK(trips == 2 && cut_end && sticky, "a machine that stays slow: one retry, then the cut stays (trips %d, cut %d, sticky %d)", trips, int(cut_end), int(sticky));
        CHECK(late <= 0, "the bass plays filtered while the cut is on (lane %d)", late);
    }
    // 10. the fallback (plan_MUSIC_FILTERS 1.5): a filtered saw bass whose record says "triangle 10 when there is no filter" sounds like the
    //     old triangle bass whenever its filter is not running (no hook, the safety cut, the lane limit), and like the plain filtered saw
    //     whenever it is
    {
        std::vector<std::vector<int32_t>> fb(120), old(120), nodry(120);
        for (int t = 0; t < 120; t += 12) {
            rec(fb[t], int(lane_w(3, 1) | dry_bits(2, 10)), 110, 110, 213, 6);
            rec(old[t], 2, 110, 110, 213, 10);
            rec(nodry[t], int(lane_w(3, 1)), 110, 110, 213, 6);
        }
        const Run o = render(old, nullptr, 2.0, nullptr);
        const Run nh = render(fb, f_squelch, 2.0, nullptr);
        CHECK(ndiff(o.out, nh.out) == 0, "no filter hook: the fallback is not the old triangle bass (%zu samples differ)", ndiff(o.out, nh.out));
        const Run plain_saw = render(nodry, nullptr, 2.0, nullptr);
        CHECK(ndiff(o.out, plain_saw.out) > 1000, "control: a saw 6 bass equals the triangle bass");
        EmberLaneFilters ha, hb; ha.init(kRate, quality, err); hb.init(kRate, quality, err);   // fresh filter state for each
        const Run w1 = render(fb, f_squelch, 2.0, &ha), w2 = render(nodry, f_squelch, 2.0, &hb);
        CHECK(ndiff(w1.out, w2.out) == 0 && w1.fns > 0, "a running filter: the fallback bits change the sound (%zu samples)", ndiff(w1.out, w2.out));
        // the safety cut: the notes that start after it (and its fade) are the old triangle bass, at the old volume
        const Run cutfb = render(fb, f_squelch, 3.0, &hook3, 3, 20000000);
        CHECK(cutfb.cut, "the slow clock did not cut");
        const Run o3 = render(old, nullptr, 3.0, nullptr);
        const size_t from = 100000;
        double e = 0;
        for (size_t i = from; i < cutfb.out.size() && i < o3.out.size(); ++i) e = std::max(e, double(std::fabs(cutfb.out[i] - o3.out[i])));
        CHECK(e < 1e-6, "after the cut the bass is not the old triangle bass (max difference %g)", e);
        // the lane limit: one lane for a tune with a filtered lead and bass goes to the bass (bass, lead, arp); the lead plays unfiltered
        AudioScheduler s(kRate); EmberLaneFilters h; h.init(kRate, quality, err); h.wait_ready(); s.set_lane_hook(&h, 1);
        std::vector<int32_t> two; rec(two, int(lane_w(3, 0)), 440, 440, 400, 8); rec(two, int(lane_w(3, 1) | dry_bits(2, 10)), 110, 110, 400, 6);
        int32_t f2l[24] = {}; row(f2l, 0, 1, 2000, 3, 0, 100, 0, 0); row(f2l, 1, 8, 500, 5, 0, 100, 0, 0);
        s.queue(two.data(), 2, 0, 1, 0, f2l); float b[512]; for (int k = 0; k < 6; ++k) s.render(b, 512);
        int wet_lane = -1, wet = 0, dry_triangle = 0;
        for (int v = 0; v < 8; ++v) { if (!s.voice_for_test(v).active) continue; if (s.voice_for_test(v).lane) { ++wet; wet_lane = s.voice_for_test(v).lane; } }
        CHECK(wet == 1 && wet_lane == 2, "one lane: %d filtered, lane %d (want the bass, lane 2)", wet, wet_lane);
        // the bass that did not get the lane plays the fallback wave: swap the preference by filtering the lead only (limit 1, bass filter off)
        int32_t f3[24] = {}; row(f3, 0, 1, 2000, 3, 0, 100, 0, 0);
        AudioScheduler s2(kRate); s2.set_lane_hook(&h, 1);
        s2.queue(two.data(), 2, 0, 1, 0, f3); for (int k = 0; k < 6; ++k) s2.render(b, 512);
        for (int v = 0; v < 8; ++v) if (s2.voice_for_test(v).active && s2.voice_for_test(v).wave == 2) ++dry_triangle;
        CHECK(dry_triangle == 1, "a filtered-bass record whose filter is off in the table plays the fallback triangle (%d triangle voices)", dry_triangle);
    }
    // 9. S3-S5 mix engine: pad voice pool isolation, shared reverb tail, glue ceiling + kick ducking, and dry SFX bypass
    {
        CHECK(hook.reverb_available() && hook.glue_available(), "reverb_room and bus_glue initialized");
        // Pad pool isolation: 3+ pad voices never steal any of the 8 active SFX voices.
        AudioScheduler sp(kRate);
        sp.even = false;
        sp.set_master_stage(false);
        std::vector<int32_t> sfx_and_pad;
        for (int i = 0; i < 8; ++i) rec(sfx_and_pad, 0, 440 + i * 30, 440 + i * 30, 500, 10);
        sp.queue(sfx_and_pad.data(), 8, 8, 1);   // all 8 are SFX (music_from == 8)
        float tmp[512];
        sp.render(tmp, 512);
        std::vector<int32_t> pads;
        for (int i = 0; i < 8; ++i) rec(pads, 2 | (1 << 11) | (4 << 5), 130 + i * 40, 130 + i * 40, 600, 6);
        sp.queue(pads.data(), 8, 0, 2);          // all 8 are pad music voices, the pool holds 6
        sp.render(tmp, 512);
        int active_sfx = 0, active_pad = 0;
        for (int v = 0; v < 8; ++v) if (sp.voice_for_test(v).active && !sp.voice_for_test(v).is_music) ++active_sfx;
        for (int v = 0; v < AudioScheduler::kMaxPadVoices; ++v) if (sp.pad_voice_for_test(v).active) ++active_pad;
        CHECK(active_sfx == 8 && active_pad == 6, "pad pool isolation: %d/8 SFX alive, %d/6 pad alive", active_sfx, active_pad);

        // A chord right after another (the ordinary case in a tune): the first one plays its release under the second one's attack. The
        // same two chords are rendered once together and once each alone: together must equal the sum, so nothing was cut.
        {
            auto chords = [&](bool first, bool second) {
                AudioScheduler s(kRate);
                s.even = false;
                s.set_master_stage(false);
                std::vector<float> out;
                float b[512];
                const int blocks = int(1.0 * kRate / 512.0), change = int(0.4 * kRate / 512.0);
                for (int bl = 0; bl < blocks; ++bl) {
                    std::vector<int32_t> t;
                    if (bl == 0 && first) for (int f : {131, 165, 196}) rec(t, 2 | (1 << 11) | (4 << 5), f, f, 400, 6);
                    if (bl == change && second) for (int f : {147, 175, 220}) rec(t, 2 | (1 << 11) | (4 << 5), f, f, 400, 6);
                    if (!t.empty()) s.queue(t.data(), int(t.size() / 5), 0, bl + 1);
                    s.render(b, 512);
                    out.insert(out.end(), b, b + 512);
                }
                return out;
            };
            const auto ab = chords(true, true), a = chords(true, false), b2 = chords(false, true);
            double worst = 0.0, tail = 0.0;
            const size_t change = size_t(int(0.4 * kRate / 512.0)) * 512;
            for (size_t i = 0; i < ab.size(); ++i) worst = std::max(worst, std::fabs(double(ab[i]) - double(a[i]) - double(b2[i])));
            for (size_t i = change; i < std::min(ab.size(), change + 4096); ++i) tail = std::max(tail, std::fabs(double(a[i])));
            CHECK(tail > 0.01 && worst < 1e-4, "a pad chord rings out under the next one (tail %g, together against the sum %g)", tail, worst);
        }

        // Reverb sends: dry vs reverb-enabled music produce a non-silent decaying tail, while kick (mix_lane 5) sends 0.
        int32_t mix_rev[16] = {11, 5, 14, 14, 0, 0, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        std::vector<std::vector<int32_t>> lead_hit(96), kick_hit(96);
        rec(lead_hit[0], 3 | (1 << 5), 440, 440, 120, 10);
        rec(kick_hit[0], 2 | (5 << 5), 140, 45, 80, 12);
        auto run_mix_sched = [&](const std::vector<std::vector<int32_t>>& tks, const int32_t* mx, int mfrom, double secs, EmberLaneFilters* hk) {
            AudioScheduler s(kRate);
            s.set_master_stage(false);
            if (hk) s.set_lane_hook(hk, 3);
            std::vector<float> out;
            const int blocks = int(secs * kRate / 512.0);
            size_t ti = 0;
            float b[512];
            for (int bl = 0; bl < blocks; ++bl) {
                const double wall = double(bl) * 512.0 / kRate;
                while (ti < tks.size() && double(ti) / 60.0 <= wall) {
                    if (!tks[ti].empty()) s.queue(tks[ti].data(), int(tks[ti].size() / 5), mfrom, int64_t(ti), 0, nullptr, mx);
                    ++ti;
                }
                s.render(b, 512);
                out.insert(out.end(), b, b + 512);
            }
            return out;
        };
        EmberLaneFilters hrev; hrev.init(kRate, quality, err);
        const auto m_dry = run_mix_sched(lead_hit, nullptr, 0, 1.0, nullptr);
        const auto m_rev = run_mix_sched(lead_hit, mix_rev, 0, 1.0, &hrev);
        const double tail_dry = rms(m_dry, 12000, 30000), tail_rev = rms(m_rev, 12000, 30000);
        CHECK(tail_rev > tail_dry + 5e-4, "reverb tail audible after note ends (dry=%g rev=%g)", tail_dry, tail_rev);

        // Kick ducking + SFX dry bypass: SFX signal is identical with or without heavy ducking + reverb!
        int32_t mix_duck[16] = {9, 6, 12, 10, 0, 0, 10, 6, 3, 15, 0, 15, 180, 1, 0, 0};
        EmberLaneFilters hduck; hduck.init(kRate, quality, err);
        std::vector<std::vector<int32_t>> sfx_only(60);
        rec(sfx_only[0], 0, 660, 660, 200, 12);
        const auto sfx_plain = run_mix_sched(sfx_only, nullptr, 1, 0.5, nullptr);
        const auto sfx_mixed = run_mix_sched(sfx_only, mix_duck, 1, 0.5, &hduck);   // music_from=1 => SFX bypasses reverb & glue!
        CHECK(ndiff(sfx_plain, sfx_mixed) == 0, "SFX bypasses reverb and glue completely (%zu samples differ)", ndiff(sfx_plain, sfx_mixed));

        // Direct kick trigger ducking check on EmberLaneFilters::glue_process
        EmberLaneFilters hg; hg.init(kRate, 0, err);
        std::vector<float> sine(4096);
        for (int i = 0; i < 4096; ++i) sine[i] = 0.25f * std::sin(2.0f * 3.14159265f * 220.0f * i / float(kRate));
        auto s_pre = sine, s_duck = sine;
        hg.glue_process(s_pre.data(), 2048, 0, 15, 14, 140, 0);
        hg.glue_process(s_duck.data(), 2048, 0, 15, 14, 140, 1);
        const double pre_r = rms(s_pre, 512, 1536), duck_r = rms(s_duck, 512, 1536);
        CHECK(duck_r < pre_r * 0.65, "kick trigger ducks bus_glue (pre=%g duck=%g)", pre_r, duck_r);

        // H5: the very first call of a new glue instance, with the kick counter already at 1, is a hit: it ducks
        {
            EmberLaneFilters hf; hf.init(kRate, 0, err);
            auto s_first = sine;
            hf.glue_process(s_first.data(), 2048, 0, 15, 14, 140, 1);
            const double first_r = rms(s_first, 512, 1536);
            CHECK(first_r < pre_r * 0.65, "the first kick of a new glue ducks (pre=%g first=%g)", pre_r, first_r);
            // H6: a new game (reset): the counter the instance has seen and the duck envelope are forgotten, so the next game's first
            // kick (counter 1 again) ducks, and the last game's reverb tail is gone
            auto s_quiet = sine;
            hf.glue_process(s_quiet.data(), 4096, 0, 15, 14, 140, 1);   // the same counter: no new hit, the duck has gone
            hf.reset();
            auto s_again = sine;
            hf.glue_process(s_again.data(), 2048, 0, 15, 14, 140, 1);
            const double again_r = rms(s_again, 512, 1536);
            CHECK(again_r < pre_r * 0.65, "after a reset the first kick of the next game ducks (pre=%g again=%g)", pre_r, again_r);
            // a counter that goes back to 0 (a tune stopped, or the next one started) is no kick: nothing ducks; the 1 after it does
            auto s_zero = sine;
            hf.glue_process(s_quiet.data(), 4096, 0, 15, 14, 140, 5);
                        for (int k = 0; k < 6; ++k) hf.glue_process(s_quiet.data(), 4096, 0, 15, 14, 140, 5);   // the fifth kick's duck has gone
            hf.glue_process(s_zero.data(), 2048, 0, 15, 14, 140, 0);
            const double zero_r = rms(s_zero, 512, 1536);
            CHECK(zero_r > pre_r * 0.95, "a kick counter that goes back to 0 does not duck (pre=%g zero=%g)", pre_r, zero_r);
            auto s_one = sine;
            hf.glue_process(s_one.data(), 2048, 0, 15, 14, 140, 1);
            const double one_r = rms(s_one, 512, 1536);
            CHECK(one_r < pre_r * 0.65, "the first kick after the counter went back to 0 ducks (pre=%g one=%g)", pre_r, one_r);
            // the glue alone can be reset (the tune's glue and ducking went off in the middle of a duck)
            hf.glue_reset();
            auto s_gr = sine;
            hf.glue_process(s_gr.data(), 2048, 0, 15, 14, 140, 0);
            const double gr_r = rms(s_gr, 512, 1536);
            CHECK(gr_r > pre_r * 0.95, "a glue reset in the middle of a duck leaves no duck (pre=%g after=%g)", pre_r, gr_r);
            EmberLaneFilters hr; hr.init(kRate, 0, err);
            std::vector<float> imp(4096, 0.0f), o1(4096, 0.0f), o2(4096, 0.0f);
            for (int i = 0; i < 400; ++i) imp[i] = 0.5f * std::sin(0.3f * float(i));
            hr.reverb_process(imp.data(), o1.data(), 4096, 12, 6);
            std::vector<float> silence(4096, 0.0f);
            hr.reverb_process(silence.data(), o1.data(), 4096, 12, 6);
            double tail = 0; for (float v : o1) tail = std::max(tail, double(std::fabs(v)));
            hr.reset();
            hr.reverb_process(silence.data(), o2.data(), 4096, 12, 6);
            double after = 0; for (float v : o2) after = std::max(after, double(std::fabs(v)));
            CHECK(tail > 1e-4 && after == 0.0, "a reset leaves no reverb tail (before %g, after %g)", tail, after);
        }

        // The handheld's quality 0 is that of the lane filters alone: the glue, the reverb and the pads' detune are the web's there, too, bit for bit
        // (at a quality of its own the glue took 2.4 dB more off the music than the web's).
        {
            EmberLaneFilters q0, q1; q0.init(kRate, 0, err); q1.init(kRate, 1, err);
            std::vector<float> in(24000), a, b, ra(24000), rb(24000);
            for (int i = 0; i < 24000; ++i) in[size_t(i)] = float(0.35 * std::sin(0.02 * i) * (1.0 + 0.5 * std::sin(0.0007 * i)) + 0.2 * std::sin(0.31 * i));
            a = in; b = in;
            for (int at = 0; at < 24000; at += 480) { q0.glue_process(a.data() + at, 480, 2, 15, 8, 140, uint32_t(1 + at / 4800)); q1.glue_process(b.data() + at, 480, 2, 15, 8, 140, uint32_t(1 + at / 4800)); }
            q0.reverb_process(in.data(), ra.data(), 24000, 9, 5); q1.reverb_process(in.data(), rb.data(), 24000, 9, 5);
            CHECK(ndiff(a, b) == 0 && ndiff(a, in) > 20000, "the glue at quality 0 is not the one at quality 1 (%zu samples differ)", ndiff(a, b));
            CHECK(ndiff(ra, rb) == 0 && rms(ra, 12000, 24000) > 1e-3, "the reverb at quality 0 is not the one at quality 1 (%zu samples differ)", ndiff(ra, rb));
            CHECK(q0.pad_detune() && q1.pad_detune(), "the pads are not detuned at every quality");
        }

        // Kick (mix_lane 5) must NOT feed reverb even when drums send is 15.
        int32_t mix_krev[16] = {10, 4, 15, 0, 0, 0, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0};
        EmberLaneFilters hk; hk.init(kRate, quality, err);
        const auto k_dry = run_mix_sched(kick_hit, nullptr, 0, 0.5, nullptr);
        const auto k_rev = run_mix_sched(kick_hit, mix_krev, 0, 0.5, &hk);
        CHECK(ndiff(k_dry, k_rev) == 0, "kick drum (mix_lane 5) bypasses reverb send (%zu samples differ)", ndiff(k_dry, k_rev));
    }
    std::printf("  filtered render: load %.3f of the audio time (one bass lane, quality %d)\n", f1.load, quality);
    if (g_fail) { std::printf("pocket_filters_test: %d FAILED\n", g_fail); return 1; }
    std::printf("pocket_filters_test: ok\n");
    return 0;
}
