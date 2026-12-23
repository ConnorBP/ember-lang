// pocket_filter_timing: how long the audio callback takes with the console music's lane filters, with no screen and no
// audio device. It drives the real AudioScheduler and the real Ember lane filters (console/native/pocket_filters.hpp) with a
// built-in tune (a lead, a bass and an arpeggio on the filtered lanes, drums dry), calls render() in callbacks of --block
// samples as SDL would and times every call.
//
//   pocket_filter_timing [--seconds 20] [--quality 0|1] [--lanes 1..3] [--block 512] [--rate 48000] [--only NAME] [--core N]
//   pocket_filter_timing --stream DUMP.txt [--label NAME] [--seconds 10] [--quality 0|1] [--lanes 1..3] [--core N]
//
// --stream plays the audio records of a real tune (the dump of console_run --audio: lines "t,wave,f0,f1,ms,vol,M|C" and
// "F,t,<24 ints>") from its start and prints when the first note that went through a lane filter began (in seconds of audio after
// the cart started) and how long the lane filters took to be ready: the number a player hears as "the bass starts raw".
//
// Scenarios: dry (no filter), 1 lane (the bass: squelch), 2 lanes (bass squelch + lead howl), 3 lanes (+ arp prism), each
// with the safety cut ON (the shipped behaviour) and its numbers: percent of the audio time one callback takes (median, p99,
// max), the largest callback in ms, how often a callback took longer than half its buffer, whether the cut tripped and when.
// Exit 0 always; the numbers are the result. Run it on the handheld with the screen off:  taskset -c 3 ./pocket_filter_timing
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "pocket_filters.hpp"

#if defined(__linux__)
#include <sched.h>
#endif

using ember::pocket::AudioScheduler;
using ember::pocket::EmberLaneFilters;

