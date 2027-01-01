// console/tools/pocket_audio_render.cpp - renders a console audio record stream (console/tools/audio_parity/
// record_stream.cjs or probe_stream.cjs JSON) offline, for the web-parity measurements of
// docs/planning/plan_NATIVE_AUDIO_PARITY.md. Host tool only; not built by CMake (no stamped input changes):
//   g++ -O2 -std=c++17 -Iconsole/native -Iconsole/tests -Iconsole/tools/audio_parity
//       console/tools/pocket_audio_render.cpp -o pocket_audio_render -lpthread   (one command line)
//
// Engines:
//   --engine native  today's synth: console/native/pocket_audio.hpp AudioScheduler(--rate), fed exactly as pocket_sdl.cpp
//                    AudioSynth does it: queue(records, count, music_from, tick, 0) once per tick at wall time
//                    pad + (tick - from)/60 s, render() in 512-frame callbacks every 512/rate s with
//                    note_callback(512, simulated ns). The output is shifted so its anchor (the first record's start
//                    frame: position + lead at the first queue) lands on the web render's start frame for that tick.
//   --engine port    (plain notes only: the web_port prototype masks field 0 to the wave and does not model HOLD/SLIDE, plan_MUSIC_SLIDE 9) the measurement prototype of the web port (audio_parity/web_port.hpp), with audio.js's default
//                    timing (each tick's records start at ceil128(T * sr) + 12 ms, as the offline web render) and
//                    switches back to native behaviour per element: --osc table|blep|naive, --noise web|lfsr,
//                    --env web|native, --level web|native, --master comp|clip|none, --no-tail, --no-krate,
//                    --no-quirks (plan section 3.7; noise then follows section 3.2), --noise-subsample.
// Modes:
//   render:        --stream S.json --out O.wav [--from T] [--to T] [--rate 44100] [--pad 0.1] [--tail 2.0] [--starts F.json]
//                  [--fq 0|1] [--dry] [--raw]   (native: the lane filters' quality, no filters, no compressor)
//                  writes 32-bit float, 2 channels: 0 = output, 1 = pre-master-stage tap (port; native: = output)
//   --verify-comp IN.wav   IN = a web_render.cjs "comp" render (ch0 Chromium's compressor output, ch1 its input):
//                  runs ch1 through the shipped dsp::Compressor and prints the residual against ch0
//   --verify-tap IN.wav    IN = a web stream render: runs its ch1 (audio.js's master, pre-compressor) through the
//                  shipped dsp::Compressor and prints the residual against ch0 (the compressor on real game audio)
//   --bench S.json [--engine native|port] [--seconds N]   CPU time per output frame, no output file
#include "pocket_audio.hpp"
#ifdef POCKET_RENDER_FILTERS
#include "pocket_filters.hpp"   // the lane filters (the CMake target pocket_audio_render defines this and links them)
#endif
#include "json_lite.hpp"
#include "web_port.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Tick {
    int tick = 0;
    int frame = 0;
    int music_from = 0;
    std::vector<int32_t> recs;
    std::vector<int32_t> filt;   // the 3 x 8 ec_audio_filters() table of this tick, when the stream has one
};

bool load_stream(const std::string& path, std::vector<Tick>& out, int& total_ticks) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    jl::Value doc;
    if (!jl::parse(ss.str(), doc)) return false;
    total_ticks = doc.at("ticks").i();
    const jl::Value& fl = doc.at("filters");
    const jl::Value& ev = doc.at("events");
    for (size_t i = 0; i < ev.size(); ++i) {
        const jl::Value& row = ev.at(i);
        Tick t;
        t.tick = row.at(size_t(0)).i();
        t.frame = row.at(size_t(1)).i();
        t.music_from = row.at(size_t(2)).i();
        for (size_t k = 3; k < row.size(); ++k) t.recs.push_back(int32_t(row.at(k).n));
        const std::string key = std::to_string(t.tick);
        if (fl.has(key)) for (size_t k = 0; k < fl.at(key).size(); ++k) t.filt.push_back(int32_t(fl.at(key).at(k).n));
        out.push_back(std::move(t));
    }
    return true;
}

