// console/tests/alsa_out_test.cpp - the handheld's own way to ALSA (console/native/alsa_out.hpp) on a card made of numbers: no device, no wall clock.
// The card has a buffer and plays it at the pace the test sets on (advance()); what is written is kept with the moment it is heard. Looked at: the sound
// thread sleeps in true silence and in a pause and writes nothing meanwhile; the first note after a sleep is heard no later than a note is that comes
// while the sound runs, the next ones keep the beat; a pause leaves no edge; a tail keeps the thread awake; a card that goes away and comes back.
#include "alsa_out.hpp"

#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <vector>

using ember::pocket::AlsaApi;
using ember::pocket::AlsaOut;
using ember::pocket::AudioScheduler;

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: %s  ", __FILE__, __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

namespace {
struct CardState {
    int buffer = 2048, period = 1024;      // what ALSA's default gives on the ANS13
    int64_t now = 0;              // samples since the start of the world
    bool is_open = false, running = false, xrun = false, waiting = false, broken = false, quit = false;
    int64_t start = 0, written = 0;      // of this run of the card
    std::map<int64_t, int32_t> heard;    // moment -> sample (only what is not 0)
    int64_t total = 0;
    int opens = 0;
};
struct Card : CardState {
    std::mutex m;
    std::condition_variable cv;
    int64_t played() const { return running ? now - start : 0; }
    void look() { if (running && played() > written) { running = false; xrun = true; } }
    long write(const int32_t* p, long n) {
        std::unique_lock<std::mutex> lk(m);
        for (;;) {
            if (broken) return -ENODEV;
            look();
            if (xrun) return -EPIPE;
            if (!running) { running = true; start = now; written = 0; }
            if (written - played() + n <= buffer || quit) break;
            waiting = true; cv.notify_all();
            cv.wait(lk);
            waiting = false;
        }
        for (long i = 0; i < n; ++i) if (p[2 * i] != 0) heard[start + written + i] = p[2 * i];
        written += n; total += n;
        return n;
    }
} card;

int f_open(void** h, const char*, int, int) { std::lock_guard<std::mutex> lk(card.m); if (card.broken) return -ENODEV; card.is_open = true; card.running = card.xrun = false; ++card.opens; *h = &card; return 0; }
int f_close(void*) { std::lock_guard<std::mutex> lk(card.m); card.is_open = false; card.running = card.xrun = false; return 0; }
long f_writei(void*, const void* b, unsigned long n) { return card.write(static_cast<const int32_t*>(b), long(n)); }
int f_prepare(void*) { std::lock_guard<std::mutex> lk(card.m); if (card.broken) return -ENODEV; card.running = card.xrun = false; return 0; }
int f_recover(void* h, int e, int) { return e == -EPIPE ? f_prepare(h) : e; }
int f_drop(void*) { std::lock_guard<std::mutex> lk(card.m); card.running = card.xrun = false; return 0; }
int p_malloc(void** p) { static int x; *p = &x; return 0; }
void p_free(void*) {}
int p_any(void*, void*) { return 0; }
int p_int(void*, void*, int v) { return v == 3 || v == 10 ? 0 : -1; }
int p_chan(void*, void*, unsigned n) { return n == 2 ? 0 : -1; }
int p_near(void*, void*, unsigned*, int*) { return 0; }
int p_per(void*, void*, unsigned long*, int*) { return 0; }
int p_set(void*, void*) { return 0; }
int p_getp(const void*, unsigned long* n, int*) { *n = (unsigned long)card.period; return 0; }
int p_getb(const void*, unsigned long* n) { *n = (unsigned long)card.buffer; return 0; }
int p_sw(void*, void*, unsigned long) { return 0; }

AlsaApi fake() {
    AlsaApi a;
    a.open = f_open; a.close = f_close; a.writei = f_writei; a.recover = f_recover; a.prepare = f_prepare; a.drop = f_drop;
    a.hw_params_malloc = p_malloc; a.hw_params_free = p_free; a.hw_params_any = p_any; a.hw_params_set_access = p_int; a.hw_params_set_format = p_int;
    a.hw_params_set_channels = p_chan; a.hw_params_set_rate_near = p_near; a.hw_params_set_period_size_near = p_per; a.hw_params_set_periods_near = p_near;
    a.hw_params = p_set; a.hw_params_get_period_size = p_getp; a.hw_params_get_buffer_size = p_getb;
    a.sw_params_malloc = p_malloc; a.sw_params_free = p_free; a.sw_params_current = p_set; a.sw_params_set_start_threshold = p_sw; a.sw_params_set_avail_min = p_sw; a.sw_params = p_set;
    return a;
}

// The program: a main loop of 60 ticks a second over the card's time.
struct World {
    AudioScheduler s{48000};
    AlsaOut out;
    int64_t tick = 0;
    World() {
        { std::lock_guard<std::mutex> lk(card.m); static_cast<CardState&>(card) = CardState{}; }
        CHECK(out.open(fake(), "default", 48000, 512), "the card opens");
        s.set_buffer_samples(out.block() / 2);      // as pocket_sdl.cpp does
        out.start(&s);
        settle();
    }
    ~World() { { std::lock_guard<std::mutex> lk(card.m); card.quit = true; } card.cv.notify_all(); out.stop(); }
    // until the sound thread waits for room in the card, or sleeps
    void settle() {
        std::unique_lock<std::mutex> lk(card.m);
        while (!(card.waiting && card.written - card.played() + out.block() > card.buffer) && !out.asleep()) card.cv.wait_for(lk, std::chrono::milliseconds(1));
    }
    void run(int ticks) { for (int i = 0; i < ticks; ++i) { ++tick; advance(800); } }
    void advance(int n) { { std::lock_guard<std::mutex> lk(card.m); card.now += n; } card.cv.notify_all(); settle(); }
    void note(int hz, int ms, int vol = 10, int wave = 0) { const int32_t r[5] = {wave, hz, hz, ms, vol}; s.queue(r, 1, 99, tick); out.wake(); settle(); }
    int64_t now() { std::lock_guard<std::mutex> lk(card.m); return card.now; }
    int64_t total() { std::lock_guard<std::mutex> lk(card.m); return card.total; }
    // the moment of the first sample that is heard from `t` on, and behind `gap` samples of silence before it
    int64_t onset(int64_t t) { std::lock_guard<std::mutex> lk(card.m); auto i = card.heard.lower_bound(t); return i == card.heard.end() ? -1 : i->first; }
    int64_t last() { std::lock_guard<std::mutex> lk(card.m); return card.heard.empty() ? -1 : card.heard.rbegin()->first; }
    double edge(int64_t a, int64_t b) {      // the largest step between neighbours in [a, b), as a part of full scale
        std::lock_guard<std::mutex> lk(card.m);
        double w = 0; int64_t at = a - 1; const auto before = card.heard.find(at); int32_t p = before == card.heard.end() ? 0 : before->second;
        for (auto i = card.heard.lower_bound(a); i != card.heard.end() && i->first < b; ++i) { if (i->first != at + 1) { w = std::max(w, std::fabs(double(p))); p = 0; } w = std::max(w, std::fabs(double(i->second) - p)); p = i->second; at = i->first; }
        if (at + 1 < b) w = std::max(w, std::fabs(double(p)));      // the sound ends before b
        return w / 2147483648.0;
    }
};

// Reverb that rings on for a while after the last send: a tail must keep the thread awake.
struct Tail final : ember::pocket::LaneHook {
    int left = 0;
    bool available(int, int) const override { return false; }
    void start(int, const int32_t*, double, bool) override {}
    void process(int, float*, int) override {}
    bool reverb_available() const override { return true; }
    void reverb_process(const float* in, float* out, int n, int, int) override { for (int i = 0; i < n; ++i) { if (in[i] != 0.0f) left = 48000 * 2; out[i] = left > 0 ? 0.01f : 0.0f; if (left > 0) --left; } }
};
}  // namespace

