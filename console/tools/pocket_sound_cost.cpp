// pocket_sound_cost: what the sound thread's own work costs, part by part, for the sound of a real game; and the sound itself as a file.
// No screen, no audio device. It plays a dump of console_run --audio FILE --audio-mix (records, filter table and mix table of every tick) through the
// real AudioScheduler and the real Ember filters, in callbacks of --block samples, exactly as the console feeds them.
//
//   pocket_sound_cost DUMP.txt [--label NAME] [--seconds N] [--quality 0|1] [--lanes 1..3] [--block 512] [--rate 48000] [--core N]
//                     [--rounds N]     the same seconds N times, the middle round counts (default 3)
//                     [--out FILE]     one round only, no times: the samples as raw 32-bit floats (mono)
//                     [--out-pcm FILE] the same as 16-bit samples
//                     [--script FILE]  things that happen between two ticks, one a line: "TICK mute", "TICK unmute", "TICK clear" (a game change),
//                                      "TICK pause MS" (the device stops), "TICK gain G" (the player's loudness)
//                     [--once]         one round, for counting instructions
//                     [--raw]          with --out: without the master compressor (it can answer a difference in the last digit with one of 0.01 dB for a moment)
//
// One line: "COST label ms_per_s=.. voices=.. lanes=.. reverb=.. glue=.. master=.. blocks=N worst_ms=.. late=N". Every figure is milliseconds of one core for one
// second of sound; lanes/reverb/glue are measured around the scripts, master is the difference to a run without the master compressor, voices the rest.
// The defaults are the handheld's: quality 0, one lane. Exit 0 when the dump could be read.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "pocket_filters.hpp"

#if defined(__linux__)
#include <sched.h>
#endif

using ember::pocket::AudioScheduler;
using ember::pocket::EmberLaneFilters;
using ember::pocket::LaneHook;

namespace {

using Clock = std::chrono::steady_clock;
int64_t now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count(); }
int64_t fixed_clock(void*) { static int64_t t = 0; return ++t; }   // the safety cut never trips: the same sound on every machine

// The real filters with a clock around each script.
struct TimedHook final : LaneHook {
    EmberLaneFilters& f;
    bool timed;
    int64_t lanes_ns = 0, reverb_ns = 0, glue_ns = 0;
    TimedHook(EmberLaneFilters& r, bool t) : f(r), timed(t) {}
    void prepare(const int32_t* rows) override { f.prepare(rows); }
    bool available(int lane, int type) const override { return f.available(lane, type); }
    void start(int lane, const int32_t* s, double hz, bool re) override { f.start(lane, s, hz, re); }
    void process(int lane, float* b, int n) override { const int64_t t = timed ? now_ns() : 0; f.process(lane, b, n); if (timed) lanes_ns += now_ns() - t; }
    void reset() override { f.reset(); }
    void glue_reset() override { f.glue_reset(); }
    bool reverb_available() const override { return f.reverb_available(); }
    bool glue_available() const override { return f.glue_available(); }
    bool pad_detune() const override { return f.pad_detune(); }
    void reverb_process(const float* in, float* out, int n, int size, int damp) override { const int64_t t = timed ? now_ns() : 0; f.reverb_process(in, out, n, size, damp); if (timed) reverb_ns += now_ns() - t; }
    void glue_process(float* b, int n, int preset, int mix, int amt, int rel, uint32_t trig) override { const int64_t t = timed ? now_ns() : 0; f.glue_process(b, n, preset, mix, amt, rel, trig); if (timed) glue_ns += now_ns() - t; }
};

struct Tick { std::vector<int32_t> cart, music; int32_t flt[24] = {}, mix[16] = {}; bool has_f = false, has_x = false; };

bool load_dump(const std::string& path, std::vector<Tick>& out) {
    std::FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return false;
    char line[640];
    auto at = [&](int t) -> Tick& { if (t >= int(out.size())) out.resize(size_t(t) + 1); return out[size_t(t)]; };
    while (std::fgets(line, sizeof line, f)) {
        if (line[0] == 'F' || line[0] == 'X') {
            char* p = line + 2;
            const int t = int(std::strtol(p, &p, 10)), want = line[0] == 'F' ? 24 : 16;
            if (t < 1) continue;
            Tick& k = at(t);
            int32_t* v = line[0] == 'F' ? k.flt : k.mix;
            for (int n = 0; *p == ',' && n < want; ++n) v[n] = int32_t(std::strtol(p + 1, &p, 10));
            (line[0] == 'F' ? k.has_f : k.has_x) = true;
            continue;
        }
        int t, v[5]; char kind;
        if (std::sscanf(line, "%d,%d,%d,%d,%d,%d,%c", &t, &v[0], &v[1], &v[2], &v[3], &v[4], &kind) != 7 || t < 1) continue;
        Tick& k = at(t);
        auto& to = kind == 'M' ? k.music : k.cart;
        to.insert(to.end(), v, v + 5);
    }
    std::fclose(f);
    return true;
}

