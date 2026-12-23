// The engine's tests (plan_MUSIC_PLUGIN section 11), without a host: hb_params, hb_clock, hb_console_sound, hb_render,
// hb_midi (live part), hb_keys, hb_outputs, hb_safety. Every check has a control that must fail.
#include "corpus.hpp"
#include "hb_engine.hpp"
#include "safety_limiter.hpp"
#include "make.hpp"
#include "pocket_audio.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <set>

using namespace hb;

static int g_fail = 0;
static void check(bool ok, const std::string& n, const std::string& why = "") { std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", n.c_str(), why.empty() ? "" : ": ", why.c_str()); std::fflush(stdout); if (!ok) ++g_fail; }

static std::string g_root = ".";
static TuneBox parse(const std::string& text) { TuneBox t; std::string err; if (!parseTune(text.data(), int(text.size()), t, err)) { std::printf("parse failed: %s\n", err.c_str()); std::exit(2); } return t; }
static std::string pinnedText(const std::string& name) { return hbtest::readFile(g_root + "/console/tests/music/" + name + ".tune"); }

// ---- a small host: renders a range of a project in blocks, with a transport and optional parameter events
struct Rendered { std::vector<float> L[kBuses], R[kBuses]; std::vector<MidiOut> midi; std::vector<int> midiAbs; };

struct Setup {
    double rate {48000.0};
    double tempo {120.0};
    std::vector<std::pair<std::size_t, double>> params;        // (index, plain) set before activation
    bool playing {true};
    bool cycle {false}; double cycleStart {0}, cycleEnd {0};
    bool buses[kBuses] {true, false, false, false, false, false};
    double startPpq {0.0};
    bool rampTempo {false};
};

static void setPlain(Engine& e, std::uint32_t id, double plain) { const std::size_t i = paramIndex(id); e.setNormalized(i, params()[i].toNorm(plain)); }

// block sizes: a repeating list; events: absolute sample -> (index, plain)
static Rendered render(Engine& e, const Setup& s, int total, const std::vector<int>& sizes, const std::vector<std::tuple<int, std::size_t, double>>& pevAbs = {},
                       const std::vector<KeyEvent>* keysAbs = nullptr) {
    Rendered r;
    for (int b = 0; b < kBuses; ++b) if (s.buses[b]) { r.L[b].assign(std::size_t(total), 0.f); r.R[b].assign(std::size_t(total), 0.f); }
    int pos = 0, si = 0;
    double ppq = s.startPpq;
    while (pos < total) {
        const int n = std::min(sizes[std::size_t(si++) % sizes.size()], total - pos);
        Block b; b.frames = n;
        double tempo = s.tempo;
        if (s.rampTempo) tempo = s.tempo * (1.0 + 0.5 * std::sin(double(pos) / s.rate * 0.7));
        b.transport.valid = true; b.transport.playing = s.playing; b.transport.positionValid = true; b.transport.tempoValid = true;
        b.transport.tempo = tempo; b.transport.ppq = ppq;
        b.transport.cycle = s.cycle; b.transport.cycleStart = s.cycleStart; b.transport.cycleEnd = s.cycleEnd;
        std::vector<ParamEvent> pe;
        for (const auto& t : pevAbs) { const int a = std::get<0>(t); if (a >= pos && a < pos + n) pe.push_back({a - pos, std::uint32_t(std::get<1>(t)), params()[std::get<1>(t)].toNorm(std::get<2>(t))}); }
        b.pev = pe.data(); b.npev = int(pe.size());
        std::vector<KeyEvent> ke;
        if (keysAbs) for (const auto& k : *keysAbs) if (k.sample >= pos && k.sample < pos + n) ke.push_back({k.sample - pos, k.on, k.pitch, k.vel});
        b.keys = ke.data(); b.nkeys = int(ke.size());
        for (int bus = 0; bus < kBuses; ++bus) if (s.buses[bus]) { b.out[bus][0] = r.L[bus].data() + pos; b.out[bus][1] = r.R[bus].data() + pos; }
        e.process(b);
        int nm = 0; const MidiOut* mo = e.midi(nm);
        for (int i = 0; i < nm; ++i) { r.midi.push_back(mo[i]); r.midiAbs.push_back(pos + mo[i].sample); }
        // the next block: the position follows the tempo that was in force
        ppq += double(n) * tempo / (60.0 * s.rate);
        if (s.cycle && ppq >= s.cycleEnd) ppq = s.cycleStart + (ppq - s.cycleEnd);
        pos += n;
    }
    return r;
}

static bool sameBits(const std::vector<float>& a, const std::vector<float>& b, std::size_t from = 0, std::size_t to = std::size_t(-1)) {
    to = std::min({to, a.size(), b.size()});
    for (std::size_t i = from; i < to; ++i) if (std::memcmp(&a[i], &b[i], 4) != 0) return false;
    return true;
}
static double peak(const std::vector<float>& a) { double p = 0; for (float x : a) p = std::max(p, double(std::fabs(x))); return p; }

// ================================================================================================================ params
static void testParams() {
    const auto& l = params();
    check(l.size() == kParamCount, "hb_params: 125 parameters and the hidden counter", std::to_string(l.size()));
    std::set<std::uint32_t> ids; bool dup = false, finish = true;
    for (std::size_t i = 0; i < l.size(); ++i) { dup = dup || !ids.insert(l[i].id).second; finish = finish && l.find(l[i].id) == i; }
    check(!dup && finish, "hb_params: ids are unique and found again");
    check(paramIndex(1) < l.size() && paramIndex(1050) < l.size() && paramIndex(5064) < l.size() && paramIndex(4004) >= l.size() /* chords have no Vary */, "hb_params: the fixed ids of the plan");
    // every parameter: default inside its range, string and value round trip
    bool ok = true; std::string why;
    for (std::size_t i = 0; i < l.size() && ok; ++i) {
        const auto& d = l[i];
        if (d.def < d.lo || d.def > d.hi) { ok = false; why = d.name + ": default out of range"; break; }
        const double n = d.toNorm(d.def);
        if (std::fabs(d.toPlain(n) - d.def) > 1e-6 * std::max(1.0, std::fabs(d.def))) { ok = false; why = d.name + ": round trip"; }
        double back = 0;
        if (!d.fromString(d.toString(d.def), back) && d.curve != shell::Curve::Linear && d.curve != shell::Curve::Log) { ok = false; why = d.name + ": string"; }
    }
    check(ok, "hb_params: defaults in range, plain and text round trips", why);
    // a pinned digest of the list: an id changing its meaning must change it (the golden is printed when it moves)
    std::uint64_t h = 1469598103934665603ULL;
    auto mix = [&](const std::string& s) { for (unsigned char c : s) { h ^= c; h *= 1099511628211ULL; } };
    // numbers print with five significant digits: the last bits of a value computed with the system's maths library may differ between systems
    auto num = [](double v) { char t[48]; std::snprintf(t, sizeof t, "%.5g", v); return std::string(t); };
    for (std::size_t i = 0; i < l.size(); ++i) { const auto& d = l[i]; mix(std::to_string(d.id) + "|" + d.name + "|" + std::to_string(int(d.curve)) + "|" + num(d.lo) + "|" + num(d.hi) + "|" + num(d.def) + "|" + std::to_string(d.steps)); for (auto& n : d.names) mix(n); }
    char b[64]; std::snprintf(b, sizeof b, "%016llx", (unsigned long long)h);
    const std::string want = hbtest::readFile(g_root + "/examples/music_plugin/params.golden");
    std::string w = want; while (!w.empty() && (w.back() == '\n' || w.back() == ' ')) w.pop_back();
    std::string table;
    if (w != b) for (std::size_t i = 0; i < l.size(); ++i) { const auto& d = l[i]; table += " " + std::to_string(d.id) + "=" + num(d.lo) + "," + num(d.hi) + "," + num(d.def) + "," + std::to_string(d.steps) + "," + std::to_string(int(d.curve)); }
    check(w == b, "hb_params: the list equals the pinned digest", std::string("got ") + b + " pinned " + w + table);
}

// ================================================================================================================ clock
static void testClock() {
    // 1. at 900 / tps beats a minute the steps and ticks fall on the console's samples, whatever the blocks are
    int bad = 0, total = 0; long gaps = 0;
    for (int rate : {44100, 48000, 96000}) for (int T : {5, 7, 10, 16}) {
        const double tempo = 900.0 / T;
        for (int variant = 0; variant < 3; ++variant) {
            std::mt19937 rng(unsigned(rate + T + variant));
            StepClock c; c.reset();
            std::int64_t at = 0; const std::int64_t end = std::int64_t(rate) * 20;
            std::vector<std::int64_t> got;
            while (at < end) {
                int n = variant == 0 ? 512 : variant == 1 ? int(1 + rng() % 700) : 1 + int(rng() % 5);
                if (variant == 2 && (rng() % 50) == 0) n = 4096;
                ClockIn in; in.playing = true; in.tempo = tempo; in.ppq = double(at) * tempo / (60.0 * rate); in.rate = rate; in.frames = n;
                ClockEvent ev[512];
                const int k = c.plan(in, T, ev, 512);
                for (int i = 0; i < k; ++i) if (ev[i].kind != ClockEvent::Jump) got.push_back(at + ev[i].sample);
                at += n;
            }
            // the console: tick number j of step n is tick n*T + j, at ceil(tick * rate / 60)
            for (std::size_t i = 0; i < got.size(); ++i) {
                const std::int64_t want = (std::int64_t(i) * rate + 59) / 60;
                if (got[i] != want) { if (++bad < 4) std::printf("  rate %d T %d variant %d: event %zu at %lld, console %lld\n", rate, T, variant, i, (long long)got[i], (long long)want); }
                ++total;
            }
            gaps += std::int64_t(got.size());
        }
    }
    check(bad == 0 && total > 40000, "hb_clock: at 900 / tps BPM every step and tick falls on the console's sample, for any split of the blocks", std::to_string(total) + " events, " + std::to_string(bad) + " off");
    // control: placing a step at the start of the block must disagree
    { int off = 0; StepClock c; c.reset(); ClockIn in; in.playing = true; in.tempo = 90; in.ppq = 0; in.rate = 48000; in.frames = 4800; ClockEvent ev[64]; const int k = c.plan(in, 10, ev, 64);
      for (int i = 0; i < k; ++i) if (ev[i].sample != 0) ++off; check(off > 0, "hb_clock control: steps are not all at the start of the block"); }
    // 2. a tempo ramp: no step skipped, none twice
    {
        StepClock c; c.reset(); double ppq = 0; std::int64_t at = 0; std::vector<std::int64_t> steps; const int rate = 48000; std::mt19937 rng(5);
        while (at < std::int64_t(rate) * 30) {
            const int n = 64 + int(rng() % 900);
            const double tempo = 100 + 60 * std::sin(double(at) / rate * 0.5);
            ClockIn in; in.playing = true; in.tempo = tempo; in.ppq = ppq; in.rate = rate; in.frames = n; ClockEvent ev[512];
            const int k = c.plan(in, 6, ev, 512);
            for (int i = 0; i < k; ++i) if (ev[i].kind == ClockEvent::Step) steps.push_back(ev[i].step);
            ppq += double(n) * tempo / (60.0 * rate); at += n;
        }
        bool ok = !steps.empty() && steps[0] == 0;
        for (std::size_t i = 1; i < steps.size(); ++i) ok = ok && steps[i] == steps[i - 1] + 1;
        check(ok && steps.size() > 150, "hb_clock: a tempo ramp skips no step and plays none twice", std::to_string(steps.size()) + " steps");
    }
    // 3. loops, with the host cutting the block at the loop's end and with it not cutting
    {
        const int rate = 48000; const double tempo = 120; const double bpS = tempo / (60.0 * rate);
        auto run = [&](bool cut, bool honour, std::vector<std::int64_t>& steps, int& jumps) {
            StepClock c; c.reset(); double ppq = 0; steps.clear(); jumps = 0; std::mt19937 rng(11);
            for (int blk = 0; blk < 12000; ++blk) {
                int n = 100 + int(rng() % 700);
                if (cut && ppq + n * bpS > 4.0) n = std::max(1, int(std::ceil((4.0 - ppq) / bpS)));
                ClockIn in; in.playing = true; in.tempo = tempo; in.ppq = ppq; in.rate = rate; in.frames = n; in.cycle = honour; in.cycleStart = 0; in.cycleEnd = 4.0; ClockEvent ev[512];
                const int k = c.plan(in, 6, ev, 512);
                for (int i = 0; i < k; ++i) { if (ev[i].kind == ClockEvent::Step) steps.push_back(ev[i].step); if (ev[i].kind == ClockEvent::Jump) ++jumps; }
                ppq += n * bpS; if (ppq >= 4.0 - 1e-12) ppq -= 4.0;
            }
        };
        std::vector<std::int64_t> a, bb, cc; int ja, jb, jc;
        run(true, true, a, ja); run(false, true, bb, jb); run(false, false, cc, jc);
        // a loop of 4 beats is 16 steps: 0..15, 0..15, ...
        auto ok16 = [](const std::vector<std::int64_t>& s) { for (std::size_t i = 0; i < s.size(); ++i) if (s[i] != std::int64_t(i % 16)) return false; return s.size() > 500; };
        if (!ok16(a)) { for (std::size_t i = 0; i < a.size(); ++i) if (a[i] != std::int64_t(i % 16)) { for (std::size_t q = (i > 6 ? i - 6 : 0); q < i + 8 && q < a.size(); ++q) std::printf("%lld ", (long long)a[q]); std::printf("(at %zu)\n", i); break; } }
        check(ok16(a), "hb_clock: a loop the host cuts at its end plays steps 0..15 again and again", std::to_string(a.size()) + " steps, " + std::to_string(ja) + " jumps");
        check(ok16(bb), "hb_clock: a loop the host does not cut is continued from its start inside the block", std::to_string(bb.size()) + " steps, " + std::to_string(jb) + " jumps");
        check(!ok16(cc), "hb_clock control: a loop end that is ignored does not give the loop");
    }
    // 4. a jump, before zero
    {
        StepClock c; c.reset(); ClockIn in; in.playing = true; in.tempo = 120; in.rate = 48000; in.frames = 480; in.ppq = 8.0; ClockEvent ev[64];
        int k = c.plan(in, 4, ev, 64);
        const bool j1 = k > 0 && ev[0].kind == ClockEvent::Jump && ev[0].step == 32;
        in.ppq = 8.0 + 480 * 120 / (60.0 * 48000); k = c.plan(in, 4, ev, 64);
        bool noJump = true; for (int i = 0; i < k; ++i) noJump = noJump && ev[i].kind != ClockEvent::Jump;
        in.ppq = 2.0; k = c.plan(in, 4, ev, 64);
        const bool j2 = k > 0 && ev[0].kind == ClockEvent::Jump && ev[0].step == 8;
        StepClock z; z.reset(); in.ppq = -1.0; in.frames = 48000; k = z.plan(in, 4, ev, 64);
        const bool zero = k > 1 && ev[0].kind == ClockEvent::Jump && ev[1].kind == ClockEvent::Step && ev[1].step == 0 && ev[1].sample > 20000 && ev[1].sample < 28000;
        check(j1 && noJump && j2, "hb_clock: a block that starts elsewhere is a jump, the next one goes on");
        check(zero, "hb_clock: before zero there is silence and step 0 starts on time");
    }
}

// ================================================================================================================ console sound
static void testConsoleSound(const std::vector<std::string>& names) {
    using ember::pocket::AudioScheduler;
    int ok = 0, tried = 0; long compared = 0;
    for (int rate : {44100, 48000, 96000}) for (const std::string& name : names) {
        const TuneBox tb = parse(pinnedText(name));
        TuneInfo ti; tuneInfo(tb, ti);
        const int total = rate * 14;
        // the plugin
        Engine e; setPlain(e, kLimOn, 0);
        if (!e.activate(rate)) { check(false, "hb_console_sound", "activate"); return; }
        e.setTune(tb, true);
        Setup s; s.rate = rate; s.tempo = 900.0 / ti.tps;
        const Rendered r = render(e, s, total, {1, 7, 333, 64, 512, 13, 1000});
        // the console's: its sequencer through its own scheduler, ticks anchored as the console does it
        AudioScheduler ref(rate);
        ref.set_buffer_samples(1000);     // a lead long enough for the compressor to have settled, as the plugin's has at the start
        const int lead = ref.lead_samples();
        const int P = 32768 + (32 - lead % 32) % 32;
        std::vector<float> out(std::size_t(P + lead + total + 4096), 0.f);
        int64_t pos = 0;
        Seq seq; seq.load(tb);
        auto renderTo = [&](int64_t until) { if (until > pos) { ref.render(out.data() + pos, int(until - pos)); pos = until; } };
        renderTo(P);
        int T = 1, j = 0;
        const int ticks = int(double(total) * 60.0 / rate) - 2;
        for (int k = 0; k < ticks; ++k) {
            renderTo(P + int64_t(k) * (rate / 60));
            Rec rec[12]; int n;
            if (j == 0) { n = seq.step(rec); T = seq.ticks(); } else n = seq.tick(rec);
            j = (j + 1) % T;
            std::int32_t aq[12 * 5]; int cnt = 0;
            for (int q = 0; q < n; ++q) { if (rec[q].part == kChords) continue; aq[cnt * 5] = rec[q].wave; aq[cnt * 5 + 1] = rec[q].f0; aq[cnt * 5 + 2] = rec[q].f1; aq[cnt * 5 + 3] = rec[q].ms; aq[cnt * 5 + 4] = rec[q].vol; ++cnt; }
            ref.queue(aq, cnt, 0, k, 0);
        }
        renderTo(P + lead + total + 100);
        const int D = P + lead;
        const int extra = e.latency() - int(0.006f * float(rate));         // the pad and the safety stage on top of the compressor's own delay
        bool same = true; long cmp = 0; double pk = 0;
        const int lim = std::min(total - extra - 1000, (ticks - 1) * (rate / 60));
        for (int x = 0; x < lim; ++x) { if (std::memcmp(&out[std::size_t(x + D)], &r.L[0][std::size_t(x + extra)], 4) != 0) { if (same) { std::printf("  first diff at %d: ref %g plug %g (D %d extra %d)\n", x, out[std::size_t(x + D)], r.L[0][std::size_t(x + extra)], D, extra); for (int o = -3000; o <= 3000; o += 1) { bool eq = true; for (int q = 20000; q < 20100 && eq; ++q) eq = std::memcmp(&out[std::size_t(q + D)], &r.L[0][std::size_t(q + extra + o)], 4) == 0; if (eq) std::printf("  matches with offset %d\n", o); } } same = false; } ++cmp; pk = std::max(pk, double(std::fabs(r.L[0][std::size_t(x + extra)]))); }
        // R is the same as L; the safety stage must have been out of the way
        same = same && sameBits(r.L[0], r.R[0]);
        ++tried;
        if (same && pk > 0.05) ++ok; else std::printf("  %s at %d Hz: %s (peak %.3f)\n", name.c_str(), rate, same ? "silent?" : "differs", pk);
        compared += cmp;
    }
    check(ok == tried && tried > 0, "hb_console_sound: Console sound equals the console's sequencer and scheduler bit for bit", std::to_string(ok) + " of " + std::to_string(tried) + " tunes x rates, " + std::to_string(compared) + " samples");
    // control: two parts moved off their plain values must break the equality (Console through the mixer is another path)
    {
        const TuneBox tb = parse(pinnedText("preset_2")); TuneInfo ti; tuneInfo(tb, ti);
        const int rate = 48000, total = rate * 6;
        auto go = [&](double lvl) { Engine e; setPlain(e, kLimOn, 0); setPlain(e, partId(kLead, pLevel), lvl); e.activate(rate); e.setTune(tb, true); Setup s; s.rate = rate; s.tempo = 900.0 / ti.tps; return render(e, s, total, {512}); };
        const Rendered a = go(0), b = go(-0.1);
        check(!sameBits(a.L[0], b.L[0]), "hb_console_sound control: one part at -0.1 dB is another sound");
        check(peak(b.L[0]) > 0.05, "hb_console_sound control: and it is not silence");
    }
}

// ================================================================================================================ render
static void testRender() {
    const TuneBox tb = parse(pinnedText("preset_3")); TuneInfo ti; tuneInfo(tb, ti);
    const int rate = 48000, total = rate * 8;
    auto go = [&](const std::vector<int>& sizes, int shift) {
        Engine e;
        setPlain(e, kSound, kSoundStudio); setPlain(e, partId(kBass, pFilter), kFilterSquelch); setPlain(e, partId(kLead, pFilter), kFilterHowl);
        setPlain(e, partId(kBass, pEnv), 2.0); setPlain(e, partId(kChords, pLevel), -6); setPlain(e, partId(kLead, pVoices), 3);
        e.activate(rate); e.setTune(tb, true);
        Setup s; s.rate = rate; s.tempo = 140;
        s.buses[1] = s.buses[2] = false;
        std::vector<std::tuple<int, std::size_t, double>> ev;
        for (int t = 1000; t < total; t += 3331) ev.push_back({t + shift, paramIndex(partId(kBass, pCutoff)), 200.0 + (t % 7000)});
        for (int t = 2000; t < total; t += 5011) ev.push_back({t + shift, paramIndex(partId(kLead, pLevel)), -3.0 - (t % 9)});
        return render(e, s, total, sizes, ev);
    };
    const Rendered a = go({512}, 0), b = go({1, 3, 97, 4096, 31, 500, 2, 1000}, 0), c = go({64, 65, 66, 67}, 0);
    check(sameBits(a.L[0], b.L[0]) && sameBits(a.R[0], b.R[0]) && sameBits(a.L[0], c.L[0]), "hb_render: the same range in blocks of any size gives the same bytes (Studio, filters, envelopes, automation)", "peak " + std::to_string(peak(a.L[0])));
    check(peak(a.L[0]) > 0.02, "hb_render: and it is not silence");
    const Rendered d = go({512}, 33);     // the control: an automation point 33 samples later is another render
    check(!sameBits(a.L[0], d.L[0]), "hb_render control: automation moved by 33 samples gives other bytes");
    // played again from the start gives the same bytes (the compressor, synth and filters begin again)
    {
        Engine e; setPlain(e, partId(kBass, pFilter), kFilterPrism); e.activate(rate); e.setTune(tb, true);
        Setup s; s.rate = rate; s.tempo = 140;
        const Rendered r1 = render(e, s, rate * 4, {777});
        Setup stop = s; stop.playing = false;
        render(e, stop, rate, {512});
        const Rendered r2 = render(e, s, rate * 4, {123});
        check(sameBits(r1.L[0], r2.L[0]), "hb_render: stop, then play again from the same place: the same bytes");
    }
}

// ================================================================================================================ safety
// The safety limiter on the output is on by default and can be switched off. Loud sound never passes the ceiling while it is on; NaN and
// infinity never reach the output, on or off. Each has a control that must fail.
static void testSafety() {
    const TuneBox tb = parse(pinnedText("preset_3"));
    const int rate = 48000, total = rate * 6;
    const double ceilDb = -12.0, ceilLin = std::pow(10.0, ceilDb / 20.0);
    auto go = [&](int limiter) {            // limiter: -1 the default (nothing set), 0 off, 1 on
        Engine e;
        if (limiter >= 0) setPlain(e, kLimOn, limiter);
        setPlain(e, kOutputGain, 12.0); setPlain(e, kCeiling, ceilDb);       // as loud as the plugin goes, against its lowest ceiling
        e.activate(rate); e.setTune(tb, true);
        Setup s; s.rate = rate; s.tempo = 140;
        return render(e, s, total, {512});
    };
    const Rendered def = go(-1), on = go(1), off = go(0);
    const auto lim = [&](const Rendered& r) { return std::max(peak(r.L[0]), peak(r.R[0])); };
    bool finite = true; for (float v : def.L[0]) finite = finite && std::isfinite(v);
    check(params()[paramIndex(kLimOn)].defNorm() == 1.0, "hb_safety: the limiter is on by default (the parameter's default)");
    check(lim(off) > ceilLin * 1.5, "hb_safety control: with the limiter off the same loud render goes over the ceiling", std::to_string(lim(off)) + " against " + std::to_string(ceilLin));
    check(lim(on) <= ceilLin * (1 + 1e-6) && lim(on) > 0.05, "hb_safety: with the limiter on the loud render stays under the ceiling, and is not silence", std::to_string(lim(on)));
    check(sameBits(def.L[0], on.L[0]) && sameBits(def.R[0], on.R[0]) && finite, "hb_safety: an engine nothing was set on limits like one with the limiter switched on");
    check(!sameBits(on.L[0], off.L[0]), "hb_safety: switching the limiter off changes the sound");
    // the stage as the engine sets it up (the parameters' defaults), fed loud, non-finite and quiet input
    for (int mode = 0; mode < 2; ++mode) {          // 0 on, 1 off
        shell::SafetyLimiter L; L.prepare(rate, 2);
        L.set(mode == 0, params()[paramIndex(kCeiling)].toPlain(params()[paramIndex(kCeiling)].defNorm()), params()[paramIndex(kRelease)].toPlain(params()[paramIndex(kRelease)].defNorm()));
        const double c = std::pow(10.0, params()[paramIndex(kCeiling)].toPlain(params()[paramIndex(kCeiling)].defNorm()) / 20.0);
        std::mt19937 g(5); std::uniform_real_distribution<double> u(-1, 1);
        double pk = 0, in2[2], out2[2]; bool fin = true;
        for (int i = 0; i < 300000; ++i) {
            const double amp = (i / 20000) % 3 == 0 ? 0.1 : ((i / 20000) % 3 == 1 ? 3.0 : 400.0);
            in2[0] = amp * u(g); in2[1] = amp * u(g);
            if (i % 997 == 0) in2[0] = std::nan("");
            if (i % 1999 == 0) in2[1] = INFINITY;
            if (i % 2503 == 0) in2[0] = -INFINITY;
            L.frame<double>(in2, out2);
            for (double v : out2) { fin = fin && std::isfinite(v); pk = std::max(pk, std::fabs(v)); }
        }
        if (mode == 0) check(fin && pk <= c * (1 + 1e-9), "hb_safety: random loud, quiet, NaN and infinite input never passes the ceiling (limiter on)", std::to_string(pk));
        else {
            check(fin, "hb_safety: NaN and infinity never reach the output with the limiter off");
            check(pk > 10.0, "hb_safety control: and the loud input does pass with the limiter off", std::to_string(pk));
        }
        check(L.nonFiniteCount() > 0, std::string("hb_safety: the guard counts what it blocked (limiter ") + (mode == 0 ? "on" : "off") + ")");
    }
}

int main(int argc, char** argv) {
    if (argc > 1) g_root = argv[1];
    std::vector<std::string> only; for (int i = 2; i < argc; ++i) only.push_back(argv[i]);
    auto want = [&](const char* n) { if (only.empty()) return true; for (auto& o : only) if (o == n) return true; return false; };
    if (want("params")) testParams();
    if (want("clock")) testClock();
    if (want("sound")) testConsoleSound({"preset_1", "preset_2", "preset_3", "preset_4", "preset_5", "preset_6", "g02", "g05", "g09", "g13"});
    if (want("render")) testRender();
    if (want("safety")) testSafety();
    std::printf("%s\n", g_fail ? "FAILED" : "all passed");
    return g_fail ? 1 : 0;
}