namespace {

using Clock = std::chrono::steady_clock;
constexpr int kLaneShift = 22;

void rec(std::vector<int32_t>& v, int w, int f0, int f1, int ms, int vol) {
    v.push_back(w); v.push_back(f0); v.push_back(f1); v.push_back(ms); v.push_back(vol);
}
void row(int32_t* f, int lane, int type, int cut, int res, int env, int dec, int drive, int key) {
    int32_t* r = f + lane * 8;
    r[0] = type; r[1] = cut; r[2] = res; r[3] = env; r[4] = dec; r[5] = drive; r[6] = key; r[7] = 0;
}
int mhz(int m) { return int(std::lround(440.0 * std::pow(2.0, (m - 69) / 12.0))); }

// One tick of the built-in tune at 60 Hz: tps 7 (a step every 7 ticks), a minor tune on A.
std::vector<int32_t> tick_records(int tick, int lanes_on) {
    std::vector<int32_t> v;
    static const int lead[16] = {0, 2, 4, 2, 0, 2, 4, 7, 7, 5, 4, 2, 4, 2, 0, -1};
    static const int bass[16] = {0, 0, 2, 0, 0, 4, 0, 7, 0, 0, 2, 0, 0, 4, 0, 7};
    static const int minor[7] = {0, 2, 3, 5, 7, 8, 10};
    const int k = tick % 7, step = (tick / 7) % 16;
    auto deg = [&](int d) { return minor[d % 7] + 12 * (d / 7); };
    if (k == 0) {
        if (lead[step] >= 0) rec(v, 3 | ((lanes_on >= 2 ? 1 : 0) << kLaneShift), mhz(69 + deg(lead[step])), mhz(69 + deg(lead[step])), 110, 7);
        if (bass[step] > 0 || step % 4 == 0) {
            const int f = mhz(45 + deg(bass[step]));
            rec(v, 3 | ((lanes_on >= 1 ? 2 : 0) << kLaneShift), f, f, 110, 10);
        }
        if (step % 2 == 0) rec(v, 2, 140, 45, 80, 12);       // kick, dry
        if (step % 4 == 2) rec(v, 4, 1400, 500, 90, 9);      // snare, dry
    }
    if (k % 2 == 0 && step % 8 < 6) {   // the arpeggio: every 2 ticks
        const int f = mhz(69 + deg((k / 2) % 3 * 2));
        rec(v, 1 | ((lanes_on >= 3 ? 3 : 0) << kLaneShift), f, f, 25, 4);
    }
    return v;
}

struct Result { double med = 0, p99 = 0, max_ms = 0, avg = 0; int over_half = 0, calls = 0; bool cut = false; double cut_at_s = -1; double load = 0; };

Result run(int lanes_on, int quality, int max_lanes, double secs, int block, int rate, bool filters_on, EmberLaneFilters& hook) {
    AudioScheduler s(rate);
    s.set_buffer_samples(block);
    if (filters_on) s.set_lane_hook(&hook, max_lanes);
    int32_t table[24] = {};
    row(table, 0, 1, 1800, 6, 8, 220, 2, 6);      // lead: howl
    row(table, 1, 8, 300, 11, 10, 160, 4, 0);     // bass: squelch
    row(table, 2, 6, 2500, 4, 6, 120, 0, 0);      // arp: prism
    std::vector<float> buf(static_cast<size_t>(block), 0.0f);
    std::vector<double> pct;
    const int calls = int(secs * rate / block);
    const double budget_ns = double(block) * 1e9 / double(rate);
    int64_t next_tick_sample = 0;
    int tick = 0;
    Result r;
    for (int c = 0; c < calls; ++c) {
        const int64_t pos = int64_t(c) * block;
        while (next_tick_sample <= pos) {
            auto v = tick_records(tick, lanes_on);
            if (!v.empty()) s.queue(v.data(), int(v.size() / 5), 0, tick, 0, filters_on ? table : nullptr);
            ++tick;
            next_tick_sample = int64_t(tick) * rate / 60;
        }
        const int64_t ns = int64_t(double(c) * budget_ns);
        s.note_callback(block, ns);
        const auto t0 = Clock::now();
        s.render(buf.data(), block);
        const double dt = std::chrono::duration<double, std::nano>(Clock::now() - t0).count();
        if (c >= calls / 10) {   // skip the warm-up (code is cold, the compile thread may still run)
            pct.push_back(100.0 * dt / budget_ns);
            r.max_ms = std::max(r.max_ms, dt / 1e6);
            if (dt > 0.5 * budget_ns) ++r.over_half;
        }
        if (!r.cut && s.filters_cut()) { r.cut = true; r.cut_at_s = double(c) * block / rate; }
    }
    std::sort(pct.begin(), pct.end());
    if (!pct.empty()) {
        r.med = pct[pct.size() / 2];
        r.p99 = pct[std::min(pct.size() - 1, size_t(0.99 * double(pct.size())))];
        double sum = 0; for (double p : pct) sum += p; r.avg = sum / double(pct.size());
    }
    r.calls = int(pct.size());
    r.load = s.filter_load();
    (void)quality;
    return r;
}

// --stream: one tune from a console_run --audio dump (ticks 1.. at 60 Hz), through the real scheduler and lane filters.
int run_stream(const std::string& path, const std::string& label, double secs, int max_lanes, int block, int rate, EmberLaneFilters& hook) {
    std::FILE* f = std::fopen(path.c_str(), "r");
    if (!f) { std::fprintf(stderr, "cannot read %s\n", path.c_str()); return 2; }
    struct Tk { std::vector<int32_t> recs; int32_t flt[24] = {}; bool has_f = false; };
    std::vector<Tk> ticks;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        if (line[0] == 'F') {
            int t = 0; int32_t v[24] = {}; int n = 0;
            char* p = line + 2; t = int(std::strtol(p, &p, 10));
            while (*p == ',' && n < 24) v[n++] = int32_t(std::strtol(p + 1, &p, 10));
            if (t >= 1) { if (t >= int(ticks.size())) ticks.resize(size_t(t) + 1); std::memcpy(ticks[size_t(t)].flt, v, sizeof v); ticks[size_t(t)].has_f = true; }
            continue;
        }
        int t, w, f0, f1, ms, vol; char kind;
        if (std::sscanf(line, "%d,%d,%d,%d,%d,%d,%c", &t, &w, &f0, &f1, &ms, &vol, &kind) != 7 || t < 1) continue;
        if (t >= int(ticks.size())) ticks.resize(size_t(t) + 1);
        rec(ticks[size_t(t)].recs, w, f0, f1, ms, vol);
    }
    std::fclose(f);
    AudioScheduler s(rate);
    s.set_buffer_samples(block);
    s.set_lane_hook(&hook, max_lanes);
    std::vector<float> buf(static_cast<size_t>(block), 0.0f);
    const int calls = int(secs * rate / block);
    const double budget_ns = double(block) * 1e9 / double(rate);
    int64_t next_tick_sample = 0;
    int tick = 1, first_lane_tick = -1;
    int32_t table[24] = {};
    double first_filtered_s = -1, sum = 0, worst = 0;
    int n_calls = 0;
    for (int c = 0; c < calls; ++c) {
        const int64_t pos = int64_t(c) * block;
        while (next_tick_sample <= pos && tick < int(ticks.size())) {
            const Tk& k = ticks[size_t(tick)];
            if (k.has_f) std::memcpy(table, k.flt, sizeof table);
            if (!k.recs.empty()) {
                if (first_lane_tick < 0) for (size_t i = 0; i < k.recs.size(); i += 5) if (k.recs[i] & (3 << kLaneShift)) { first_lane_tick = tick; break; }
                s.queue(k.recs.data(), int(k.recs.size() / 5), 0, tick, 0, table);
            }
            ++tick;
            next_tick_sample = int64_t(tick) * rate / 60;
        }
        s.note_callback(block, int64_t(double(c) * budget_ns));
        const auto t0 = Clock::now();
        s.render(buf.data(), block);
        const double dt = std::chrono::duration<double, std::nano>(Clock::now() - t0).count();
        sum += 100.0 * dt / budget_ns; worst = std::max(worst, dt / 1e6); ++n_calls;
        if (first_filtered_s < 0)
            for (int v = 0; v < 8; ++v) if (s.voice_for_test(v).active && s.voice_for_test(v).lane > 0) { first_filtered_s = double(c + 1) * block / rate; break; }
    }
    // the first record of a filtered lane is at tick T (T / 60 s after the tune began); the note starts about the scheduler's lead later
    std::printf("STREAM %-14s first filtered record at tick %d (%.2f s); first filtered note sounding by %.2f s of audio%s; lane filters ready %.2f ms after the start; "
                "avg %.1f %% of a core, worst callback %.2f ms, safety cut %s\n",
                label.c_str(), first_lane_tick, first_lane_tick < 0 ? -1.0 : double(first_lane_tick) / 60.0, first_filtered_s,
                first_filtered_s < 0 ? " (NONE within the run)" : "",
                hook.init_ms(), n_calls ? sum / n_calls : 0.0, worst, s.filters_cut() ? "TRIPPED" : "never");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    double secs = 20; int quality = -1, lanes = -1, block = 512, rate = 48000, core = -1;
    std::string only, stream, label = "tune";
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--seconds") secs = std::atof(next());
        else if (a == "--quality") quality = std::atoi(next());
        else if (a == "--lanes") lanes = std::atoi(next());
        else if (a == "--block") block = std::atoi(next());
        else if (a == "--rate") rate = std::atoi(next());
        else if (a == "--only") only = next();
        else if (a == "--core") core = std::atoi(next());
        else if (a == "--stream") stream = next();
        else if (a == "--label") label = next();
        else { std::fprintf(stderr, "usage: pocket_filter_timing [--seconds N] [--quality 0|1] [--lanes 1..3] [--block N] [--rate N] [--only dry|1|2|3] [--core N]\n"); return 2; }
    }
