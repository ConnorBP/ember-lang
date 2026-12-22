// fp_preset_test: the factory presets, played through the engine (no window, no host).
//   * every preset is finite, never louder than unity by more than 6 dB (pink noise and a saw), has no runaway, and decays
//     when the input stops (it must not ring or howl by itself)
//   * the presets sound different from one another: a 24-band spectrum of each, no two closer than a set distance
//   * the player's presets: write a file, read it back, every value equal; a hand-edited file reads; damaged files are skipped
//   * controls: a duplicated preset must be reported as not different; a +20 dB preset as too loud; a preset with the
//     resonance forced past threshold as not decaying
// The safety limiter is OFF for the measurements (it would hide a loud preset) and must not have tripped.
#include "filter_engine.hpp"
#include "filter_presets.hpp"

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <string>
#include <vector>

using namespace fp;

static int g_fail = 0, g_pass = 0;
static void check(bool ok, const std::string& what, const std::string& detail = "") {
    if (ok) ++g_pass; else ++g_fail;
    std::printf("  %s %s%s%s\n", ok ? "ok  " : "FAIL", what.c_str(), detail.empty() ? "" : "  ", detail.c_str());
}

namespace {

constexpr double kSr = 48000.0;

struct Rng { std::uint64_t s {88172645463325252ULL}; double uni() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return double(s >> 11) / 9007199254740992.0 * 2.0 - 1.0; } };

std::vector<float> pinkNoise(int n, double rmsDb, std::uint64_t seed) {
    Rng r; r.s ^= seed * 0x9E3779B97F4A7C15ULL;
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    std::vector<float> v(static_cast<std::size_t>(n));
    double sum = 0;
    std::vector<double> t(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double w = r.uni();
        b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856; b4 = 0.55000 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.0168980;
        t[std::size_t(i)] = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362; b6 = w * 0.115926;
        sum += t[std::size_t(i)] * t[std::size_t(i)];
    }
    const double g = std::pow(10.0, rmsDb / 20.0) / std::sqrt(sum / n);
    for (int i = 0; i < n; ++i) v[std::size_t(i)] = float(t[std::size_t(i)] * g);
    return v;
}
std::vector<float> sawWave(int n, double hz, double rmsDb) {
    std::vector<float> v(static_cast<std::size_t>(n));
    const double g = std::pow(10.0, rmsDb / 20.0) * std::sqrt(3.0);       // a saw from -1 to 1 has an RMS of 1/sqrt(3)
    for (int i = 0; i < n; ++i) { double ph = std::fmod(hz * i / kSr, 1.0); v[std::size_t(i)] = float((2.0 * ph - 1.0) * g); }
    return v;
}

struct Run { std::vector<float> out; bool tripped {false}; bool finite {true}; };

// Plays `in` (mono, copied to both channels) and then `tail` seconds of silence through a fresh engine.
Run play(const std::vector<std::pair<std::uint32_t, double>>& setup, const std::vector<float>& in, int tailSamples) {
    Engine e;
    const auto& l = params();
    for (const auto& [id, plain] : setup) { const std::size_t i = paramIndex(id); if (i < l.size()) e.setNormalized(i, l[i].toNorm(plain)); }
    e.setNormalized(paramIndex(kLimOn), 0.0);          // the limiter would hide a loud preset
    Run r;
    if (!e.activate(kSr, 2)) { r.finite = false; return r; }
    const int total = int(in.size()) + tailSamples;
    std::vector<float> a(static_cast<std::size_t>(total), 0.0f), b, oa(static_cast<std::size_t>(total)), ob(static_cast<std::size_t>(total));
    std::copy(in.begin(), in.end(), a.begin());
    b = a;
    r.out.resize(std::size_t(total));
    for (int pos = 0; pos < total; pos += 480) {
        const int n = std::min(480, total - pos);
        const float* ip[2] = {a.data() + pos, b.data() + pos};
        float* op[2] = {oa.data() + pos, ob.data() + pos};
        e.process(ip, op, n);
    }
    for (int i = 0; i < total; ++i) { r.out[std::size_t(i)] = oa[std::size_t(i)]; if (!std::isfinite(oa[std::size_t(i)])) r.finite = false; }
    r.tripped = e.safetyTripped();
    return r;
}

double rmsDb(const std::vector<float>& v, int a, int b) {
    double s = 0; for (int i = a; i < b; ++i) s += double(v[std::size_t(i)]) * v[std::size_t(i)];
    return 10.0 * std::log10(std::max(1e-20, s / std::max(1, b - a)));
}
double peakAbs(const std::vector<float>& v, int a, int b) { double p = 0; for (int i = a; i < b; ++i) p = std::max(p, std::fabs(double(v[std::size_t(i)]))); return p; }

