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
    // 5b. the circuit models (Howl, Cascade, Prism, Squelch): closed-form anchors from the plan's section 4
    {
        auto dbf = [](double v) { return 20 * std::log10(std::max(v, 1e-300)); };
        auto curve = [&](const char* spec, ParamMap p, std::vector<double>& f, std::vector<double>& d) {
            std::string e;
            auto m = make_model(spec, e);
            f.clear(); d.clear();
            for (double v = 1.0; v < 60000; v *= std::pow(2.0, 1 / 192.0)) { f.push_back(v); d.push_back(dbf(std::abs(m->H(v, p, 192000)))); }
        };
        std::vector<double> f, d;
        struct Anchor { const char* name; const char* spec; ParamMap p; double ratio; };
        const Anchor an[] = {
            {"howl_late_lp_minus3db", "howl:analog", {{"cutoff", 1000}, {"resonance", 0}, {"mode", 0}, {"character", 1}}, 0.6436},
            {"howl_classic_lp_minus3db", "howl:analog", {{"cutoff", 1000}, {"resonance", 0}, {"mode", 0}, {"character", 0}}, 0.5189},
            {"cascade_lp24_minus3db", "cascade:analog", {{"cutoff", 1000}, {"resonance", 0}, {"mode", 0}}, 0.4350},
            {"squelch_minus3db", "squelch:analog", {{"cutoff", 1000}, {"resonance", 0}, {"comp", 0}}, 0.1056},
        };
        for (auto& a : an) {
            curve(a.spec, a.p, f, d);
            const double fm = minus3db(f, d, true);
            expect(std::abs(fm / 1000.0 / a.ratio - 1) < 0.002, a.name, fmt("%.4f x Cutoff (plan: %.4f)", fm / 1000.0, a.ratio));
        }
        // resonance peak at 0.9 of the threshold: Classic 12.7 dB, Late 14.0 dB (plan 4.1)
        curve("howl:analog", {{"cutoff", 1000}, {"resonance", 0.9}, {"mode", 0}, {"character", 0}}, f, d);
        const double pc = analyze_peak(f, d).peak_db;
        curve("howl:analog", {{"cutoff", 1000}, {"resonance", 0.9}, {"mode", 0}, {"character", 1}}, f, d);
        const double pl = analyze_peak(f, d).peak_db;
        expect(std::abs(pc - 12.7) < 0.1 && std::abs(pl - 14.0) < 0.1, "howl_peak_at_0.9", fmt("Classic %.2f dB, Late %.2f dB (plan 12.7, 14.0)", pc, pl));
        // thresholds: at Resonance 1 the loop gain is exactly 1 at the cutoff, so the response there is unbounded
        std::string e;
        bool ok = true;
        std::string where;
        struct Thr { const char* spec; ParamMap p; };
        const Thr th[] = {{"howl:analog", {{"cutoff", 1000}, {"resonance", 1}, {"mode", 0}, {"character", 0}}},
                          {"howl:analog", {{"cutoff", 1000}, {"resonance", 1}, {"mode", 0}, {"character", 1}}},
                          {"cascade:analog", {{"cutoff", 1000}, {"resonance", 1}, {"mode", 0}}},
                          {"squelch:analog", {{"cutoff", 1000}, {"resonance", 1}, {"comp", 0}}}};
        for (auto& t : th) {
            auto m = make_model(t.spec, e);
            if (std::abs(m->H(1000.0, t.p, 48000)) < 1e9) { ok = false; where += std::string(t.spec) + " "; }
        }
        expect(ok, "circuit_thresholds", ok ? "unbounded at Cutoff for Resonance 1 (K_crit 7/3, 2, 4, 17)" : "bounded: " + where);
        // Prism: Q = 0.5 x 50^Resonance; the peak of the band-pass is 0 dB at the cutoff
        auto pm = make_model("prism:analog", e);
        ParamMap pp{{"cutoff", 1000}, {"resonance", 1}, {"mode", 1}};
        expect(std::abs(dbf(std::abs(pm->H(1000.0, pp, 48000)))) < 1e-9, "prism_bp_0db", "band-pass is 0 dB at the cutoff");
        ParamMap pn{{"cutoff", 1000}, {"resonance", 0.3}, {"mode", 0}, {"morph", 0.5}};
        expect(dbf(std::abs(pm->H(1000.0, pn, 48000))) < -200, "prism_notch", "the half-notch is unbounded-deep at the cutoff");
    }
    // 5c. the large-signal reference (ref_ode.cpp): at a level where no saturator acts it must give the circuit's analog
    // transfer function (the closed forms of 5b), and its RK4 step must be fine enough that halving it changes nothing
    {
        std::string e;
        const std::int64_t N = 4096, settle = 2 * N, rate = 48000;
        const int k0 = 85;                                   // 996 Hz
        const double f = double(k0) * double(rate) / double(N);
        struct Case { const char* circuit; ParamMap p; };
        const Case cases[] = {{"howl", {{"cutoff", 2000}, {"resonance", 0.5}, {"mode", 0}, {"character", 0}}},
                              {"howl", {{"cutoff", 2000}, {"resonance", 0.5}, {"mode", 1}, {"character", 1}}},
                              {"howl", {{"cutoff", 1500}, {"resonance", 0.5}, {"mode", 2}, {"character", 0}, {"hpcutoff", 400}, {"hppeak", 0.5}}},
                              {"cascade", {{"cutoff", 2000}, {"resonance", 0.6}, {"mode", 0}, {"comp", 0}}},
                              {"cascade", {{"cutoff", 800}, {"resonance", 0.6}, {"mode", 3}, {"comp", 1}}},
                              {"prism", {{"cutoff", 1500}, {"resonance", 0.5}, {"mode", 0}, {"morph", 0.3}}},
                              {"squelch", {{"cutoff", 2000}, {"resonance", 0.6}, {"comp", 0.5}, {"thin", 0.5}}}};
        double worst = 0;
        std::string where;
        for (auto& c : cases) {
            auto m = make_model(std::string(c.circuit) + ":analog", e);
            std::vector<double> y;
            const double A = 1e-4;
            if (!m || !ode_reference_sine(c.circuit, c.p, rate, k0, N, settle, A, 32, y, e)) { worst = 1e9; where += std::string(c.circuit) + " (no model) "; continue; }
            double re = 0, im = 0;
            for (std::size_t i = 0; i < y.size(); ++i) { re += y[i] * std::cos(2 * kPi * k0 * double(i) / double(N)); im -= y[i] * std::sin(2 * kPi * k0 * double(i) / double(N)); }
            const double got = 2.0 * std::hypot(re, im) / double(N) / A;
            const double want = std::abs(m->H(f, c.p, double(rate)));
            const double d = std::abs(db(got) - db(want));
            if (d > worst) { worst = d; where = std::string(c.circuit); }
        }
        expect(worst < 0.01, "ode_small_signal", fmt("RK4 reference within %.4f dB of the analog circuit model at 7 settings (worst: %s), < 0.01", worst, where.c_str()));
        ParamMap hard{{"cutoff", 6000}, {"resonance", 0.7}, {"drive", 1}, {"mode", 0}, {"quality", 1}};
        std::vector<double> a, b;
        const std::int64_t N2 = 8192;
        double dpk = 0, dh = 0;
        for (const char* circ : {"howl", "cascade", "prism", "squelch"}) {
            ode_reference_sine(circ, hard, 48000, 427, N2, 2 * N2, 1.0, 16, a, e);
            ode_reference_sine(circ, hard, 48000, 427, N2, 2 * N2, 1.0, 64, b, e);
            double pa = 0, pb = 0;
            for (double v : a) pa = std::max(pa, std::abs(v));
            for (double v : b) pb = std::max(pb, std::abs(v));
            dpk = std::max(dpk, std::abs(pa / pb - 1.0));
            double ea = 0, eb = 0;
            for (std::size_t i = 0; i < a.size(); ++i) { ea += (a[i] - b[i]) * (a[i] - b[i]); eb += b[i] * b[i]; }
            dh = std::max(dh, std::sqrt(ea / std::max(eb, 1e-300)));
        }
        expect(dpk < 1e-4 && dh < 1e-4, "ode_step_halving", fmt("sub 16 vs 64 at Drive 1, fc/fs 1/8: peak %.2g, waveform rms %.2g (both < 1e-4)", dpk, dh));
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
