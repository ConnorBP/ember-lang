// sound_compare: are two renderings of one tune the same to an ear? (raw 32-bit float mono files, pocket_sound_cost --out)
//   g++ -O2 -std=c++17 console/tools/sound_compare.cpp -o sound_compare      (the target sound_compare builds it too)
//   sound_compare A.f32 B.f32 [--rate 48000] [--label NAME] [--limit DB]     one line of figures; exit 1 when the largest difference is above DB (default -60)
//   sound_compare --selftest                                                  the controls: changes an ear hears must be found, those it cannot must pass
//
// The figures, all in decibels: peak = the largest single difference against the music's RMS level; diff = the RMS of the difference against the music's;
// worst = the same in the worst 50 ms that hold music; loud = the largest change of level of any 0.4 s; band = the largest change of any third of an octave
// that is not more than 60 dB below the strongest one. clicks = samples where B jumps away from a smooth line and A does not.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
using V = std::vector<float>;

bool read_f32(const std::string& p, V& v) {
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    float b[4096]; size_t n;
    while ((n = std::fread(b, 4, 4096, f)) > 0) v.insert(v.end(), b, b + n);
    std::fclose(f);
    return true;
}
double db(double r) { return r > 1e-20 ? 20 * std::log10(r) : -400.0; }

void fft(std::vector<std::complex<double>>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
    for (size_t len = 2; len <= n; len <<= 1) {
        const std::complex<double> wl = std::polar(1.0, -2 * 3.14159265358979323846 / double(len));
        for (size_t i = 0; i < n; i += len) { std::complex<double> w(1); for (size_t j = 0; j < len / 2; ++j) { const auto u = a[i + j], v = a[i + j + len / 2] * w; a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= wl; } }
    }
}
// the power in thirds of an octave from 25 Hz up, over the whole file
std::vector<double> bands(const V& x, int rate) {
    const size_t N = 4096;
    std::vector<double> pw(N / 2, 0.0);
    for (size_t o = 0; o + N <= x.size(); o += N / 2) {
        std::vector<std::complex<double>> a(N);
        for (size_t i = 0; i < N; ++i) a[i] = double(x[o + i]) * (0.5 - 0.5 * std::cos(2 * 3.14159265358979323846 * double(i) / double(N)));
        fft(a);
        for (size_t i = 0; i < N / 2; ++i) pw[i] += std::norm(a[i]);
    }
    std::vector<double> out;
    for (double f = 25; f < rate / 2.0; f *= std::pow(2.0, 1.0 / 3.0)) {
        double s = 0;
        for (size_t i = size_t(std::ceil(f * double(N) / rate)); i < N / 2 && double(i) * rate / double(N) < f * std::pow(2.0, 1.0 / 3.0); ++i) s += pw[i];
        out.push_back(s);
    }
    return out;
}
double rms(const V& x, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; ++i) s += double(x[i]) * x[i]; return b > a ? std::sqrt(s / double(b - a)) : 0.0; }
// how far sample i lies off the cubic through its four neighbours
double off_line(const V& x, size_t i) { return std::fabs(double(x[i]) - (4.0 * (double(x[i - 1]) + x[i + 1]) - (double(x[i - 2]) + x[i + 2])) / 6.0); }

struct Report { double peak = -400, diff = -400, worst = -400, loud = 0, band = 0, max_abs = 0; int clicks = 0; size_t at = 0; bool same = false, ok = true; };