struct Event { int tick = 0; std::string what; double value = 0; };
bool load_script(const std::string& path, std::vector<Event>& out) {
    std::FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return false;
    char line[200], what[32];
    while (std::fgets(line, sizeof line, f)) {
        Event e; double v = 0;
        const int n = std::sscanf(line, "%d %31s %lf", &e.tick, what, &v);
        if (n < 2) continue;
        e.what = what; e.value = v;
        out.push_back(e);
    }
    std::fclose(f);
    return true;
}

struct Cost { double total = 0, lanes = 0, reverb = 0, glue = 0, worst_ms = 0; int blocks = 0, late = 0; };

// One round over the dump. `out`: where the samples go (then the clock of the safety cut stands still and nothing is timed).
Cost play(const std::vector<Tick>& ticks, const std::vector<Event>& script, double secs, int block, int rate, int lanes, bool master, EmberLaneFilters& filters, std::vector<float>* out) {
    filters.reset();
    auto sp = std::make_unique<AudioScheduler>(rate);
    AudioScheduler& s = *sp;
    TimedHook hook(filters, out == nullptr);
    s.set_buffer_samples(block);
    s.set_master_stage(master);
    s.set_lane_hook(&hook, lanes);
    s.set_clock_for_test(&fixed_clock, nullptr);
    std::vector<float> buf(size_t(block), 0.0f);
    const int calls = int(secs * rate / block);
    const double budget_ns = double(block) * 1e9 / double(rate);
    int32_t flt[24] = {}, mix[16] = {};
    std::vector<int32_t> recs;
    size_t ev = 0;
    int tick = 1, paused = 0;
    Cost c;
    int64_t sum = 0;
    for (int k = 0; k < calls; ++k) {
        while (tick < int(ticks.size()) && int64_t(tick - 1) * rate / 60 <= int64_t(k) * block) {
            for (; ev < script.size() && script[ev].tick <= tick; ++ev) {
                const Event& e = script[ev];
                if (e.what == "mute") s.muted.store(true);
                else if (e.what == "unmute") s.muted.store(false);
                else if (e.what == "clear") s.clear_voices();
                else if (e.what == "gain") s.user_gain.store(float(e.value));
                else if (e.what == "pause") paused = int(e.value * rate / 1000.0 / block);
            }
            const Tick& t = ticks[size_t(tick)];
            if (t.has_f) std::memcpy(flt, t.flt, sizeof flt);
            if (t.has_x) std::memcpy(mix, t.mix, sizeof mix);
            recs = t.cart;
            recs.insert(recs.end(), t.music.begin(), t.music.end());
            s.queue(recs.data(), int(recs.size() / 5), int(t.cart.size() / 5), tick, 0, flt, mix);
            ++tick;
        }
        if (paused > 0) { --paused; if (out) out->insert(out->end(), size_t(block), 0.0f); continue; }
        s.note_callback(block, int64_t(double(k) * budget_ns));
        const int64_t t0 = out ? 0 : now_ns();
        s.render(buf.data(), block);
        if (out) { out->insert(out->end(), buf.begin(), buf.end()); continue; }
        const int64_t dt = now_ns() - t0;
        sum += dt;
        c.worst_ms = std::max(c.worst_ms, double(dt) / 1e6);
        if (double(dt) > budget_ns) ++c.late;
        ++c.blocks;
    }
    const double per_s = 1e-6 / (double(calls) * block / rate);
    c.total = double(sum) * per_s; c.lanes = double(hook.lanes_ns) * per_s; c.reverb = double(hook.reverb_ns) * per_s; c.glue = double(hook.glue_ns) * per_s;
    return c;
}

}  // namespace

