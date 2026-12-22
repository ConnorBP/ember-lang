// Radix-2 FFT, windows. Written from the textbook algorithm (iterative Cooley-Tukey), f64 only.
#pragma once
#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

namespace flab {

using cd = std::complex<double>;
constexpr double kPi = 3.14159265358979323846;

inline bool is_pow2(std::size_t n) { return n && !(n & (n - 1)); }

// In-place complex FFT; inverse=true computes the unscaled inverse (caller divides by n).
inline void fft(std::vector<cd>& a, bool inverse = false) {
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    std::vector<cd> tw;
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * kPi / double(len) * (inverse ? 1.0 : -1.0);
        // Twiddles by direct evaluation (no recurrence) keep the error at rounding level.
        tw.resize(len / 2);
        for (std::size_t k = 0; k < len / 2; ++k) tw[k] = cd(std::cos(ang * double(k)), std::sin(ang * double(k)));
        for (std::size_t i = 0; i < n; i += len) {
            for (std::size_t k = 0; k < len / 2; ++k) {
                const cd u = a[i + k];
                const cd v = a[i + k + len / 2] * tw[k];
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
}

// Real input to the n/2+1 non-negative-frequency bins (unscaled).
inline std::vector<cd> rfft(const std::vector<double>& x) {
    std::vector<cd> a(x.size());
    for (std::size_t i = 0; i < x.size(); ++i) a[i] = cd(x[i], 0.0);
    fft(a);
    a.resize(x.size() / 2 + 1);
    return a;
}

inline std::vector<double> hann(std::size_t n) {
    std::vector<double> w(n);
    for (std::size_t i = 0; i < n; ++i) w[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * double(i) / double(n));
    return w;
}

// 4-term Blackman-Harris (-92 dB sidelobes), periodic form.
inline std::vector<double> blackman_harris(std::size_t n) {
    std::vector<double> w(n);
    const double a0 = 0.35875, a1 = 0.48829, a2 = 0.14128, a3 = 0.01168;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = 2.0 * kPi * double(i) / double(n);
        w[i] = a0 - a1 * std::cos(t) + a2 * std::cos(2 * t) - a3 * std::cos(3 * t);
    }
    return w;
}

} // namespace flab
