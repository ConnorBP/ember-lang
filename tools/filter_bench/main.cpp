// filter_bench: how much CPU an Ember filter script costs, measured the way the VST wrapper runs it.
//
// Each filter is compiled with EmberVst3::ProcessPlan::compileSingleScript (the wrapper's own JIT path) and run block by
// block over a fixed test signal. For every filter, at Quality 0 and 1, with 1 and 3 instances (one per lane; each has its
// own globals), it prints ns per sample, the share of one core at 48 kHz (median and p99 over 512-frame blocks), and an
// FNV-1a hash of the f32 output so a speed-up can be shown to leave the sound bit-identical. A C++ biquad is the baseline.
//
//   filter_bench                                  all scripts/*_vst.ember (next to the binary), 2 seconds a row
//   filter_bench --script f.ember --quality 1 --lanes 3 --seconds 5
//   filter_bench --script f.ember --quality 1 --frames 16384      fixed length, no timing, prints the hash (for qemu counts)
//   filter_bench --baseline                       only the C++ biquad rows
//
// Rows: filter, quality, lanes, total ns per sample over all lanes (median, p99), % of one core at the given rate, hash.
#include "audio_pipeline.hpp"
#include "denormal_guard.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Opt {
    std::vector<std::string> scripts;
    std::string dir;
    int quality = -1;          // -1 = both
    int lanes = -1;            // -1 = 1 and 3
    double seconds = 2.0;
    std::int64_t frames = 0;   // fixed-length mode
    std::int64_t block = 512;
    std::int64_t rate = 48000;
    bool baseline_only = false;
    bool no_baseline = false;
};

