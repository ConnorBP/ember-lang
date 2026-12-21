// console/tests/audio_metrics.hpp - the audio measurements of the native-vs-web A/B test, a C++ port of
// console/tools/audio_parity/dsp.cjs and compare.cjs (docs/planning/plan_NATIVE_AUDIO_PARITY.md): Welch spectra,
// 1/3-octave bands, A-weighted levels, band distance, low-frequency / tail / above-cutoff shares and the aliasing
// metric. Header-only, no dependencies; levels are dB, band arrays are 30 values in dB (-300 = no energy).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace audiometrics {

constexpr int kBands = 30;   // 1/3-octave centres 10^(1.4) = 25 Hz .. 10^(4.3) = 20 kHz
constexpr double kPi = 3.14159265358979323846;

inline double dbp(double p) { return p > 0 ? 10 * std::log10(p) : -300.0; }
inline double db(double v) { return v > 0 ? 20 * std::log10(v) : -300.0; }
inline double band_centre(int b) { return std::pow(10.0, (b + 14) / 10.0); }

inline double a_weight_db(double f) {
    const double f2 = f * f;
    const double ra = (std::pow(12194.0, 2) * f2 * f2) /
                      ((f2 + 20.6 * 20.6) * std::sqrt((f2 + 107.7 * 107.7) * (f2 + 737.9 * 737.9)) * (f2 + std::pow(12194.0, 2)));
    return 20 * std::log10(ra) + 2.0;
}
// No function-local static (a thread-safe guard needs __cxa_guard, which the old-glibc build links only with glibc_compat.c)
inline double g_aw[kBands];
inline bool g_aw_ready = false;
inline const double* aw() {
    if (!g_aw_ready) {
        for (int b = 0; b < kBands; ++b) g_aw[b] = a_weight_db(band_centre(b));
        g_aw_ready = true;
    }
    return g_aw;
}

// in-place radix-2 complex FFT
inline void fft(std::vector<double>& re, std::vector<double>& im) {
    const size_t n = re.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const double ang = -2 * kPi / double(len), wr = std::cos(ang), wi = std::sin(ang);
        for (size_t i = 0; i < n; i += len) {
            double cr = 1, ci = 0;
            for (size_t j = 0; j < len / 2; ++j) {
                const size_t a = i + j, b = a + len / 2;
                const double xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr; im[b] = im[a] - xi; re[a] += xr; im[a] += xi;
                const double t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
            }
        }
    }
}

// Welch power spectrum of x[from, to): Hann windows, 75 % overlap, per-bin energy normalised so the bins sum to
// the segment's mean square (dsp.cjs welch()).
inline std::vector<double> welch(const std::vector<float>& x, int64_t from, int64_t to, int nfft = 4096) {
    std::vector<double> P(static_cast<size_t>(nfft / 2 + 1), 0.0), w(static_cast<size_t>(nfft));
    double wss = 0;
    for (int i = 0; i < nfft; ++i) { w[size_t(i)] = 0.5 - 0.5 * std::cos(2 * kPi * i / nfft); wss += w[size_t(i)] * w[size_t(i)]; }
    const int64_t len = to - from, hop = nfft / 4;
    std::vector<int64_t> starts;
    if (len <= nfft) starts.push_back(from);
    else for (int64_t s = from; s + nfft <= to; s += hop) starts.push_back(s);
    std::vector<double> re(static_cast<size_t>(nfft)), im(static_cast<size_t>(nfft));
    for (int64_t s : starts) {
        for (int i = 0; i < nfft; ++i) {
            const int64_t k = s + i;
            re[size_t(i)] = (k < to && k >= 0 && k < int64_t(x.size()) ? double(x[size_t(k)]) : 0.0) * w[size_t(i)];
            im[size_t(i)] = 0;
        }
        fft(re, im);
        for (int k = 0; k <= nfft / 2; ++k) {
            P[size_t(k)] += (re[size_t(k)] * re[size_t(k)] + im[size_t(k)] * im[size_t(k)]) * (k == 0 || k == nfft / 2 ? 1 : 2);
        }
    }
    for (double& p : P) p /= double(starts.size()) * nfft * wss;
    if (len < nfft) { const double f = double(nfft) / double(std::max<int64_t>(1, len)); for (double& p : P) p *= f; }
    return P;
}

// 1/3-octave band energies (dB) of a power spectrum
struct Bands { double v[kBands]; };
inline Bands bands_db(const std::vector<double>& P, int sr, int nfft) {
    Bands o;
    const double df = double(sr) / nfft, edge = std::pow(10.0, 0.05);
    for (int b = 0; b < kBands; ++b) {
        const double lo = band_centre(b) / edge, hi = band_centre(b) * edge;
        double e = 0;
        for (int64_t k = int64_t(std::ceil(lo / df)); k <= int64_t(std::floor(hi / df)) && k < int64_t(P.size()); ++k) e += P[size_t(k)];
        o.v[b] = dbp(e);
    }
    return o;
}

