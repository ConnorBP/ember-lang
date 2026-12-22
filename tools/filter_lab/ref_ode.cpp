// Large-signal reference for the four classic-circuit filters: the circuit's differential equations integrated
// with a finely stepped RK4 (the continuous-time circuit, no per-sample linearisation, no oversampler), sampled at the
// filter's internal rate and, for Quality 1, decimated through the same half-band FIR the scripts use.
//
// This is deliberately NOT a port of the scripts' per-sample solve: it has no trapezoid step, no secant gains and no
// corrector passes, so a script whose discretisation fails to follow its own circuit (Prism under heavy drive was the
// case that motivated it) disagrees with it. The equations are the circuits' state equations of
// docs/planning/plan_FILTER_LAB.md section 4 (their small-signal transfer functions are the models in
// models_circuits.cpp; the selftest checks the reference against those). Saturator shapes and scales are the scripts'
// (the filters are specified by measured behaviour, not by tanh); gains follow the shared glue: input 10^(drive dB x
// Drive / 20), output 10^((Output dB - makeup dB x Drive) / 20).
#include "lab.hpp"

#include <cmath>

namespace flab {
namespace {

double ft(double x) {                       // the scripts' fl_tanh: odd, flat from |x| = 3
    const double ax = std::fabs(x);
    if (ax >= 3.0) return x > 0 ? 1.0 : -1.0;
    const double x2 = x * x;
    return x * (27.0 + x2) / (27.0 + 9.0 * x2);
}
double pg(const ParamMap& p, const char* k, double d) {
    auto it = p.find(k);
    return it == p.end() ? d : it->second;
}

constexpr double kHowlGL = 4.0, kHowlCL = 3.2, kHowlCC = 0.8, kCascS = 3.0, kSqS = 12.0, kSqWcal = 1.4142135623730951;

struct Sys {
    enum Kind { HOWL, CASCADE, PRISM, SQUELCH } kind {PRISM};
    int n {2};
    // common
    double w {0}, gin {1}, gout {1};
    // howl
    int mode {0};
    bool late {false};
    double k {0}, k2 {0}, w2 {0};
    // cascade, squelch
    double comp {1};
    // prism
    double r2 {1}, morph {0};
    // squelch
    double wh {0};

    // howl section: states s[0], s[1]; x in; returns the derivative in d[0], d[1]
    void howl_d(const double* s, double x, double kk, double ww, double* d) const {
        if (late) {
            const double dd = s[0] - s[1];
            const double lim = dd + kHowlCL * ft((kHowlGL - 1.0) * dd / kHowlCL);
            const double fb = kk * lim / kHowlGL;
            d[0] = ww * (x - s[0] + fb);
            d[1] = ww * (s[0] - s[1]);
        } else {
            const double c = kHowlCC * ft(s[1] / kHowlCC);
            d[0] = ww * (x - 4.0 / 3.0 * s[0] - 4.0 / 3.0 * kk * c + s[1] / 3.0);
            d[1] = ww * (s[0] + kk * c - s[1]);
        }
    }
    double howl_out(const double* s, double x, double kk, bool hp) const {
        if (late) {
            const double dd = s[0] - s[1];
            const double lim = dd + kHowlCL * ft((kHowlGL - 1.0) * dd / kHowlCL);
            const double fb = kk * lim / kHowlGL;
            return hp ? x - s[0] + fb : s[1];
        }
        const double c = kHowlCC * ft(s[1] / kHowlCC);
        if (!hp) return c;
        const double tau = std::fabs(s[1]) < 1e-9 ? 1.0 : c / s[1];
        const double node = s[0] + kk * c;
        return (x - node) + kk * tau * (node - s[1]);
    }