bool write_wav(const std::string& path, const std::vector<float>& a, const std::vector<float>& b, int sr) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const uint32_t n = uint32_t(a.size()), bytes = n * 2 * 4;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f); u32(16); u16(3); u16(2); u32(uint32_t(sr)); u32(uint32_t(sr) * 8); u16(8); u16(32);
    std::fwrite("data", 1, 4, f); u32(bytes);
    for (uint32_t i = 0; i < n; ++i) { std::fwrite(&a[i], 4, 1, f); std::fwrite(&b[i], 4, 1, f); }
    std::fclose(f);
    return true;
}

bool read_wav2(const std::string& path, std::vector<float>& c0, std::vector<float>& c1, int& sr) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<char> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 44) return false;
    uint16_t fmt, ch;
    uint32_t rate;
    std::memcpy(&fmt, &d[20], 2);
    std::memcpy(&ch, &d[22], 2);
    std::memcpy(&rate, &d[24], 4);
    if (fmt != 3 || ch != 2) return false;
    sr = int(rate);
    const size_t n = (d.size() - 44) / 8;
    c0.resize(n); c1.resize(n);
    for (size_t i = 0; i < n; ++i) { std::memcpy(&c0[i], &d[44 + i * 8], 4); std::memcpy(&c1[i], &d[48 + i * 8], 4); }
    return true;
}

struct Args {
    std::string stream, out, verify_comp, verify_tap, bench;
    std::string engine = "native";
    std::string starts;     // --starts F.json: native, the start sample of every queued tick ([[tick, sample], ...], web-aligned)
    int from = 0, to = -1, rate = 44100;
    int fquality = 1;       // --fq 0|1: the lane filters' quality (the web uses 1; the handheld 0)
    bool dry = false;       // --dry: ignore the stream's filter table (every lane plays dry)
    bool raw = false;       // --raw: the master gain only, no compressor, so separately rendered lanes add up to the whole (mix measurements)
    double pad = 0.1, tail = 2.0, seconds = 0;
    webport::Options po;
};

int64_t ceil128(double frames) { return int64_t(std::ceil(frames / 128.0 - 1e-12)) * 128; }

// the web render's play frame (offline suspend, quantised up to 128) and start time (frames) for a tick
void web_times(const Args& a, int tick, int64_t& play, double& ts) {
    const double T = a.pad + double(tick - a.from) / 60.0;
    play = ceil128(T * a.rate);
    ts = (double(play) / a.rate + 0.012) * a.rate;
}

void render_port(const Args& a, const std::vector<Tick>& ticks, size_t len, std::vector<float>& out, std::vector<float>& tap,
                 int* steals) {
    webport::Synth syn;
    syn.init(a.rate, a.po);
    out.assign(len, 0.0f);
    tap.assign(len, 0.0f);
    size_t pos = 0;
    for (const Tick& t : ticks) {
        if (t.tick < a.from || (a.to >= 0 && t.tick >= a.to)) continue;
        int64_t play;
        double ts;
        web_times(a, t.tick, play, ts);
        if (play > int64_t(len)) break;
        syn.render(&out[pos], &tap[pos], int(play - int64_t(pos)));
        pos = size_t(play);
        for (size_t r = 0; r + 4 < t.recs.size(); r += 5) syn.note(t.recs[r] & 7, t.recs[r + 1], t.recs[r + 2], t.recs[r + 3], t.recs[r + 4], ts);
    }
    if (pos < len) syn.render(&out[pos], &tap[pos], int(len - pos));
    if (steals) *steals = syn.steals;
}