// 24 bands from 60 Hz to 16 kHz (third-octave-ish), in dB: Welch average of 4096-point Hann segments.
using Fingerprint = std::vector<double>;
void fft(std::vector<std::complex<double>>& x) {
    const std::size_t n = x.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) { std::size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(x[i], x[j]); }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2.0 * 3.14159265358979323846 / double(len);
        const std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1);
            for (std::size_t k = 0; k < len / 2; ++k) { auto u = x[i + k], v = x[i + k + len / 2] * w; x[i + k] = u + v; x[i + k + len / 2] = u - v; w *= wl; }
        }
    }
}
Fingerprint fingerprint(const std::vector<float>& y, int from, int to) {
    constexpr int N = 4096, kBands = 24;
    std::vector<double> power(N / 2, 0.0);
    int segs = 0;
    for (int s = from; s + N <= to; s += N / 2) {
        std::vector<std::complex<double>> x(N);
        for (int i = 0; i < N; ++i) x[std::size_t(i)] = double(y[std::size_t(s + i)]) * (0.5 - 0.5 * std::cos(2 * 3.14159265358979323846 * i / N));
        fft(x);
        for (int k = 0; k < N / 2; ++k) power[std::size_t(k)] += std::norm(x[std::size_t(k)]);
        ++segs;
    }
    Fingerprint f(kBands, -200.0);
    for (int b = 0; b < kBands; ++b) {
        const double lo = 60.0 * std::pow(16000.0 / 60.0, double(b) / kBands), hi = 60.0 * std::pow(16000.0 / 60.0, double(b + 1) / kBands);
        double sum = 0; int cnt = 0;
        for (int k = 1; k < N / 2; ++k) { const double hz = k * kSr / N; if (hz >= lo && hz < hi) { sum += power[std::size_t(k)]; ++cnt; } }
        if (cnt) f[std::size_t(b)] = 10.0 * std::log10(std::max(1e-30, sum / cnt / std::max(1, segs)));
    }
    return f;
}
double distance(const Fingerprint& a, const Fingerprint& b) {
    double s = 0; for (std::size_t i = 0; i < a.size(); ++i) { const double d = a[i] - b[i]; s += d * d; }
    return std::sqrt(s / double(a.size()));
}

struct Measure { double gainPink {0}, gainSaw {0}, peak {0}, tailDb {0}; bool finite {true}, tripped {false}; Fingerprint fp; };

Measure measure(const std::vector<std::pair<std::uint32_t, double>>& setup) {
    static const std::vector<float> pink = pinkNoise(int(kSr * 3), -18.0, 1), saw = sawWave(int(kSr * 3), 110.0, -18.0);
    Measure m;
    const int N = int(pink.size());
    Run r = play(setup, pink, int(kSr * 3));
    m.finite = r.finite; m.tripped = r.tripped;
    m.gainPink = rmsDb(r.out, N / 3, N) - rmsDb(pink, N / 3, N);
    m.peak = peakAbs(r.out, 0, N);
    m.tailDb = rmsDb(r.out, N + int(kSr * 2), N + int(kSr * 3));
    m.fp = fingerprint(r.out, N / 3, N);
    Run s = play(setup, saw, 0);
    m.finite = m.finite && s.finite; m.tripped = m.tripped || s.tripped;
    m.gainSaw = rmsDb(s.out, N / 3, N) - rmsDb(saw, N / 3, N);
    m.peak = std::max(m.peak, peakAbs(s.out, 0, N));
    return m;
}

std::vector<std::pair<std::uint32_t, double>> setupOf(const Preset& p) {
    const auto plain = presetPlain(p);
    std::vector<std::pair<std::uint32_t, double>> s;
    for (std::size_t i = 0; i < params().size(); ++i) if (!std::isnan(plain[i])) s.push_back({params()[i].id, plain[i]});
    return s;
}

struct Verdict { bool loud {false}, unstable {false}, ringing {false}; };
Verdict judge(const Measure& m) {
    Verdict v;
    v.loud = m.gainPink > 6.0 || m.gainSaw > 6.0;
    v.unstable = !m.finite || m.tripped || m.peak > 4.0;
    v.ringing = m.tailDb > -70.0;
    return v;
}

