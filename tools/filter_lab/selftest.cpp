// filter_lab selftest: the analysis checks itself against analytic answers. No script needed.
#include "lab.hpp"

#include <cstdio>

namespace flab {
namespace {
int g_fail = 0, g_n = 0;
void expect(bool ok, const char* name, const std::string& detail) {
    ++g_n;
    if (!ok) ++g_fail;
    std::printf("[%s] %s %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
}
double db(double x) { return 20 * std::log10(std::max(x, 1e-300)); }
} // namespace

int selftest() {
    // 1. FFT round trip
    {
        Rng r(3);
        std::vector<cd> a(4096), b;
        for (auto& v : a) v = cd(r.gauss(), r.gauss());
        b = a;
        fft(b);
        fft(b, true);
        double e = 0;
        for (std::size_t i = 0; i < a.size(); ++i) e = std::max(e, std::abs(b[i] / double(a.size()) - a[i]));
        expect(e < 1e-12, "fft_roundtrip", fmt("max error %.3g (< 1e-12)", e));
        // a pure bin lands in one bin
        std::vector<double> x(1024);
        for (int i = 0; i < 1024; ++i) x[std::size_t(i)] = std::cos(2 * kPi * 37 * i / 1024.0);
        auto S = rfft(x);
        expect(std::abs(std::abs(S[37]) - 512.0) < 1e-9 && std::abs(S[38]) < 1e-9, "fft_bin", fmt("|S37|=%.9f", std::abs(S[37])));
    }
    // 2. spectrum parsing and multisine line levels
    {
        Spectrum s;
        std::string err;
        bool ok = Spectrum::parse("points:100/0,1000/-20,10000/-20", s, err);
        expect(ok && std::abs(s.db(316.2278) - (-10.0)) < 1e-3 && std::abs(s.db(50) - 0) < 1e-12 && std::abs(s.db(20000) + 20) < 1e-12,
               "spectrum_points", fmt("db(316.2)=%.4f", s.db(316.2278)));
        Spectrum pk, br;
        Spectrum::parse("pink", pk, err);
        Spectrum::parse("brown", br, err);
        expect(std::abs(pk.db(2000) - pk.db(1000) + 3.0103) < 1e-4 && std::abs(br.db(2000) - br.db(1000) + 6.0206) < 1e-4,
               "spectrum_tilt", fmt("pink %.4f brown %.4f dB/oct", pk.db(2000) - pk.db(1000), br.db(2000) - br.db(1000)));
        Spectrum bad;
        expect(!Spectrum::parse("points:100/0,zz", bad, err), "spectrum_reject_bad", err);

        // lines=all with a points spectrum: line amplitude ratios must follow sqrt(PSD) (spacing is 1 bin everywhere)
        Spectrum sp;
        Spectrum::parse("points:200/0,2000/-12,8000/-30", sp, err);
        Multisine ms = make_multisine(sp, 48000, 16384, -20, 0, 50, 20000);
        double worst = 0;
        for (std::size_t i = 1; i < ms.bins.size(); i += 17) {
            const int k = ms.bins[i];
            const double meas = db(std::abs(ms.X[std::size_t(k)]) * 2.0 / double(ms.N));
            const double ref = db(std::abs(ms.X[std::size_t(ms.bins[0])]) * 2.0 / double(ms.N));
            const double d = (meas - ref) - (sp.db(ms.f(k)) - sp.db(ms.f(ms.bins[0])));
            worst = std::max(worst, std::abs(d));
        }
        // The spectrum is a power spectral density in dB: a line carries PSD x its spacing in power, so with
        // one bin per line the line power follows the spectrum in dB exactly.
        expect(worst < 0.01, "multisine_levels", fmt("worst deviation from the entered spectrum %.5f dB (< 0.01)", worst));
        // RMS level
        double ss = 0;
        for (double v : ms.period) ss += v * v;
        const double rms = db(std::sqrt(ss / double(ms.period.size())));
        expect(std::abs(rms - (-20)) < 0.01, "multisine_rms", fmt("%.4f dBFS (want -20)", rms));
        // crest factor of Schroeder phases stays modest
        double pkv = 0;
        for (double v : ms.period) pkv = std::max(pkv, std::abs(v));
        const double crest = db(pkv) - rms;
        expect(crest < 20.0, "multisine_crest", fmt("crest %.2f dB (< 20; keeps -30 dBFS RMS signals below -10 dBFS peak)", crest));
    }
    // 3. THD of a pure f64 sine and the cubic shaper harmonics
    {
        const std::int64_t N = 32768;
        const int k0 = 211;
        std::vector<double> x(std::size_t(N), 0.0);
        for (std::int64_t i = 0; i < N; ++i) x[std::size_t(i)] = 0.5 * std::sin(2 * kPi * k0 * double(i) / double(N));
        Harmonics h = harmonics(x, 0, N, k0, 10);
        expect(h.thd_db < -140.0, "thd_pure_sine", fmt("%.1f dB (< -140)", h.thd_db));
        expect(std::abs(h.amp[1] - 0.5) < 1e-9, "amp_pure_sine", fmt("H1=%.12f (want 0.5)", h.amp[1]));
        for (double A : {0.1, 0.4, 0.8}) {
            const double a = 1.0;
            std::vector<double> y(std::size_t(N), 0.0);
            for (std::int64_t i = 0; i < N; ++i) {
                const double v = A * std::sin(2 * kPi * k0 * double(i) / double(N));
                y[std::size_t(i)] = v - a * v * v * v / 3.0;
            }
            Harmonics hy = harmonics(y, 0, N, k0, 10);
            const double h3 = db((a * A * A * A / 12.0) / (A - a * A * A * A / 4.0)), m3 = db(hy.amp[3] / hy.amp[1]);
            expect(std::abs(h3 - m3) < 0.01, "cubic_h3", fmt("A=%.1f measured %.4f dBc, formula %.4f dBc", A, m3, h3));
        }
    }
    // 4. the -3 dB, peak/Q and slope routines against analytic curves
    {
        std::vector<double> f, d;
        for (double v = 10; v < 24000; v *= std::pow(2.0, 1 / 96.0)) {
            f.push_back(v);
            d.push_back(-10 * std::log10(1 + (v / 1234.5) * (v / 1234.5)));
        }
        const double fm = minus3db(f, d, true);
        const double cents = 1200 * std::log2(fm / 1234.5);
        expect(std::abs(cents) < 0.5, "minus3db_onepole", fmt("%.3f Hz (%+.4f cents from 1234.5; the half-power point is -3.0103 dB)", fm, cents));
        const double sl = fit_slope(f, d, 12345, 24000);
        expect(std::abs(sl + 6.0206) < 0.05, "slope_onepole", fmt("%.4f dB/oct (want -6.02)", sl));

        const double Q = 5.0;
        std::vector<double> f2, d2;
        for (double v = 100; v < 4000; v *= std::pow(2.0, 1 / 192.0)) {
            f2.push_back(v);
            const double w = v / 1000.0;
            const double den = std::abs(cd(1 - w * w, w / Q));
            d2.push_back(-20 * std::log10(den));
        }
        CurveStats cs = analyze_peak(f2, d2);
        const double pf = 1000.0 * std::sqrt(1 - 1 / (2 * Q * Q)), pdb = 20 * std::log10(Q / std::sqrt(1 - 1 / (4 * Q * Q)));
        expect(std::abs(cs.peak_db - pdb) < 0.002 && std::abs(1200 * std::log2(cs.peak_f / pf)) < 0.1, "peak_resonator",
               fmt("peak %.4f dB @ %.3f Hz (analytic %.4f dB @ %.3f Hz)", cs.peak_db, cs.peak_f, pdb, pf));
        // The bandwidth-below-the-peak Q differs from the textbook Q by about 2% at Q=5; what matters
        // is that the estimate does not depend on the grid.
        std::vector<double> f3, d3;
        for (double v = 100; v < 4000; v *= std::pow(2.0, 1 / 1536.0)) {
            f3.push_back(v);
            const double w = v / 1000.0;
            d3.push_back(-20 * std::log10(std::abs(cd(1 - w * w, w / Q))));
        }
        CurveStats fine = analyze_peak(f3, d3);
        expect(std::abs(cs.q / Q - 1) < 0.03 && std::abs(cs.q / fine.q - 1) < 0.002, "q_resonator",
               fmt("Q %.4f on a 192/oct grid, %.4f on 1536/oct (textbook %.1f)", cs.q, fine.q, Q));
    }
    // 5. reference models: closed forms
    {
        std::string err;
        ParamMap p{{"cutoff", 1000.0}, {"q", 0.70710678118}};
        auto m = make_model("rbj_lp", err);
        expect(std::abs(db(std::abs(m->H(1000.0, p, 48000))) + 3.0103) < 1e-3, "rbj_lp_at_fc", fmt("%.5f dB (want -3.0103 at Q=1/sqrt2)", db(std::abs(m->H(1000.0, p, 48000)))));
        expect(std::abs(std::abs(m->H(1.0, p, 48000)) - 1.0) < 1e-4, "rbj_lp_dc", "unity at DC");
        auto o = make_model("onepole_lp", err);
        const double fc = 3000.0;
        ParamMap p2{{"cutoff", fc}};
        // TPT one-pole: -3.0103 dB exactly at the prewarped cutoff
        expect(std::abs(db(std::abs(o->H(fc, p2, 48000))) + 3.0103) < 1e-3, "onepole_at_fc", fmt("%.5f dB", db(std::abs(o->H(fc, p2, 48000)))));
        auto dl = make_model("delay:8", err);
        const cd z = dl->H(3000, p2, 48000);
        expect(std::abs(std::arg(z) - std::remainder(-2 * kPi * 3000 / 48000 * 8, 2 * kPi)) < 1e-12, "delay_phase", "phase -2 pi f D / fs");
    }
    // 6. RNG sanity
    {
        Rng r(1);
        double s = 0, s2 = 0;
        const int n = 200000;
        for (int i = 0; i < n; ++i) { double g = r.gauss(); s += g; s2 += g * g; }
        expect(std::abs(s / n) < 0.01 && std::abs(s2 / n - 1) < 0.02, "gauss", fmt("mean %.4f var %.4f", s / n, s2 / n));
    }
    std::printf("selftest: %d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}

} // namespace flab
