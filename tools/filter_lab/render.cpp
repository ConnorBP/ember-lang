// filter_lab render: a saw bass line through one filter with a slow cutoff sweep, written as a float WAV for
// listening (the stage's listening renders; convert with `ffmpeg -i x.wav -c:a libvorbis -q:a 6 x.ogg`).
// The saw is additive and band-limited (harmonics stop below 0.45 fs), so any aliasing you hear is the filter's.
#include "lab.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace flab {

int cmd_render(int argc, char** argv) {
    if (argc < 1) return 2;
    const std::string script = argv[0];
    std::string out = "render.wav";
    double lo = 150, hi = 5000, seconds = 12, bpm = 112, gain = 0.5;
    std::int64_t rate = 48000;
    ParamMap pm;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--out") out = next();
        else if (a == "--rate") rate = std::atoll(next());
        else if (a == "--seconds") seconds = std::atof(next());
        else if (a == "--bpm") bpm = std::atof(next());
        else if (a == "--gain") gain = std::atof(next());
        else if (a == "--sweep") {
            const auto w = split(next(), ',');
            if (w.size() != 2 || !parse_double(w[0], lo) || !parse_double(w[1], hi)) { std::fputs("render: --sweep lo,hi\n", stderr); return 2; }
        } else if (a == "--param") {
            const std::string kv = next();
            const auto eq = kv.find('=');
            double v;
            if (eq == std::string::npos || !parse_double(kv.substr(eq + 1), v)) { std::fputs("render: --param NAME=VALUE\n", stderr); return 2; }
            pm[norm_key(kv.substr(0, eq))] = v;
        } else { std::fputs("render: unknown argument\n", stderr); return 2; }
    }
    Filter f;
    std::string err;
    if (!f.load(script, err)) { std::fprintf(stderr, "render: %s\n", err.c_str()); return 3; }
    const double fs = double(rate);
    const std::int64_t frames = std::int64_t(seconds * fs);
    // a 16-step bass pattern (Hz): root, octave jumps, fifth and minor third, one note per sixteenth, with rests
    const double pat[16] = {55.0, 55.0, 110.0, 55.0, 0.0, 55.0, 82.41, 55.0, 98.0, 55.0, 110.0, 0.0, 73.42, 55.0, 82.41, 65.41};
    const double step = 60.0 / bpm / 4.0 * fs;     // samples per sixteenth
    std::vector<double> in(std::size_t(frames), 0.0);
    double phase = 0;
    for (std::int64_t i = 0; i < frames; ++i) {
        const std::int64_t s = std::int64_t(double(i) / step);
        const double f0 = pat[s % 16];
        const double t = (double(i) - double(s) * step) / step;       // 0..1 within the step
        if (f0 <= 0) continue;
        double env = 1.0;
        if (t < 0.02) env = t / 0.02;                                  // attack
        else if (t > 0.8) env = std::max(0.0, 1.0 - (t - 0.8) / 0.2); // release
        else env = 1.0 - 0.3 * (t - 0.02) / 0.78;
        phase += f0 / fs;
        phase -= std::floor(phase);
        double v = 0;
        const int nh = int(0.45 * fs / f0);
        for (int h = 1; h <= nh; ++h) v += std::sin(2 * kPi * double(h) * phase) / double(h);
        in[std::size_t(i)] = double(float(gain * (2.0 / kPi) * v * env));
    }
    RunOpts o;
    o.rate = rate; o.channels = 1; o.block = 64;
    // a triangle sweep in pitch: lo -> hi -> lo over the render
    for (std::int64_t at = 64; at < frames; at += 64) {
        const double u = double(at) / double(frames);
        const double tri = u < 0.5 ? 2 * u : 2 - 2 * u;
        o.changes.push_back({at, "cutoff", lo * std::pow(hi / lo, tri)});
    }
    pm["cutoff"] = lo;
    RunResult rr = run_filter(f, in, frames, pm, o);
    if (!rr.ok) { std::fprintf(stderr, "render: %s\n", rr.err.c_str()); return 3; }
    double pk = 0;
    for (double v : rr.out) pk = std::max(pk, std::abs(v));
    const double scale = pk > 0.9 ? 0.9 / pk : 1.0;                    // keep the peak under 0.9, otherwise leave the level alone
    for (auto& v : rr.out) v *= scale;
    if (!write_wav_f32(out, rr.out, int(rate))) { std::fprintf(stderr, "render: cannot write %s\n", out.c_str()); return 3; }
    std::printf("render: %s peak %.3f%s -> %s\n", script.c_str(), pk, scale < 1 ? " (scaled to 0.9)" : "", out.c_str());
    return 0;
}

} // namespace flab