    void deriv(const double* s, double u, double* d) const {
        switch (kind) {
        case HOWL: {
            if (mode == 2) {
                howl_d(s + 2, u, k2, w2, d + 2);                       // the high-pass section first
                const double h = howl_out(s + 2, u, k2, true);
                howl_d(s, h, k, w, d);
            } else {
                howl_d(s, u, k, w, d);
            }
            break;
        }
        case CASCADE: {
            auto T = [](double v) { return kCascS * ft(v / kCascS); };
            const double wi = u - k * s[3];
            d[0] = w * (T(wi) - T(s[0]));
            d[1] = w * (T(s[0]) - T(s[1]));
            d[2] = w * (T(s[1]) - T(s[2]));
            d[3] = w * (T(s[2]) - T(s[3]));
            break;
        }
        case PRISM: {
            const double hp = u - r2 * s[0] - s[1];
            d[0] = w * ft(hp);
            d[1] = w * ft(s[0]);
            break;
        }
        case SQUELCH: {
            auto D = [](double v) { return kSqS * ft(v / kSqS); };
            const double hpfb = s[3] - s[4];
            const double wi = u - k * hpfb;
            d[0] = 2.0 * w * (D(wi) - D(s[0] - s[1]));
            d[1] = w * (D(s[0] - s[1]) - D(s[1] - s[2]));
            d[2] = w * (D(s[1] - s[2]) - D(s[2] - s[3]));
            d[3] = w * (D(s[2] - s[3]) - D(s[3]));
            d[4] = wh * (s[3] - s[4]);
            break;
        }
        }
    }
    double output(const double* s, double u) const {
        switch (kind) {
        case HOWL: {
            if (mode == 2) return howl_out(s, howl_out(s + 2, u, k2, true), k, false);
            return howl_out(s, u, k, mode == 1);
        }
        case CASCADE: {
            auto T = [](double v) { return kCascS * ft(v / kCascS); };
            switch (mode) {
            case 1: return s[1];
            case 2: return 4.0 * (s[1] - 2.0 * s[2] + s[3]);
            case 3: return T(u - k * s[3]) - 4.0 * s[0] + 6.0 * s[1] - 4.0 * s[2] + s[3];
            default: return s[3];
            }
        }
        case PRISM: {
            const double hp = u - r2 * s[0] - s[1];
            if (mode == 1) return r2 * s[0];
            return (1.0 - morph) * s[1] + morph * hp;
        }
        case SQUELCH: return s[3];
        }
        return 0;
    }
};

} // namespace

double env_gain(double lv0, double ramp, double t) {
    return ramp > 0 ? std::pow(10.0, lv0 * (1.0 - std::min(t / ramp, 1.0)) / 20.0) : 1.0;
}

bool ode_reference_sine(const std::string& circuit, const ParamMap& eff, std::int64_t rate, int k0, std::int64_t N,
                        std::int64_t settle, double amp, int sub, std::vector<double>& out, std::string& err, double lv0, double ramp) {
    Sys S;
    double drive_db = 24.0, makeup_db = 12.0;
    if (circuit == "howl") { S.kind = Sys::HOWL; S.n = 4; }
    else if (circuit == "cascade") { S.kind = Sys::CASCADE; S.n = 4; }
    else if (circuit == "prism") { S.kind = Sys::PRISM; S.n = 2; drive_db = 4.0; makeup_db = 2.0; }
    else if (circuit == "squelch") { S.kind = Sys::SQUELCH; S.n = 5; }
    else { err = "no large-signal reference for model '" + circuit + "' (howl, cascade, prism, squelch)"; return false; }

    const int q = int(clampd(pg(eff, "quality", 0), 0, 1) + 0.5);
    const double fs_int = double(rate) * (1 + q);
    const double fc = clampd(clampd(pg(eff, "cutoff", 1000), 20, 20000), 5.0, 0.45 * fs_int);
    const double res = pg(eff, "resonance", 0.2);
    const double drive = clampd(pg(eff, "drive", 0), 0, 1);
    S.w = 2.0 * kPi * fc;
    S.mode = int(pg(eff, "mode", 0) + 0.5);
    double ucomp = 1.0;
    switch (S.kind) {
    case Sys::HOWL: {
        S.late = pg(eff, "character", 0) >= 0.5;
        const double kc = S.late ? 2.0 : 7.0 / 3.0;
        S.k = clampd(res, 0, 1.1) * kc;
        S.k2 = clampd(pg(eff, "hppeak", 0), 0, 1.1) * kc;
        S.w2 = 2.0 * kPi * clampd(clampd(pg(eff, "hpcutoff", 80), 20, 20000), 5.0, 0.45 * fs_int);
        S.mode = int(clampd(pg(eff, "mode", 0), 0, 2) + 0.5);
        break;
    }
    case Sys::CASCADE:
        S.k = 4.0 * clampd(res, 0, 1.1);
        ucomp = 1.0 + clampd(pg(eff, "comp", 0), 0, 1) * S.k;
        S.mode = int(clampd(pg(eff, "mode", 0), 0, 3) + 0.5);
        break;
    case Sys::PRISM:
        S.r2 = 1.0 / (0.5 * std::pow(50.0, clampd(res, 0, 1)));
        S.morph = clampd(pg(eff, "morph", 0), 0, 1);
        S.mode = int(clampd(pg(eff, "mode", 0), 0, 1) + 0.5);
        break;
    case Sys::SQUELCH:
        S.k = 17.0 * clampd(res, 0, 1.1);
        ucomp = 1.0 + clampd(pg(eff, "comp", 0.5), 0, 1) * S.k;
        S.w = 2.0 * kPi * fc / kSqWcal;
        S.wh = S.w * clampd(pg(eff, "thin", 0), 0, 1) * kSqWcal / 4.0;
        break;
    }
    const double gin = std::pow(10.0, drive * drive_db / 20.0);
    const double gout = std::pow(10.0, (pg(eff, "output", 0) - makeup_db * drive) / 20.0);
    const double ua = amp * gin * ucomp;
    const double wi = 2.0 * kPi * double(k0) * double(rate) / double(N);      // the drive frequency, rad/s

    const std::int64_t nb = settle + N;                       // base-rate samples simulated
    const std::int64_t nh = nb * (1 + q);                     // internal-rate samples
    const double h = 1.0 / (fs_int * double(sub));
    std::vector<double> yh(std::size_t(nh), 0.0);
    double s[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    double k1[8], k2[8], k3[8], k4[8], tmp[8];
    for (std::int64_t i = 0; i < nh; ++i) {
        for (int j = 0; j < sub; ++j) {
            const double t = (double(i) * double(sub) + double(j)) * h;
            const double u0 = env_gain(lv0, ramp, t) * ua * std::sin(wi * t), um = env_gain(lv0, ramp, t + 0.5 * h) * ua * std::sin(wi * (t + 0.5 * h)),
                         u1 = env_gain(lv0, ramp, t + h) * ua * std::sin(wi * (t + h));
            S.deriv(s, u0, k1);
            for (int a = 0; a < S.n; ++a) tmp[a] = s[a] + 0.5 * h * k1[a];
            S.deriv(tmp, um, k2);
            for (int a = 0; a < S.n; ++a) tmp[a] = s[a] + 0.5 * h * k2[a];
            S.deriv(tmp, um, k3);
            for (int a = 0; a < S.n; ++a) tmp[a] = s[a] + h * k3[a];
            S.deriv(tmp, u1, k4);
            for (int a = 0; a < S.n; ++a) s[a] += h / 6.0 * (k1[a] + 2.0 * k2[a] + 2.0 * k3[a] + k4[a]);
        }
        // the output at the sample instant t = (i + 1) / fs_int, with the input at that instant
        const double tn = double(i + 1) / fs_int;
        yh[std::size_t(i)] = gout * S.output(s, env_gain(lv0, ramp, tn) * ua * std::sin(wi * tn));
    }
    out.assign(std::size_t(N), 0.0);
    if (q == 0) {
        for (std::int64_t n = 0; n < N; ++n) out[std::size_t(n)] = yh[std::size_t(settle + n)];
    } else {
        const std::vector<double> hb = halfband_taps(71, 8.0, 0.42);
        for (std::int64_t n = 0; n < N; ++n) {
            double acc = 0;
            const std::int64_t m = 2 * (settle + n) + 1;
            for (std::size_t kk = 0; kk < hb.size(); ++kk) acc += hb[kk] * yh[std::size_t(m - std::int64_t(kk))];
            out[std::size_t(n)] = acc;
        }
    }
    return true;
}

} // namespace flab