int main(int argc, char** argv) {
    double secs = 0; int quality = 0, lanes = 1, block = 512, rate = 48000, core = -1, rounds = 3;
    bool once = false, raw = false;
    std::string dump, label = "tune", out, out_pcm, script;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--seconds") secs = std::atof(next());
        else if (a == "--quality") quality = std::atoi(next());
        else if (a == "--lanes") lanes = std::atoi(next());
        else if (a == "--block") block = std::clamp(std::atoi(next()), 16, 8192);
        else if (a == "--rate") rate = std::atoi(next());
        else if (a == "--core") core = std::atoi(next());
        else if (a == "--rounds") rounds = std::max(1, std::atoi(next()));
        else if (a == "--label") label = next();
        else if (a == "--out") out = next();
        else if (a == "--out-pcm") out_pcm = next();
        else if (a == "--script") script = next();
        else if (a == "--once") once = true;
        else if (a == "--raw") raw = true;
        else if (!a.empty() && a[0] != '-' && dump.empty()) dump = a;
        else { std::fprintf(stderr, "pocket_sound_cost: unknown argument %s\n", a.c_str()); return 2; }
    }
#if defined(__linux__)
    if (core >= 0) { cpu_set_t m; CPU_ZERO(&m); CPU_SET(core, &m); sched_setaffinity(0, sizeof m, &m); }
#endif
    std::vector<Tick> ticks;
    std::vector<Event> events;
    if (dump.empty() || !load_dump(dump, ticks) || ticks.size() < 2) { std::fprintf(stderr, "pocket_sound_cost: no sound in %s\n", dump.c_str()); return 2; }
    if (!script.empty() && !load_script(script, events)) { std::fprintf(stderr, "pocket_sound_cost: cannot read %s\n", script.c_str()); return 2; }
    if (secs <= 0) secs = double(ticks.size()) / 60.0 + 1.0;
    EmberLaneFilters filters;
    std::string err;
    if (!filters.init(rate, quality, err)) { std::fprintf(stderr, "pocket_sound_cost: %s\n", err.c_str()); return 3; }
    if (!out.empty() || !out_pcm.empty()) {
        std::vector<float> pcm;
        play(ticks, events, secs, block, rate, lanes, !raw, filters, &pcm);
        bool ok = true;
        if (!out.empty()) { std::FILE* f = std::fopen(out.c_str(), "wb"); ok = f && std::fwrite(pcm.data(), 4, pcm.size(), f) == pcm.size(); if (f) ok = std::fclose(f) == 0 && ok; }
        if (!out_pcm.empty()) {
            std::vector<int16_t> s16(pcm.size());
            for (size_t i = 0; i < pcm.size(); ++i) s16[i] = int16_t(std::lround(std::clamp(pcm[i], -1.0f, 1.0f) * 32767.0f));
            std::FILE* f = std::fopen(out_pcm.c_str(), "wb"); ok = f && std::fwrite(s16.data(), 2, s16.size(), f) == s16.size() && ok; if (f) ok = std::fclose(f) == 0 && ok;
        }
        if (!ok) { std::fprintf(stderr, "pocket_sound_cost: cannot write the samples\n"); return 1; }
        std::printf("SOUND %s samples=%zu rate=%d dead=%d\n", label.c_str(), pcm.size(), rate, filters.dead_count());
        return 0;
    }
    if (once) { const Cost c = play(ticks, events, secs, block, rate, lanes, true, filters, nullptr); std::printf("ONCE %s ms_per_s=%.3f blocks=%d\n", label.c_str(), c.total, c.blocks); return 0; }
    std::vector<Cost> full, bare;
    for (int r = 0; r < rounds; ++r) {
        full.push_back(play(ticks, events, secs, block, rate, lanes, true, filters, nullptr));
        bare.push_back(play(ticks, events, secs, block, rate, lanes, false, filters, nullptr));
    }
    auto by_total = [](const Cost& a, const Cost& b) { return a.total < b.total; };
    std::sort(full.begin(), full.end(), by_total);
    std::sort(bare.begin(), bare.end(), by_total);
    const Cost &c = full[full.size() / 2], &b = bare[bare.size() / 2];
    const double master = std::max(0.0, c.total - b.total);
    std::printf("COST %-22s ms_per_s=%.2f voices=%.2f lanes=%.2f reverb=%.2f glue=%.2f master=%.2f blocks=%d worst_ms=%.3f late=%d\n", label.c_str(), c.total,
                std::max(0.0, c.total - c.lanes - c.reverb - c.glue - master), c.lanes, c.reverb, c.glue, master, c.blocks, c.worst_ms, c.late);
    return 0;
}
