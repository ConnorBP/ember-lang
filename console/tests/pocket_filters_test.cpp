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
    std::printf("  filtered render: load %.3f of the audio time (one bass lane, quality %d)\n", f1.load, quality);
    if (g_fail) { std::printf("pocket_filters_test: %d FAILED\n", g_fail); return 1; }
    std::printf("pocket_filters_test: ok\n");
    return 0;
}