// the smallest distance from item i to any other
double nearest(const std::vector<Fingerprint>& all, std::size_t i) {
    double best = 1e9;
    for (std::size_t j = 0; j < all.size(); ++j) if (j != i) best = std::min(best, distance(all[i], all[j]));
    return best;
}

} // namespace

int main(int argc, char** argv) {
    bool quick = false;
    std::string only;
    for (int i = 1; i < argc; ++i) { const std::string a = argv[i]; if (a == "--quick") quick = true; else if (a == "--only" && i + 1 < argc) only = argv[++i]; }
    const auto& presets = factoryPresets();
    std::printf("factory presets: %zu\n", presets.size());
    check(presets.size() >= 24, "at least 24 factory presets");
    // names are unique and plain
    {
        bool uniq = true, plainNames = true;
        for (std::size_t i = 0; i < presets.size(); ++i) {
            for (std::size_t j = i + 1; j < presets.size(); ++j) if (presets[i].name == presets[j].name) uniq = false;
            if (presets[i].name.empty() || presets[i].name.size() > 17) plainNames = false;
        }
        check(uniq, "preset names are unique");
        check(plainNames, "preset names are 1 to 17 characters (they must fit the list)");
    }
    // every value of every preset is in range and names a covered parameter
    {
        bool ok = true;
        for (const auto& p : presets) for (const auto& v : p.v) {
            const std::size_t i = paramIndex(v.id);
            if (i >= params().size() || !presetCovers(v.id) || v.plain < params()[i].lo - 1e-9 || v.plain > params()[i].hi + 1e-9) { ok = false; std::printf("    bad value in %s\n", p.name.c_str()); }
        }
        check(ok, "every preset value is a covered parameter and inside its range");
    }

    std::vector<Measure> ms;
    std::vector<Fingerprint> fps;
    const std::size_t count = quick ? std::min<std::size_t>(presets.size(), 6) : presets.size();
    std::printf("  %-18s %8s %8s %7s %9s\n", "preset", "pink dB", "saw dB", "peak", "tail dB");
    for (std::size_t i = 0; i < count; ++i) {
        if (!only.empty() && only.find(presets[i].name) == std::string::npos) { ms.push_back(Measure()); ms.back().fp.assign(24, double(i)); fps.push_back(ms.back().fp); continue; }
        ms.push_back(measure(setupOf(presets[i])));
        fps.push_back(ms.back().fp);
        std::printf("  %-18s %+8.1f %+8.1f %7.2f %9.1f\n", presets[i].name.c_str(), ms[i].gainPink, ms[i].gainSaw, ms[i].peak, ms[i].tailDb);
    }
    int loud = 0, unstable = 0, ringing = 0;
    for (std::size_t i = 0; i < ms.size(); ++i) {
        const Verdict v = judge(ms[i]);
        if (v.loud) { ++loud; std::printf("    LOUD: %s\n", presets[i].name.c_str()); }
        if (v.unstable) { ++unstable; std::printf("    UNSTABLE: %s\n", presets[i].name.c_str()); }
        if (v.ringing) { ++ringing; std::printf("    RINGS ON: %s\n", presets[i].name.c_str()); }
    }
    check(loud == 0, "no preset is more than 6 dB louder than its input (pink noise and a saw, limiter off)");
    check(unstable == 0, "every preset stays finite, under 4.0 in level and the runaway guard never trips");
    check(ringing == 0, "every preset falls silent (below -70 dBFS) within 2 s of the input stopping");
    {
        double worst = 1e9; std::size_t wi = 0;
        for (std::size_t i = 0; i < fps.size(); ++i) { const double d = nearest(fps, i); if (d < worst) { worst = d; wi = i; } }
        std::printf("  closest pair: %s, distance %.2f dB RMS over 24 bands\n", presets[wi].name.c_str(), worst);
        check(worst >= 1.5, "the presets sound different from one another: no two within 1.5 dB RMS over 24 bands", std::to_string(worst));
    }
    // controls: each check must be able to fail
    {
        std::vector<Fingerprint> dup = fps; dup.push_back(fps[0]);
        check(nearest(dup, dup.size() - 1) < 1e-9, "control: a duplicated preset is at distance 0, so the distinctness test would catch it");
        auto s = setupOf(presets[0]); for (auto& kv : s) if (kv.first == kOutput) kv.second = 12.0; s.push_back({slotId(0, kLevel), 12.0});
        s.push_back({kOutput, 12.0});
        const Measure loudM = measure(s);
        check(judge(loudM).loud, "control: a preset with +24 dB of gain is reported as too loud", std::to_string(loudM.gainPink) + " dB");
        // resonance past the threshold with the input stopping: it must ring on
        auto r = setupOf(presets[0]); for (auto& kv : r) if (kv.first == slotId(0, kReso)) kv.second = 110.0;
        const Measure ring = measure(r);
        check(judge(ring).ringing, "control: Howl with resonance 110% keeps ringing after the input stops, so the decay test would catch it", std::to_string(ring.tailDb) + " dB");
    }

    // the player's presets: a file round trip, a hand-edited file, damaged files
    {
        namespace fs = std::filesystem;
        char tmpl[] = "/tmp/fp_preset_XXXXXX";
        std::string dir;
#if defined(_WIN32)
        dir = (fs::temp_directory_path() / "fp_preset_test").string();
        fs::create_directories(dir);
#else
        dir = mkdtemp(tmpl) ? tmpl : "/tmp";
#endif
        const auto& l = params();
        // a made-up state: every covered parameter at a value from a simple generator
        std::vector<double> plain(l.size(), std::nan(""));
        Rng r;
        for (std::size_t i = 0; i < l.size(); ++i) if (presetCovers(l[i].id)) plain[i] = l[i].toPlain(0.5 + 0.5 * r.uni());
        const std::string name = saveUserPreset(dir, plain, "");
        check(name == "MINE 01", "a first save is named MINE 01", name);
        check(saveUserPreset(dir, plain, "") == "MINE 02", "the next free name is used (MINE 02)");
        check(saveUserPreset(dir, plain, "Fat Pad") == "Fat Pad", "a chosen name is kept");
        auto user = loadUserPresets(dir);
        check(user.size() == 3, "three saved presets are found in the folder", std::to_string(user.size()));
        bool same = false;
        for (const auto& u : user) if (u.name == "Fat Pad") { same = presetMatches(presetPlain(u), plain); }
        check(same, "a saved preset reads back with every parameter equal");
        // exactness, not just "close": every value within 1e-6 of the normalised range
        double worst = 0;
        for (const auto& u : user) if (u.name == "Fat Pad") { const auto back = presetPlain(u); for (std::size_t i = 0; i < l.size(); ++i) if (!std::isnan(plain[i])) worst = std::max(worst, std::fabs(l[i].toNorm(back[i]) - l[i].toNorm(plain[i]))); }
        check(worst < 1e-6, "the round trip loses less than 1e-6 of any parameter's range", std::to_string(worst));
        // control: a changed value must be seen as different
        auto changed = plain; for (std::size_t i = 0; i < l.size(); ++i) if (l[i].id == slotId(0, kCutoff)) changed[i] = l[i].toPlain(l[i].toNorm(plain[i]) > 0.5 ? 0.1 : 0.9);
        check(!presetMatches(plain, changed), "control: a preset with a different cutoff does not match");
        // a hand-written file
        {
            Preset p; std::string err;
            const bool ok = presetFromText("# mine\nname = Hand Made\nA Filter = Prism\nA Cutoff = 1.5k\nA Resonance = 40 %\nA Prism Mode = Band\nsome other = 3\nMix = 80\n", p, &err);
            double cut = 0, mode = -1, filt = -1;
            for (auto& v : p.v) { if (v.id == slotId(0, kCutoff)) cut = v.plain; if (v.id == slotId(0, kPrismMode)) mode = v.plain; if (v.id == slotId(0, kFilter)) filt = v.plain; }
            check(ok && p.name == "Hand Made" && std::fabs(cut - 1500.0) < 1e-9 && mode == 1 && filt == kFilterPrism, "a hand-written preset (units, list names, an unknown line) reads", err);
        }
        {
            Preset p; std::string err;
            check(!presetFromText("A Cutoff = 100\n", p, &err), "a file with no name line is refused", err);
            check(!presetFromText("name = x\nA Cutoff = banana\n", p, &err), "a value that is not a number is refused, naming its line", err);
            check(!presetFromText("name = x\nthis is not a line\n", p, &err), "a line with no '=' is refused", err);
        }
        {   // a damaged file in the folder is skipped, the rest still load
            std::ofstream(dir + "/presets/bad.txt") << "name = Broken\nA Cutoff = ??\n";
            check(loadUserPresets(dir).size() == 3, "a damaged preset file is skipped, the others still load");
        }
        check(loadUserPresets(dir + "/nothing_here").empty(), "a folder that does not exist gives an empty list");
        check(saveUserPreset("", plain, "x").empty(), "no folder: a save reports failure");
        std::printf("  (scratch folder: %s)\n", dir.c_str());
    }
    std::printf("fp_preset_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