void render_native(const Args& a, const std::vector<Tick>& ticks, size_t len, std::vector<float>& out, int64_t* anchor_out) {
    ember::pocket::AudioScheduler sch(a.rate);   // the synth at the rendered rate, as the SDL frontend opens it
    sch.set_buffer_samples(512);
    if (a.raw) sch.set_master_stage(false);
#ifdef POCKET_RENDER_FILTERS
    ember::pocket::EmberLaneFilters lanes;
    bool any_filters = false;
    for (const Tick& t : ticks) if (!t.filt.empty()) any_filters = true;
    if (any_filters && !a.dry) {
        std::string err;
        lanes.init(a.rate, a.fquality, err);
        if (!lanes.wait_ready()) { std::fprintf(stderr, "the filter scripts did not compile: %s\n", lanes.errors().c_str()); std::exit(3); }
        sch.set_lane_hook(&lanes, 3);
        sch.set_clock_for_test([](void*) -> int64_t { static int64_t t = 0; return ++t; }, nullptr);   // never trips the safety cut: offline
    }
#endif
    std::vector<float> raw;
    raw.reserve(len + 4096);
    const double cb_s = 512.0 / a.rate;
    int64_t block = 0;
    int64_t anchor = -1, anchor_tick = 0;
    std::vector<std::pair<int, int64_t>> tstarts;
    float buf[512];
    auto render_until = [&](double wall) {
        while (double(block) * cb_s <= wall) {
            sch.note_callback(512, int64_t(double(block) * cb_s * 1e9));
            sch.render(buf, 512);
            raw.insert(raw.end(), buf, buf + 512);
            ++block;
        }
    };
    for (const Tick& t : ticks) {
        if (t.tick < a.from || (a.to >= 0 && t.tick >= a.to)) continue;
        const double wall = a.pad + double(t.tick - a.from) / 60.0;
        render_until(wall);
        const int n = int(t.recs.size() / 5);
        if (anchor < 0 && n > 0) {
            bool audible = false;
            for (int r = 0; r < n; ++r) if (t.recs[size_t(r) * 5 + 4] > 0) audible = true;
            if (audible) { anchor = sch.position() + sch.lead_samples(); anchor_tick = t.tick; }
        }
        sch.queue(t.recs.data(), n, std::min(t.music_from, n), t.tick, 0, t.filt.size() >= 24 && !a.dry ? t.filt.data() : nullptr);
        if (n > 0) tstarts.push_back({t.tick, sch.last_target_for_test() < 0 ? sch.position() : sch.last_target_for_test()});
    }
    render_until(double(len + 2048) / a.rate + 1.0);
    // shift so the anchor lands on the web start frame of the anchor tick
    int64_t play;
    double ts;
    web_times(a, int(anchor_tick), play, ts);
    const int64_t want = int64_t(std::ceil(ts - 1e-9));
    const int64_t shift = anchor < 0 ? 0 : want - anchor;
    out.assign(len, 0.0f);
    for (size_t i = 0; i < len; ++i) {
        const int64_t j = int64_t(i) - shift;
        if (j >= 0 && j < int64_t(raw.size())) out[i] = raw[size_t(j)];
    }
    if (anchor_out) *anchor_out = anchor < 0 ? -1 : anchor + shift;
    std::printf("notes pushed out while they sounded: %lld\n", (long long)sch.cut_notes_for_test());
    if (!a.starts.empty()) {
        std::ofstream f(a.starts);
        f << "[";
        for (size_t i = 0; i < tstarts.size(); ++i) f << (i ? "," : "") << "[" << tstarts[i].first << "," << (tstarts[i].second + shift) << "]";
        f << "]\n";
    }
}