#if defined(__linux__)
    if (core >= 0) { cpu_set_t m; CPU_ZERO(&m); CPU_SET(core, &m); sched_setaffinity(0, sizeof m, &m); }
#endif
#if defined(__aarch64__)
    if (quality < 0) quality = 0;
    if (lanes < 0) lanes = 1;   // the console's default on the handheld
#else
    if (quality < 0) quality = 1;
    if (lanes < 0) lanes = 3;
#endif
    EmberLaneFilters hook;
    std::string err;
    hook.init(rate, quality, err);
    for (int t = 1; t <= 8; ++t) { int32_t rows[24] = {}; rows[0] = rows[8] = rows[16] = t; hook.prepare(rows); }
    if (!hook.wait_ready()) { std::fprintf(stderr, "the filter scripts did not compile: %s\n", hook.errors().c_str()); return 3; }
    if (!stream.empty()) return run_stream(stream, label, secs > 0 ? std::min(secs, 30.0) : 10.0, lanes, block, rate, hook);
    std::printf("pocket_filter_timing: %.0f s per scenario, block %d, rate %d, quality %d, at most %d lanes, lane filters ready in %.1f ms\n",
                secs, block, rate, quality, lanes, hook.init_ms());
    std::printf("%-22s %8s %8s %8s %9s %10s  %s\n", "scenario", "avg %", "median %", "p99 %", "max ms", ">50% calls", "safety cut");
    const struct { const char* name; const char* key; int lanes_on; bool filt; } sc[] = {
        {"dry (no filter)", "dry", 0, false}, {"1 lane (bass)", "1", 1, true}, {"2 lanes (+lead)", "2", 2, true}, {"3 lanes (+arp)", "3", 3, true}};
    for (const auto& c : sc) {
        if (!only.empty() && only != c.key) continue;
        const Result r = run(c.lanes_on, quality, lanes, secs, block, rate, c.filt, hook);
        std::printf("%-22s %8.2f %8.2f %8.2f %9.3f %10d  %s\n", c.name, r.avg, r.med, r.p99, r.max_ms, r.over_half,
                    r.cut ? ("TRIPPED at " + std::to_string(r.cut_at_s) + " s").c_str() : "never");
        std::fflush(stdout);
    }
    std::printf("(percent of the audio time of one callback: 100 would be a callback that takes its whole buffer; the unit is one core)\n");
    return 0;
}