std::uint64_t fnv(std::uint64_t h, const void* p, std::size_t n) {
    const unsigned char* b = static_cast<const unsigned char*>(p);
    for (std::size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}

// Test signal: a band-limited-ish saw bass line plus noise, deterministic, f32. Lane k is offset in time so the lanes differ.
std::vector<float> make_signal(std::int64_t n, int lane, std::int64_t rate) {
    std::vector<float> s;
    s.resize(std::size_t(n));
    std::uint32_t rng = 12345u + std::uint32_t(lane) * 7919u;
    double ph = 0.1 * lane;
    const double pat[8] = {55.0, 55.0, 110.0, 82.41, 98.0, 55.0, 73.42, 65.41};
    const std::int64_t step = rate / 8;
    for (std::int64_t i = 0; i < n; ++i) {
        const double f0 = pat[((i / step) + lane) % 8];
        ph += f0 / double(rate);
        ph -= std::floor(ph);
        rng = rng * 1664525u + 1013904223u;
        const double noise = (double(rng >> 8) / 8388608.0 - 1.0) * 0.02;
        s[std::size_t(i)] = float(0.4 * (2.0 * ph - 1.0) + noise);
    }
    return s;
}

struct Lane {
    std::unique_ptr<EmberVst3::ProcessPlan> plan;
    std::vector<float> params;
    std::vector<float> in, out;
};

bool setup_lanes(const std::string& path, int quality, int lanes, std::int64_t frames, std::int64_t rate,
                 std::vector<Lane>& L, std::string& name, std::string& err) {
    const std::string src = EmberVst3::readTextFile(path);
    if (src.empty()) { err = "cannot read " + path; return false; }
    L.clear();
    L.resize(std::size_t(lanes));
    for (int k = 0; k < lanes; ++k) {
        Lane& l = L[std::size_t(k)];
        l.plan = EmberVst3::ProcessPlan::compileSingleScript(src, path, 8192, 2, err);
        if (!l.plan) return false;
        name = l.plan->meta.name;
        int maxid = -1;
        for (const auto& p : l.plan->params) maxid = std::max<int>(maxid, int(p.id));
        l.params.assign(std::size_t(maxid + 1), 0.0f);
        for (const auto& p : l.plan->params) {
            float v = p.default_value;
            const std::string t = p.title;
            // a working point, not the defaults: open-ish cutoff, some resonance and drive
            if (t == "Cutoff") v = 1200.0f;
            else if (t == "Resonance") v = 0.5f;
            else if (t == "Drive") v = 0.3f;
            else if (t == "Quality") v = float(quality);
            l.params[std::size_t(p.id)] = v;
        }
        l.in = make_signal(frames, k, rate);
        l.out.assign(std::size_t(frames), 0.0f);
    }
    return true;
}

bool run_block(Lane& l, std::int64_t off, std::int64_t n, std::int64_t rate, std::int64_t total) {
    float* inp[1] = {l.in.data() + off};
    float* outp[1] = {l.out.data() + off};
    ember::ext_audio::AudioContext ctx;
    ctx.sample_rate = rate;
    ctx.block_size = n;
    ctx.num_input_channels = 1;
    ctx.num_output_channels = 1;
    ctx.input_buffer_ptr = reinterpret_cast<std::int64_t>(inp);
    ctx.output_buffer_ptr = reinterpret_cast<std::int64_t>(outp);
    ctx.sample_precision = 32;
    ctx.parameter_count = static_cast<std::int64_t>(l.params.size());
    ctx.parameter_values_ptr = reinterpret_cast<std::int64_t>(l.params.data());
    (void)total;
    return l.plan->processF32(ctx, n, l.params.data(), l.params.size());
}

std::uint64_t hash_lanes(const std::vector<Lane>& L) {
    std::uint64_t h = 1469598103934665603ull;
    for (const auto& l : L) h = fnv(h, l.out.data(), l.out.size() * sizeof(float));
    return h;
}

double pct(std::vector<double>& v, double q) {
    std::sort(v.begin(), v.end());
    const std::size_t i = std::min(v.size() - 1, std::size_t(q * double(v.size())));
    return v[i];
}

void print_row(const char* name, int q, int lanes, double med_ns, double p99_ns, std::int64_t rate, std::uint64_t h) {
    const double budget = 1e9 / double(rate);   // ns per sample at the audio rate
    std::printf("%-10s q=%d lanes=%d  %9.1f ns/sample (p99 %9.1f)  %6.2f%% of one core (p99 %6.2f%%)  hash %016llx\n", name, q,
                lanes, med_ns, p99_ns, 100.0 * med_ns / budget, 100.0 * p99_ns / budget, (unsigned long long)h);
    std::fflush(stdout);
}

int bench_script(const Opt& o, const std::string& path, int quality, int lanes) {
    const std::int64_t frames = o.frames > 0 ? o.frames : std::int64_t(o.seconds * double(o.rate));
    std::vector<Lane> L;
    std::string name, err;
    if (!setup_lanes(path, quality, lanes, frames, o.rate, L, name, err)) {
        std::fprintf(stderr, "filter_bench: %s: %s\n", path.c_str(), err.c_str());
        return 3;
    }
    EmberVst3::ScopedDenormalDisabler ftz;
    std::vector<double> per_sample;
    for (std::int64_t off = 0; off < frames; off += o.block) {
        const std::int64_t n = std::min(o.block, frames - off);
        const auto t0 = Clock::now();
        for (auto& l : L) {
            if (!run_block(l, off, n, o.rate, frames)) { std::fprintf(stderr, "filter_bench: trap in %s\n", path.c_str()); return 3; }
        }
        const auto t1 = Clock::now();
        if (o.frames == 0 && n == o.block)
            per_sample.push_back(std::chrono::duration<double, std::nano>(t1 - t0).count() / double(n));
    }
    const std::uint64_t h = hash_lanes(L);
    if (o.frames > 0) {
        std::printf("%-10s q=%d lanes=%d frames=%lld hash %016llx\n", name.c_str(), quality, lanes, (long long)frames,
                    (unsigned long long)h);
        return 0;
    }
    // skip the first fifth: the code is cold and the parameter smoothers are settling
    const std::size_t skip = per_sample.size() / 5;
    std::vector<double> v(per_sample.begin() + std::ptrdiff_t(skip), per_sample.end());
    const double med = pct(v, 0.5), p99 = pct(v, 0.99);
    print_row(name.c_str(), quality, lanes, med, p99, o.rate, h);
    return 0;
}

// Baseline: a C++ RBJ low-pass biquad (double state, f32 in and out), same blocks, same timing, 1 and 3 instances.
struct Biquad {
    double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
    void set(double fc, double q, double fs) {
        const double w = 2.0 * 3.14159265358979323846 * fc / fs, c = std::cos(w), al = std::sin(w) / (2.0 * q);
        const double a0 = 1.0 + al;
        b0 = (1.0 - c) * 0.5 / a0; b1 = (1.0 - c) / a0; b2 = b0; a1 = -2.0 * c / a0; a2 = (1.0 - al) / a0;
    }
    void process(const float* in, float* out, std::int64_t n) {
        for (std::int64_t i = 0; i < n; ++i) {
            const double x = double(in[i]);
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            out[i] = float(y);
        }
    }
};

int bench_baseline(const Opt& o, int lanes) {
    const std::int64_t frames = o.frames > 0 ? o.frames : std::int64_t(o.seconds * double(o.rate));
    std::vector<std::vector<float>> in, out;
    std::vector<Biquad> bq;
    bq.resize(std::size_t(lanes));
    for (int k = 0; k < lanes; ++k) {
        in.push_back(make_signal(frames, k, o.rate));
        out.emplace_back(std::size_t(frames), 0.0f);
        bq[std::size_t(k)].set(1200.0, 0.9, double(o.rate));
    }
    EmberVst3::ScopedDenormalDisabler ftz;
    std::vector<double> per_sample;
    for (std::int64_t off = 0; off < frames; off += o.block) {
        const std::int64_t n = std::min(o.block, frames - off);
        const auto t0 = Clock::now();
        for (int k = 0; k < lanes; ++k) bq[std::size_t(k)].process(in[std::size_t(k)].data() + off, out[std::size_t(k)].data() + off, n);
        const auto t1 = Clock::now();
        if (o.frames == 0 && n == o.block) per_sample.push_back(std::chrono::duration<double, std::nano>(t1 - t0).count() / double(n));
    }
    std::uint64_t h = 1469598103934665603ull;
    for (auto& v : out) h = fnv(h, v.data(), v.size() * sizeof(float));
    if (o.frames > 0) { std::printf("%-10s q=- lanes=%d frames=%lld hash %016llx\n", "c++biquad", lanes, (long long)frames, (unsigned long long)h); return 0; }
    const std::size_t skip = per_sample.size() / 5;
    std::vector<double> v(per_sample.begin() + std::ptrdiff_t(skip), per_sample.end());
    const double med = pct(v, 0.5), p99 = pct(v, 0.99), budget = 1e9 / double(o.rate);
    std::printf("%-10s q=- lanes=%d  %9.1f ns/sample (p99 %9.1f)  %6.2f%% of one core (p99 %6.2f%%)  hash %016llx\n", "c++biquad", lanes,
                med, p99, 100.0 * med / budget, 100.0 * p99 / budget, (unsigned long long)h);
    return 0;
}

std::vector<std::string> list_scripts(const std::string& dir) {
    std::vector<std::string> v;
    if (DIR* d = opendir(dir.c_str())) {
        while (const dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() > 6 && n.compare(n.size() - 6, 6, ".ember") == 0) v.push_back(dir + "/" + n);
        }
        closedir(d);
    }
    std::sort(v.begin(), v.end());
    return v;
}

} // namespace