inline double a_level(const double* bdb) {
    double s = 0;
    for (int b = 0; b < kBands; ++b) s += std::pow(10.0, (bdb[b] + aw()[b]) / 10.0);
    return dbp(s);
}

// mean |1/3-octave difference| over 31 Hz .. 16 kHz, counting only bands within floor_db of the loudest A-weighted web
// band (compare.cjs bandDistance)
inline double band_distance(const double* bw, const double* bo, double floor_db = 50.0) {
    double mx = -300;
    for (int b = 0; b < kBands; ++b) if (band_centre(b) >= 31 && band_centre(b) <= 16500) mx = std::max(mx, bw[b] + aw()[b]);
    double s = 0;
    int n = 0;
    for (int b = 0; b < kBands; ++b) {
        if (band_centre(b) < 31 || band_centre(b) > 16500) continue;
        const double lw = bw[b] + aw()[b], lo = bo[b] + aw()[b];
        if (lw < mx - floor_db && lo < mx - floor_db) continue;
        s += std::fabs(std::max(lo, mx - floor_db) - std::max(lw, mx - floor_db));
        ++n;
    }
    return n ? s / n : 0;
}

inline double rms_db(const std::vector<float>& x, int64_t from, int64_t to) {
    double s = 0;
    for (int64_t i = from; i < to; ++i) { const double v = i >= 0 && i < int64_t(x.size()) ? x[size_t(i)] : 0.0; s += v * v; }
    return db(std::sqrt(s / double(std::max<int64_t>(1, to - from))));
}
inline double energy(const std::vector<float>& x, int64_t a, int64_t b) {
    double s = 0;
    for (int64_t i = a; i < b; ++i) { const double v = i >= 0 && i < int64_t(x.size()) ? x[size_t(i)] : 0.0; s += v * v; }
    return s;
}

// share of the spectrum below 30 Hz, dB re the total
inline double lf_share_db(const std::vector<double>& P, int sr, int nfft) {
    double lf = 0, tot = 0;
    for (size_t k = 0; k < P.size(); ++k) { tot += P[k]; if (double(k) * sr / nfft < 30) lf += P[k]; }
    return dbp(lf / tot);
}
// share of the spectrum at or above f, dB re the total
inline double above_share_db(const std::vector<double>& P, int sr, int nfft, double f) {
    double a = 0, tot = 0;
    for (size_t k = 0; k < P.size(); ++k) { tot += P[k]; if (double(k) * sr / nfft >= f) a += P[k]; }
    return dbp(a / tot);
}
// energy after 0.7 of the note, dB re the note's energy (to the end of the 20 ms tail)
inline double tail_share_db(const std::vector<float>& x, int64_t st, int ms, int sr) {
    const double dur = ms / 1000.0;
    const int64_t h = st + int64_t(std::llround(0.7 * dur * sr)), e = st + int64_t(std::llround((dur + 0.02) * sr));
    return dbp(energy(x, h, e) / std::max(1e-30, energy(x, st, e)));
}

// energy away from every harmonic k*f0 (farther than 5 resolution bins and 1.5 % of f0), dB re the segment's energy,
// through a 4-term Blackman-Harris window (leakage floor about -90 dB), zero-padded 4x (compare.cjs aliasing())
inline double aliasing_db(const std::vector<float>& x, int64_t from, int64_t to, int sr, double f0) {
    const int64_t L = to - from;
    size_t nfft = 1;
    while (nfft < size_t(4 * L)) nfft <<= 1;
    std::vector<double> re(nfft, 0.0), im(nfft, 0.0);
    for (int64_t i = 0; i < L; ++i) {
        const double a = 2 * kPi * double(i) / double(L - 1);
        re[size_t(i)] = double(x[size_t(from + i)]) * (0.35875 - 0.48829 * std::cos(a) + 0.14128 * std::cos(2 * a) - 0.01168 * std::cos(3 * a));
    }
    fft(re, im);
    const double df = double(sr) / double(nfft), res = double(sr) / double(L);
    double off = 0, tot = 0;
    for (size_t k = 1; k <= nfft / 2; ++k) {
        const double f = double(k) * df;
        if (f < 20) continue;
        const double p = re[k] * re[k] + im[k] * im[k];
        tot += p;
        const double h = std::round(f / f0);
        if (h < 1 || std::fabs(f - h * f0) > std::max(5 * res, 0.015 * f0)) off += p;
    }
    return dbp(off / std::max(1e-30, tot));
}

}  // namespace audiometrics