int verify(const std::string& path, bool tap_mode) {
    std::vector<float> c0, c1;
    int sr = 0;
    if (!read_wav2(path, c0, c1, sr)) { std::fprintf(stderr, "cannot read %s (2-channel float WAV)\n", path.c_str()); return 2; }
    ember::pocket::dsp::Compressor c;   // the shipped compressor, not the web port's copy
    c.init(float(sr));
    double e2 = 0, s2 = 0, emax = 0;
    size_t imax = 0;
    for (size_t i = 0; i < c1.size(); ++i) {
        const float y = c.process(c1[i]);
        const double e = double(y) - c0[i];
        e2 += e * e;
        s2 += double(c0[i]) * c0[i];
        if (std::fabs(e) > emax) { emax = std::fabs(e); imax = i; }
    }
    double peak = 0;
    for (float v : c0) peak = std::max(peak, double(std::fabs(v)));
    std::printf("%s: %s, %zu frames at %d Hz, makeup %.6f (%.3f dB), predelay %u frames\n", path.c_str(),
                tap_mode ? "master tap -> shipped dsp::Compressor vs Chromium output" : "input -> shipped dsp::Compressor vs Chromium",
                c1.size(), sr, c.makeup(), 20 * std::log10(c.makeup()), c.predelay());
    std::printf("  residual %.1f dB re signal (rms err %.3g, rms sig %.3g), max |err| %.3g at frame %zu (%.1f dB re peak %.3g)\n",
                10 * std::log10(e2 / std::max(1e-30, s2)), std::sqrt(e2 / c1.size()), std::sqrt(s2 / c1.size()), emax, imax,
                20 * std::log10(emax / std::max(1e-30, peak)), peak);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; ++i) {
        const std::string s = argv[i];
        auto need = [&]() -> std::string { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", s.c_str()); std::exit(2); } return argv[++i]; };
        if (s == "--stream") a.stream = need();
        else if (s == "--out") a.out = need();
        else if (s == "--engine") a.engine = need();
        else if (s == "--from") a.from = std::atoi(need().c_str());
        else if (s == "--to") a.to = std::atoi(need().c_str());
        else if (s == "--rate") a.rate = std::atoi(need().c_str());
        else if (s == "--pad") a.pad = std::atof(need().c_str());
        else if (s == "--tail") a.tail = std::atof(need().c_str());
        else if (s == "--starts") a.starts = need();
        else if (s == "--fq") a.fquality = std::atoi(need().c_str()) != 0;
        else if (s == "--dry") a.dry = true;
        else if (s == "--raw") a.raw = true;
        else if (s == "--seconds") a.seconds = std::atof(need().c_str());
        else if (s == "--verify-comp") a.verify_comp = need();
        else if (s == "--verify-tap") a.verify_tap = need();
        else if (s == "--bench") a.bench = need();
        else if (s == "--osc") { const std::string v = need(); a.po.osc = v == "naive" ? webport::Options::kNaive : v == "blep" ? webport::Options::kBlep : webport::Options::kTable; }
        else if (s == "--noise") a.po.noise_web = need() != "lfsr";
        else if (s == "--env") a.po.env_web = need() != "native";
        else if (s == "--level") a.po.level_web = need() != "native";
        else if (s == "--master") { const std::string v = need(); a.po.master = v == "clip" ? webport::Options::kClip : v == "none" ? webport::Options::kNone : webport::Options::kComp; }
        else if (s == "--no-tail") a.po.tail = false;
        else if (s == "--no-krate") a.po.krate = false;
        else if (s == "--no-quirks") a.po.quirks = false;
        else if (s == "--noise-subsample") a.po.noise_subsample = true;
        else if (s == "--volume") a.po.volume = std::atof(need().c_str());
        else { std::fprintf(stderr, "unknown argument %s\n", s.c_str()); return 2; }
    }
    if (!a.verify_comp.empty()) return verify(a.verify_comp, false);
    if (!a.verify_tap.empty()) return verify(a.verify_tap, true);
    if (!a.bench.empty()) a.stream = a.bench;
    std::vector<Tick> ticks;
    int total = 0;
    if (a.stream.empty() || !load_stream(a.stream, ticks, total)) { std::fprintf(stderr, "cannot read --stream %s\n", a.stream.c_str()); return 2; }
    const int to = a.to >= 0 ? a.to : total + 1;
    a.to = to;
    const size_t len = size_t(std::ceil((a.pad + double(to - a.from) / 60.0 + a.tail) * a.rate));
    if (!a.bench.empty()) {
        std::vector<float> out, tap;
        int64_t anchor = 0;
        const auto t0 = std::chrono::steady_clock::now();
        if (a.engine == "port") render_port(a, ticks, len, out, tap, nullptr);
        else render_native(a, ticks, len, out, &anchor);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("bench %s: %zu frames (%.1f s of audio) in %.3f s: %.1f ns/frame, %.3f%% of one core in real time\n",
                    a.engine.c_str(), len, double(len) / a.rate, s, s * 1e9 / double(len), 100.0 * s / (double(len) / a.rate));
        return 0;
    }
    if (a.out.empty()) { std::fprintf(stderr, "--out needed\n"); return 2; }
    std::vector<float> out, tap;
    int steals = 0;
    int64_t anchor = -1;
    if (a.engine == "port") render_port(a, ticks, len, out, tap, &steals);
    else { render_native(a, ticks, len, out, &anchor); tap = out; }
    if (!write_wav(a.out, out, tap, a.rate)) { std::fprintf(stderr, "cannot write %s\n", a.out.c_str()); return 1; }
    float peak = 0;
    double e = 0;
    for (float v : out) { peak = std::max(peak, std::fabs(v)); e += double(v) * v; }
    std::printf("%s: %s, ticks %d..%d, %zu frames, peak %.4f, rms %.5f%s\n", a.out.c_str(), a.engine.c_str(), a.from, to,
                len, peak, std::sqrt(e / double(len)), a.engine == "port" ? (", steals " + std::to_string(steals)).c_str() : "");
    return 0;
}