Report compare(const V& a, const V& b, int rate, double limit) {
    Report r;
    const size_t n = std::min(a.size(), b.size());
    r.same = a.size() == b.size() && std::memcmp(a.data(), b.data(), n * 4) == 0;
    V d(n);
    bool finite = true;
    for (size_t i = 0; i < n; ++i) { d[i] = b[i] - a[i]; if (!std::isfinite(b[i])) finite = false; if (std::fabs(double(d[i])) > r.max_abs) { r.max_abs = std::fabs(double(d[i])); r.at = i; } }
    const double music = std::max(1e-9, rms(a, 0, n));
    r.peak = db(r.max_abs / music);
    r.diff = db(rms(d, 0, n) / music);
    const size_t w = size_t(rate / 20), l = size_t(rate * 2 / 5);
    for (size_t o = 0; o + w <= n; o += w) { const double m = rms(a, o, o + w); if (m > 1e-3) r.worst = std::max(r.worst, db(rms(d, o, o + w) / m)); }
    for (size_t o = 0; o + l <= n; o += l / 4) { const double x = rms(a, o, o + l), y = rms(b, o, o + l); if (x > 1e-3 || y > 1e-3) r.loud = std::max(r.loud, std::fabs(db(std::max(y, 1e-9) / std::max(x, 1e-9)))); }
    const auto p = bands(a, rate), q = bands(b, rate);
    const double top = p.empty() ? 0.0 : *std::max_element(p.begin(), p.end());
    for (size_t i = 0; i < p.size(); ++i) if (p[i] > top * 1e-6 || q[i] > top * 1e-6) r.band = std::max(r.band, std::fabs(db(std::sqrt(std::max(q[i], top * 1e-12) / std::max(p[i], top * 1e-12)))));
    for (size_t i = 2; i + 2 < n; ++i) if (off_line(b, i) > off_line(a, i) + 0.01) ++r.clicks;
    r.ok = finite && a.size() == b.size() && r.peak <= limit && r.clicks == 0 && r.loud < 0.1 && r.band < 0.5;
    return r;
}
void print(const char* label, const Report& r) {
    std::printf("CMP %-26s %s peak=%.1f diff=%.1f worst=%.1f loud=%.4f band=%.4f clicks=%d max=%.3g at=%zu%s\n", label, r.ok ? "ok  " : "DIFF", r.peak, r.diff, r.worst, r.loud, r.band, r.clicks, r.max_abs, r.at,
                r.same ? " (the same bits)" : "");
}

int selftest() {
    const int rate = 48000;
    V a(size_t(rate) * 4);
    double ph = 0;
    for (size_t i = 0; i < a.size(); ++i) { ph += (110.0 + 55.0 * double((i / 12000) % 4)) / rate; ph -= std::floor(ph); a[i] = float(0.15 * (std::sin(6.283185307 * ph) + 0.5 * std::sin(6.283185307 * 7 * ph))); }
    int bad = 0;
    auto want = [&](const char* name, const V& b, bool ok) { const Report r = compare(a, b, rate, -60); print(name, r); if (r.ok != ok) { std::printf("selftest: %s should %s\n", name, ok ? "pass" : "be found"); ++bad; } };
    want("same", a, true);
    { V b = a; for (size_t i = 0; i < b.size(); ++i) b[i] += float(2e-5 * std::sin(double(i) * 0.7)); want("noise at -75 dB", b, true); }
    { V b = a; for (auto& v : b) v *= 1.02f; want("0.17 dB louder", b, false); }
    { V b = a; b[100000] += 0.02f; want("one click", b, false); }
    { V b = a; for (size_t i = b.size() - 1; i > 0; --i) b[i] = a[i - 1]; want("one sample late", b, false); }
    { V b = a; double s = 0; for (auto& v : b) { s += (v - s) * 0.9; v = float(s); } want("a little duller", b, false); }
    { V b = a; for (size_t i = 50000; i < 52400; ++i) b[i] = 0; want("a hole of 50 ms", b, false); }
    { V b = a; b[5] = NAN; want("not a number", b, false); }
    std::printf("sound_compare selftest: %s\n", bad ? "FAILED" : "every change was judged right");
    return bad ? 1 : 0;
}
}  // namespace

int main(int argc, char** argv) {
    std::string f[2], label = "sound"; int nf = 0, rate = 48000; double limit = -60;
    for (int i = 1; i < argc; ++i) {
        const std::string s = argv[i];
        if (s == "--selftest") return selftest();
        if (s == "--rate" && i + 1 < argc) rate = std::atoi(argv[++i]);
        else if (s == "--label" && i + 1 < argc) label = argv[++i];
        else if (s == "--limit" && i + 1 < argc) limit = std::atof(argv[++i]);
        else if (nf < 2) f[nf++] = s;
    }
    V a, b;
    if (nf != 2 || !read_f32(f[0], a) || !read_f32(f[1], b) || a.empty()) { std::fprintf(stderr, "usage: sound_compare A.f32 B.f32 [--rate N] [--label NAME] [--limit DB] | --selftest\n"); return 2; }
    const Report r = compare(a, b, rate, limit);
    print(label.c_str(), r);
    return r.ok ? 0 : 1;
}