int main(int argc, char** argv) {
    Opt o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--script") o.scripts.push_back(next());
        else if (a == "--dir") o.dir = next();
        else if (a == "--quality") o.quality = std::atoi(next());
        else if (a == "--lanes") o.lanes = std::atoi(next());
        else if (a == "--seconds") o.seconds = std::atof(next());
        else if (a == "--frames") o.frames = std::atoll(next());
        else if (a == "--block") o.block = std::atoll(next());
        else if (a == "--rate") o.rate = std::atoll(next());
        else if (a == "--baseline") o.baseline_only = true;
        else if (a == "--no-baseline") o.no_baseline = true;
        else { std::fprintf(stderr, "filter_bench: unknown argument %s\n", a.c_str()); return 2; }
    }
    if (o.scripts.empty() && !o.baseline_only) {
        if (o.dir.empty()) {
            std::string self = argv[0];
            const auto sl = self.rfind('/');
            o.dir = (sl == std::string::npos ? std::string(".") : self.substr(0, sl)) + "/scripts";
        }
        o.scripts = list_scripts(o.dir);
        if (o.scripts.empty()) { std::fprintf(stderr, "filter_bench: no scripts in %s\n", o.dir.c_str()); return 2; }
    }
    int rc = 0;
    const int qs[2] = {0, 1};
    const int ls[2] = {1, 3};
    for (const auto& s : o.scripts)
        for (int q : qs) {
            if (o.quality >= 0 && q != o.quality) continue;
            for (int l : ls) {
                if (o.lanes > 0 && l != o.lanes) continue;
                rc |= bench_script(o, s, q, l);
            }
        }
    if (!o.no_baseline)
        for (int l : ls) {
            if (o.lanes > 0 && l != o.lanes) continue;
            rc |= bench_baseline(o, l);
        }
    return rc;
}