int main() {
    int64_t steady = 0;
    {   // the delay of a note while the sound runs (another one sounds all the time), against the one after a long sleep
        World w;
        w.note(200, 2000, 1, 2);
        w.run(30);
        w.s.clear_voices();                      // silence, but the thread is awake still
        w.run(12);
        const int64_t t = w.now();
        w.note(500, 60);
        w.run(20);
        steady = w.onset(t) - t;
        CHECK(steady > 1000 && steady < 6000, "a note is heard %lld samples after its tick while the sound runs", (long long)steady);
        CHECK(!w.out.asleep(), "a third of a second of silence does not put the thread to sleep");
        w.run(60);
        CHECK(w.out.asleep(), "it sleeps after a second of silence");
        const int64_t n0 = w.total(), blocks = w.out.blocks();
        w.run(600);
        CHECK(w.total() == n0 && w.out.blocks() == blocks, "ten seconds of silence and nothing is written (%lld samples)", (long long)(w.total() - n0));
        CHECK(w.out.sleeps() == 1, "one sleep (%lld)", (long long)w.out.sleeps());
        // five notes, eight ticks apart
        std::vector<int64_t> on;
        int64_t q = 0;
        for (int k = 0; k < 5; ++k) { if (k == 0) q = w.now(); const int64_t a = w.last() + 300; w.note(500, 60); w.run(8); on.push_back(a); }
        w.run(12);
        std::vector<int64_t> heard;
        int64_t at = q;
        for (int k = 0; k < 5; ++k) { const int64_t o = w.onset(at); heard.push_back(o); at = o + 800 * 6; }      // (a note lasts 60 ms, 2880 samples)
        CHECK(heard[0] > q && heard[0] - q <= steady + 64, "the first note after a sleep is heard %lld samples after its tick, %lld while the sound runs", (long long)(heard[0] - q), (long long)steady);
        for (int k = 1; k < 5; ++k) CHECK(heard[size_t(k)] - heard[size_t(k - 1)] == 6400, "note %d comes %lld samples after the one before (want 6400)", k, (long long)(heard[size_t(k)] - heard[size_t(k - 1)]));
        CHECK(w.out.underruns() == 0, "no underrun (%lld)", (long long)w.out.underruns());
        std::printf("a note is heard after %.1f ms while the sound runs, after %.1f ms from sleep\n", double(steady) / 48.0, double(heard[0] - q) / 48.0);
    }
    {   // a pause in the middle of a note
        World w;
        w.note(200, 2000, 15, 2);
        w.run(40);
        const int64_t a = w.now();
        const double inside = w.edge(a - 12000, a);
        w.out.hold(true);
        w.run(80);
        const int64_t b = w.last();
        CHECK(w.edge(a, b + 10) < inside * 2, "the pause leaves no edge (%.4f, the note itself %.4f)", w.edge(a, b + 10), inside);
        std::printf("pause: steps of %.4f inside the note, %.4f where it goes away\n", inside, w.edge(a, b + 10));
        CHECK(w.out.asleep(), "the thread sleeps in the pause");
        const int64_t n0 = w.total();
        w.run(300);
        CHECK(w.total() == n0, "nothing is written in the pause");
        const int64_t c = w.now();
        w.out.hold(false);
        w.settle();
        w.run(30);
        const int64_t d = w.onset(c);
        CHECK(d > c && d - c <= 2048 + 1024 + 64, "after the pause the note goes on, %lld samples later", (long long)(d - c));
        CHECK(w.edge(d - 4, d + 9000) < inside * 2, "and comes back without an edge (%.4f)", w.edge(d - 4, d + 9000));
        w.run(120);
        const int64_t len = (b - w.onset(0)) + (w.last() - d);
        CHECK(std::llabs(len - 96000) < 2 * 1100, "the note is as long as it was asked to be (%lld of 96000 samples)", (long long)len);
        CHECK(w.out.underruns() == 0, "no underrun (%lld)", (long long)w.out.underruns());
    }
    {   // a tail of two seconds: awake for as long as it sounds
        World w;
        Tail t;
        w.s.set_lane_hook(&t, 3);
        const int32_t rec[5] = {0 | (1 << AudioScheduler::kMixLaneShift), 500, 500, 60, 10}, mix[16] = {5, 5, 15, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        w.s.queue(rec, 1, 0, w.tick, 0, nullptr, mix);
        w.out.wake();
        w.run(110);
        CHECK(!w.out.asleep(), "a tail of the reverb keeps the thread awake");
        w.run(70);
        CHECK(w.out.asleep(), "and when it is over the thread sleeps");
        w.s.set_lane_hook(nullptr);
    }
    {   // a note that comes in the very moment the thread falls asleep is not lost
        World w;
        long lost = 0, slept = 0;
        for (int round = 0; round < 1500; ++round) {
            w.note(400, 5, 3);
            while (!w.s.at_rest()) w.advance(1024);
            w.advance(1024 * 22);                       // 22 blocks of silence: one or two more and the thread sleeps
            { std::lock_guard<std::mutex> lk(card.m); card.now += 1024 * 3; }
            card.cv.notify_all();
            volatile int spin = 0;
            for (int k = 0; k < (round * 7919) % 200000; ++k) spin = k;      // from nothing to a good part of a millisecond
            (void)spin;
            const int32_t r[5] = {0, 500, 500, 5, 3};
            w.s.queue(r, 1, 99, w.tick + round);
            w.out.wake();
            if (w.out.sleeps() > slept) slept = long(w.out.sleeps());
            std::this_thread::yield();
            // (for a moment the thread may still say that it sleeps, until it has looked once more: it gets ten seconds for that, so a busy machine is no fault)
            int waits = 0;
            while (w.out.asleep() && !w.s.at_rest() && waits < 10000) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); ++waits; }
            if (waits == 10000) { ++lost; w.out.wake(); break; }
            w.settle();
        }
        CHECK(lost == 0, "a note lay in a sleeping synth (%ld)", lost);
        CHECK(slept > 3, "the race was run (%ld sleeps)", slept);
    }
    {   // muted is silent; unmuted and a note: awake
        World w;
        w.note(300, 2000);
        w.run(10);
        w.s.muted.store(true);
        w.run(60);
        CHECK(w.out.asleep(), "muted: the thread sleeps");
        w.s.muted.store(false);
        const int64_t t = w.now();
        w.note(400, 100);
        w.run(20);
        CHECK(w.onset(t) > t, "after the unmute a note is heard");
    }
    {   // the card goes away and comes back: nothing hangs, the sound returns
        World w;
        w.note(300, 200);
        w.run(5);
        { std::lock_guard<std::mutex> lk(card.m); card.broken = true; }
        card.cv.notify_all();
        for (int i = 0; i < 200 && card.opens == 1; ++i) { { std::lock_guard<std::mutex> lk(card.m); if (!card.is_open) card.broken = false; } std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
        CHECK(card.opens == 2, "the device is opened again (%d)", card.opens);
        w.settle();
        const int64_t t = w.now();
        w.note(400, 100);
        w.run(20);
        CHECK(w.onset(t) > t, "and a note is heard on it");
    }
    if (g_fail) { std::printf("alsa_out_test: %d FAILED\n", g_fail); return 1; }
    std::printf("alsa_out_test: ok\n");
    return 0;
}
