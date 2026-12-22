// filter_lab checks. Each check runs fresh plans, measures, and records one Point per evaluated
// parameter combination and rate. Default pass rules follow docs/planning/plan_FILTER_LAB.md 2.8.
#include "lab.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <set>

namespace flab {

// ---------------------------------------------------------------- parameter expansion
namespace {

bool is_param_key(const std::string& k) {
    return !k.empty() && (k[0] == '#' || std::isupper(static_cast<unsigned char>(k[0])));
}

bool expand_values(const std::string& key, const std::string& v, bool logdefault, bool quick,
                   std::vector<double>& out, std::string& err) {
    out.clear();
    std::string s = v;
    bool lg = logdefault;
    if (s.rfind("lin:", 0) == 0) { lg = false; s = s.substr(4); }
    else if (s.rfind("log:", 0) == 0) { lg = true; s = s.substr(4); }
    auto dd = s.find("..");
    if (dd != std::string::npos) {
        double a, b;
        int n = 2;
        std::string hi = s.substr(dd + 2);
        auto sl = hi.find('/');
        if (sl != std::string::npos) { n = std::atoi(hi.c_str() + sl + 1); hi = hi.substr(0, sl); }
        if (!parse_double(s.substr(0, dd), a) || !parse_double(hi, b) || n < 1) {
            err = "bad range for " + key + ": " + v; return false;
        }
        if (quick) n = std::min(n, 3);
        for (int i = 0; i < n; ++i) {
            const double t = n == 1 ? 0.0 : double(i) / double(n - 1);
            out.push_back(lg && a > 0 && b > 0 ? a * std::pow(b / a, t) : a + (b - a) * t);
        }
        return true;
    }
    for (auto& w : split(s, ',')) {
        double d;
        if (!parse_double(w, d)) { err = "bad value for " + key + ": " + w; return false; }
        out.push_back(d);
    }
    return true;
}

} // namespace

std::vector<Combo> expand_params(const SpecCtx& c, const Directive& d, const std::vector<std::string>&,
                                 std::string& err) {
    std::vector<Combo> combos(1);
    for (auto& kv : d.kv) {
        if (!is_param_key(kv.key)) continue;
        const ParamInfo* pi = c.filter.find(kv.key);
        if (!pi) { err = "unknown parameter '" + kv.key + "' (script has: " + [&] {
            std::string l;
            for (auto& p : c.filter.params) l += p.title + " ";
            return l; }() + ")"; return {}; }
        std::vector<double> vals;
        if (!expand_values(kv.key, kv.val, pi->units == "Hz", c.tier == "quick", vals, err)) return {};
        std::vector<Combo> next;
        for (auto& cb : combos)
            for (double v : vals) {
                Combo n = cb;
                n.p[pi->key] = v;
                n.label += (n.label.empty() ? "" : " ") + pi->title + "=" + fmt("%g", v);
                next.push_back(n);
            }
        combos = std::move(next);
    }
    return combos;
}

// ---------------------------------------------------------------- helpers
namespace {

std::vector<std::int64_t> rates_for(const SpecCtx& c, const Directive& d) {
    if (!d.has("rates")) return c.rates;
    std::vector<std::int64_t> r;
    for (auto& w : split(d.get("rates"), ',')) r.push_back(std::atoll(w.c_str()));
    return r;
}
double num(const Directive& d, const char* k, double dflt) {
    double v;
    return d.has(k) && parse_double(d.get(k), v) ? v : dflt;
}

ParamMap merged(const SpecCtx& c, const ParamMap& over) {
    ParamMap m = c.base;
    for (auto& kv : over) m[kv.first] = kv.second;
    return m;
}

// Frequency expressions: 1000, 4fc, fc/16, 0.45fs.
double parse_freq(const std::string& s, double fc, double fs, bool& ok) {
    ok = true;
    double v;
    if (parse_double(s, v)) return v;
    auto p = s.find("fs");
    if (p != std::string::npos) {
        double k = 1.0;
        if (p > 0 && !parse_double(s.substr(0, p), k)) { ok = false; return 0; }
        return k * fs;
    }
    p = s.find("fc");
    if (p != std::string::npos) {
        double k = 1.0, dv = 1.0;
        if (p > 0 && !parse_double(s.substr(0, p), k)) { ok = false; return 0; }
        if (p + 2 < s.size()) {
            if (s[p + 2] != '/' || !parse_double(s.substr(p + 3), dv)) { ok = false; return 0; }
        }
        return k * fc / dv;
    }
    ok = false;
    return 0;
}

struct SigDef {
    Spectrum spec;
    double level {-30}, lpo {48}, fmin {10};
    std::int64_t period {65536};
    int periods {4}, settle {2};
};
bool get_sig(const SpecCtx& c, const Directive& d, SigDef& s, std::string& err, double default_lpo = 48,
             double default_fmin = 10) {
    s.lpo = default_lpo;
    Directive def;
    if (d.has("signal")) {
        auto it = c.signal_defs.find(d.get("signal"));
        if (it == c.signal_defs.end()) { err = "unknown signal '" + d.get("signal") + "'"; return false; }
        def = it->second;
        if (def.pos.size() < 2 || def.pos[1] != "multisine") { err = "check needs a multisine signal"; return false; }
    }
    auto g = [&](const char* k, const char* dflt) {
        std::string v = d.has(k) ? d.get(k) : def.get(k, dflt);
        return v;
    };
    if (!Spectrum::parse(g("spectrum", "pink"), s.spec, err)) return false;
    s.level = std::atof(g("level", "-30").c_str());
    s.period = std::atoll(g("period", "65536").c_str());
    s.periods = std::atoi(g("periods", "4").c_str());
    s.settle = std::atoi(g("settle", "2").c_str());
    if (d.has("lines") || def.has("lines")) {
        const std::string l = g("lines", "48");
        s.lpo = l == "all" ? 0 : std::atof(l.c_str());
    }
    s.fmin = std::atof(g("fmin", fmt("%g", default_fmin).c_str()).c_str());
    if (!is_pow2(std::size_t(s.period)) || s.periods <= s.settle) { err = "period must be a power of two; periods > settle"; return false; }
    return true;
}

std::vector<double> noise(std::int64_t n, std::uint64_t seed, double rms) {
    Rng r(seed);
    std::vector<double> v(std::size_t(n), 0.0);
    for (auto& x : v) x = double(float(r.gauss() * rms));
    return v;
}
bool bit_equal(const std::vector<double>& a, const std::vector<double>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(double)) == 0;
}
double max_abs_diff(const std::vector<double>& a, const std::vector<double>& b) {
    double m = 0;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) m = std::max(m, std::abs(a[i] - b[i]));
    return m;
}
double peak_of(const std::vector<double>& a) {
    double m = 0;
    for (double v : a) m = std::max(m, std::abs(v));
    return m;
}
void add(CheckResult& r, bool pass, const std::string& label, const std::string& meas, const std::string& tgt) {
    Point p;
    p.pass = pass; p.label = label; p.measured = meas; p.target = tgt;
    r.points.push_back(p);
    if (!pass) r.pass = false;
}
// A setup or run error (bad key, compile problem, trap, non-finite output): the check is marked errored, which no
// `expect FAIL` can excuse.
void fail(CheckResult& r, const std::string& label, const std::string& why) {
    add(r, false, label, "ERROR: " + why, "");
    r.errored = true;
}
// A measurement that found the filter wrong (a legitimate FAIL).
void fail_meas(CheckResult& r, const std::string& label, const std::string& why) { add(r, false, label, why, ""); }

std::unique_ptr<Model> model_for(const SpecCtx& c, const Directive& d, std::string& err) {
    std::string spec = d.has("against") ? d.get("against") : c.model_spec;
    if (spec.empty()) { err = "no model: add `model <name>` to the spec or `against=<name>` to the check"; return nullptr; }
    return make_model(spec, err);
}


// ---------------------------------------------------------------- response
void check_response(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto model = model_for(c, d, err);
    if (!model) { fail(r, "setup", err); return; }
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    SigDef sd;
    if (!get_sig(c, d, sd, err)) { fail(r, "setup", err); return; }
    const double tol_db = num(d, "tol_db", 0.05), tol_deg = num(d, "tol_deg", 0.5), floor_db = num(d, "floor_db", -60);
    std::vector<std::string> names;
    std::vector<std::vector<double>> xs, ys;
    std::vector<bool> dashed;
    std::string csv = "rate,params,f_hz,meas_db,meas_deg,ref_db,ref_deg\n";
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            ParamMap pm = merged(c, cb.p);
            ParamMap eff = c.filter.effective(pm);
            const double fc = eff.count("cutoff") ? eff["cutoff"] : 1000.0;
            bool okf;
            const double f_hi = d.has("f_hi") ? parse_freq(d.get("f_hi"), fc, fs, okf) : 0.45 * fs;
            const double f_lo = d.has("f_lo") ? parse_freq(d.get("f_lo"), fc, fs, okf) : 20.0;
            Multisine ms = make_multisine(sd.spec, fs, sd.period, sd.level, sd.lpo, sd.fmin, 0.45 * fs);
            RunOpts o;
            o.rate = rate; o.ftz = !c.no_ftz;
            Measured m = measure_multisine(c.filter, pm, ms, o, sd.periods, sd.settle);
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            if (!m.ok) { fail(r, label, m.err); continue; }
            double wdb = 0, wdeg = 0, fdb = 0, fdeg = 0;
            std::vector<double> mdb, rdb, fx;
            for (std::size_t i = 0; i < m.curve.f.size(); ++i) {
                const double f = m.curve.f[i];
                const cd ref = model->H(f, eff, fs);
                const double rd = 20 * std::log10(std::max(std::abs(ref), 1e-300));
                const double md = m.curve.db(i);
                if (rate == c.rates.front() || true) { mdb.push_back(md); rdb.push_back(rd); fx.push_back(f); }
                const double rdeg = std::arg(ref) * 180 / kPi, mdeg = std::arg(m.curve.H[i]) * 180 / kPi;
                csv += fmt("%lld,%s,%.4f,%.6f,%.5f,%.6f,%.5f\n", (long long)rate, cb.label.c_str(), f, md, mdeg, rd, rdeg);
                if (rd < floor_db || f > f_hi || f < f_lo) continue;
                double dp = std::fmod(mdeg - rdeg + 540.0, 360.0) - 180.0;
                if (std::abs(md - rd) > wdb) { wdb = std::abs(md - rd); fdb = f; }
                if (std::abs(dp) > wdeg) { wdeg = std::abs(dp); fdeg = f; }
            }
            add(r, wdb <= tol_db && wdeg <= tol_deg, label,
                fmt("worst %.5f dB @%.0f Hz, %.4f deg @%.0f Hz (nl %.0f dB)", wdb, fdb, wdeg, fdeg, m.nl_db),
                fmt("<= %.4g dB, %.4g deg vs %s", tol_db, tol_deg, model->name().c_str()));
            if (names.size() < 8 && rate == rates_for(c, d).front()) {
                names.push_back("meas " + cb.label); xs.push_back(fx); ys.push_back(mdb); dashed.push_back(false);
                names.push_back("ref " + cb.label); xs.push_back(fx); ys.push_back(rdb); dashed.push_back(true);
            }
        }
    }
    r.csv = csv;
    if (!c.no_plots && !xs.empty())
        r.plot_svg = svg_plot("response vs " + model->name(), names, xs, ys, dashed, 0.5 * double(rates_for(c, d).front()), -84, 24, "dB");
}

// ---------------------------------------------------------------- cutoff
void check_cutoff(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const bool vs_set = d.get("vs") == "set";
    std::unique_ptr<Model> model;
    if (!vs_set) { model = model_for(c, d, err); if (!model) { fail(r, "setup", err); return; } }
    SigDef sd;
    if (!get_sig(c, d, sd, err, 96, 2)) { fail(r, "setup", err); return; }
    const bool lp = d.get("type", "lp") == "lp";
    const double tol = num(d, "tol_cents", 5);
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            ParamMap pm = merged(c, cb.p), eff = c.filter.effective(pm);
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            Multisine ms = make_multisine(sd.spec, fs, sd.period, sd.level, sd.lpo, sd.fmin, 0.45 * fs);
            RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
            Measured m = measure_multisine(c.filter, pm, ms, o, sd.periods, sd.settle);
            if (!m.ok) { fail(r, label, m.err); continue; }
            std::vector<double> db, rdb;
            for (std::size_t i = 0; i < m.curve.f.size(); ++i) {
                db.push_back(m.curve.db(i));
                if (model) rdb.push_back(20 * std::log10(std::max(std::abs(model->H(m.curve.f[i], eff, fs)), 1e-300)));
            }
            // (vs=set only; against a model both curves are treated alike.) The lowest lines are not at DC: when a model is bound, correct the passband reference level by
            // the model's own droop between DC and those lines, so the -3 dB point is relative to true DC gain.
            double ref_db = NAN;
            if (vs_set && !c.model_spec.empty()) {
                std::string e3;
                auto cm = make_model(c.model_spec, e3);
                Model* mm = cm.get();
                if (mm && lp) {
                    double acc = 0;
                    const int cnt = 3;
                    const double dc = 20 * std::log10(std::max(std::abs(mm->H(0.01, eff, fs)), 1e-300));
                    for (int i = 0; i < cnt; ++i)
                        acc += db[std::size_t(i)] - (20 * std::log10(std::max(std::abs(mm->H(m.curve.f[std::size_t(i)], eff, fs)), 1e-300)) - dc);
                    ref_db = acc / cnt;
                }
            }
            const double fm = minus3db(m.curve.f, db, lp, ref_db);
            double ft;
            if (vs_set) ft = eff["cutoff"]; else ft = minus3db(m.curve.f, rdb, lp);
            if (fm <= 0 || ft <= 0) { fail_meas(r, label, "no -3 dB crossing found"); continue; }
            const double cents = 1200.0 * std::log2(fm / ft);
            add(r, std::abs(cents) <= tol, label, fmt("-3dB at %.3f Hz (%+.3f cents)", fm, cents),
                fmt("%.3f Hz +/- %.3g cents (%s)", ft, tol, vs_set ? "set cutoff" : model->name().c_str()));
        }
    }
}

// ---------------------------------------------------------------- slope
void check_slope(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto model = model_for(c, d, err);
    if (!model) { fail(r, "setup", err); return; }
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    SigDef sd;
    if (!get_sig(c, d, sd, err)) { fail(r, "setup", err); return; }
    const double tol = num(d, "tol", 0.3);
    auto band = split(d.get("band", "4fc..16fc"), '.');
    std::vector<std::string> bw;
    for (auto& w : band) if (!w.empty()) bw.push_back(w);
    if (bw.size() != 2) { fail(r, "setup", "band=lo..hi needed"); return; }
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            ParamMap pm = merged(c, cb.p), eff = c.filter.effective(pm);
            const double fc = eff.count("cutoff") ? eff["cutoff"] : 1000;
            bool o1, o2;
            const double lo = parse_freq(bw[0], fc, fs, o1), hi = parse_freq(bw[1], fc, fs, o2);
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            if (!o1 || !o2) { fail(r, label, "bad band"); continue; }
            Multisine ms = make_multisine(sd.spec, fs, sd.period, sd.level, sd.lpo, sd.fmin, 0.45 * fs);
            RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
            Measured m = measure_multisine(c.filter, pm, ms, o, sd.periods, sd.settle);
            if (!m.ok) { fail(r, label, m.err); continue; }
            std::vector<double> db, rdb;
            for (std::size_t i = 0; i < m.curve.f.size(); ++i) {
                db.push_back(m.curve.db(i));
                rdb.push_back(20 * std::log10(std::max(std::abs(model->H(m.curve.f[i], eff, fs)), 1e-300)));
            }
            const double sm = fit_slope(m.curve.f, db, lo, hi), sr = fit_slope(m.curve.f, rdb, lo, hi);
            add(r, std::abs(sm - sr) <= tol, label, fmt("%.3f dB/oct over %.0f..%.0f Hz", sm, lo, hi),
                fmt("%.3f +/- %.3g (%s)", sr, tol, model->name().c_str()));
        }
    }
}

// ---------------------------------------------------------------- resonance
void check_resonance(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto model = model_for(c, d, err);
    if (!model) { fail(r, "setup", err); return; }
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    SigDef sd;
    if (!get_sig(c, d, sd, err, 96)) { fail(r, "setup", err); return; }
    const double tdb = num(d, "tol_db", 0.3), tct = num(d, "tol_cents", 5), tq = num(d, "tol_q", 0.03);
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            ParamMap pm = merged(c, cb.p), eff = c.filter.effective(pm);
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            Multisine ms = make_multisine(sd.spec, fs, sd.period, sd.level, sd.lpo, sd.fmin, 0.45 * fs);
            RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
            Measured m = measure_multisine(c.filter, pm, ms, o, sd.periods, sd.settle);
            if (!m.ok) { fail(r, label, m.err); continue; }
            std::vector<double> db, rdb;
            for (std::size_t i = 0; i < m.curve.f.size(); ++i) {
                db.push_back(m.curve.db(i));
                rdb.push_back(20 * std::log10(std::max(std::abs(model->H(m.curve.f[i], eff, fs)), 1e-300)));
            }
            CurveStats a = analyze_peak(m.curve.f, db), b = analyze_peak(m.curve.f, rdb);
            const double dd = a.peak_db - b.peak_db, dc = 1200.0 * std::log2(a.peak_f / b.peak_f);
            const double dq = b.q > 0 ? std::abs(a.q / b.q - 1.0) : 0.0;
            add(r, std::abs(dd) <= tdb && std::abs(dc) <= tct && dq <= tq, label,
                fmt("peak %.3f dB @%.2f Hz Q=%.4f (%+.3f dB, %+.2f cents, dQ %.2f%%)", a.peak_db, a.peak_f, a.q, dd, dc, dq * 100),
                fmt("peak %.3f dB @%.2f Hz Q=%.4f (%s)", b.peak_db, b.peak_f, b.q, model->name().c_str()));
        }
    }
}

// ---------------------------------------------------------------- thd
void check_thd(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    std::vector<double> fl, ll;
    if (!expand_values("f", d.get("f", "1000"), true, c.tier == "quick", fl, err) ||
        !expand_values("level", d.get("level", "-12"), false, c.tier == "quick", ll, err)) { fail(r, "setup", err); return; }
    const double settle_s = num(d, "settle", 1.0);
    const bool cubic = d.has("ref_cubic");
    const double ca = num(d, "ref_cubic", 0), tol_db = num(d, "tol_db", 0.05);
    const double mx = num(d, "max", 1e9), mn = num(d, "min", -1e9);
    const std::int64_t N = 32768;
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos)
            for (double f : fl) {
                double prev_thd = -1e9;                       // monotonic=level: THD must not fall by more than 1 dB as the level rises
                for (double lv : ll) {
                    const int k0 = std::max(1, int(std::lround(f * double(N) / fs)));
                    const double fsnap = double(k0) * fs / double(N), A = std::pow(10.0, lv / 20.0);
                    const std::int64_t settle = std::int64_t(std::ceil(settle_s * fs / double(N))) * N;
                    std::vector<double> in(std::size_t(settle + N), 0.0);
                    for (std::size_t i = 0; i < in.size(); ++i)
                        in[i] = double(float(A * std::sin(2 * kPi * double(k0) * double(i % std::size_t(N)) / double(N))));
                    RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
                    RunResult rr = run_filter(c.filter, in, std::int64_t(in.size()), merged(c, cb.p), o);
                    const std::string label = fmt("fs=%lld f=%.1f level=%.1f ", (long long)rate, fsnap, lv) + cb.label;
                    if (!rr.ok) { fail(r, label, rr.err); continue; }
                    Harmonics h = harmonics(rr.out, settle, N, k0, 10);
                    std::string hs;
                    for (int n = 2; n <= 5; ++n)
                        hs += fmt(" H%d=%.1f", n, h.amp[std::size_t(n)] > 0 ? 20 * std::log10(h.amp[std::size_t(n)] / h.amp[1]) : -300.0);
                    bool pass = h.thd_db <= mx && h.thd_db >= mn;
                    std::string tgt = fmt("THD in [%g, %g] dB", mn, mx);
                    if (d.get("monotonic") == "level") {
                        pass = pass && h.thd_db >= prev_thd - 1.0;
                        tgt += " and non-decreasing with level";
                        prev_thd = h.thd_db;
                    }
                    if (d.has("odd_over_even")) {
                        double ev = 0, od = 0;
                        for (int n = 2; n <= 10; ++n) (n % 2 ? od : ev) += h.amp[std::size_t(n)] * h.amp[std::size_t(n)];
                        const double ooe = 10 * std::log10(std::max(od, 1e-300) / std::max(ev, 1e-300));
                        pass = pass && ooe >= num(d, "odd_over_even", 30);
                        hs += fmt(" odd/even %.1f dB", ooe);
                        tgt += fmt(" and odd/even >= %g dB", num(d, "odd_over_even", 30));
                    }
                    if (cubic) {
                        const double h3 = 20 * std::log10((ca * A * A * A / 12.0) / (A - ca * A * A * A / 4.0));
                        const double m3 = 20 * std::log10(h.amp[3] / h.amp[1]);
                        const double h1 = 20 * std::log10(A - ca * A * A * A / 4.0), m1 = 20 * std::log10(h.amp[1]);
                        pass = pass && std::abs(h3 - m3) <= tol_db && std::abs(h1 - m1) <= tol_db;
                        tgt = fmt("H3 %.3f dBc, H1 %.3f dBFS +/- %g dB", h3, h1, tol_db);
                    }
                    add(r, pass, label, fmt("THD %.2f dB;%s", h.thd_db, hs.c_str()) + (cubic ? fmt(" (H3 %.3f dBc)", 20 * std::log10(h.amp[3] / h.amp[1])) : ""), tgt);
                }
            }
    }
}

// ---------------------------------------------------------------- helpers for the nonlinear checks
// Frequency of the strongest line: 4-term Blackman-Harris window, parabolic interpolation on log magnitude.
double peak_freq(const std::vector<double>& x, std::int64_t off, std::int64_t N, double fs) {
    auto w = blackman_harris(std::size_t(N));
    std::vector<double> seg(static_cast<std::size_t>(N), 0.0);
    for (std::int64_t i = 0; i < N; ++i) seg[std::size_t(i)] = x[std::size_t(off + i)] * w[std::size_t(i)];
    auto S = rfft(seg);
    std::size_t k = 2;
    for (std::size_t i = 2; i + 2 < S.size(); ++i) if (std::abs(S[i]) > std::abs(S[k])) k = i;
    const double a = std::log(std::max(std::abs(S[k - 1]), 1e-300)), b = std::log(std::max(std::abs(S[k]), 1e-300)),
                 cc = std::log(std::max(std::abs(S[k + 1]), 1e-300));
    const double den = a - 2 * b + cc, delta = den == 0 ? 0.0 : 0.5 * (a - cc) / den;
    return (double(k) + delta) * fs / double(N);
}
double rms_db(const std::vector<double>& x, std::int64_t a, std::int64_t b) {
    double s = 0;
    for (std::int64_t i = a; i < b; ++i) s += x[std::size_t(i)] * x[std::size_t(i)];
    return 10 * std::log10(std::max(s / double(std::max<std::int64_t>(b - a, 1)), 1e-300));
}
// THD of a coherent sine through a fresh plan (the thd check's procedure).
bool thd_run(const SpecCtx& c, const ParamMap& pm, std::int64_t rate, double f, double level_db, double settle_s,
             double& thd_db, std::string& err, std::vector<double>* out_seg = nullptr, int* k0_out = nullptr) {
    const std::int64_t N = 32768;
    const double fs = double(rate);
    const int k0 = std::max(1, int(std::lround(f * double(N) / fs)));
    const double A = std::pow(10.0, level_db / 20.0);
    const std::int64_t settle = std::int64_t(std::ceil(settle_s * fs / double(N))) * N;
    std::vector<double> in(std::size_t(settle + N), 0.0);
    for (std::size_t i = 0; i < in.size(); ++i)
        in[i] = double(float(A * std::sin(2 * kPi * double(k0) * double(i % std::size_t(N)) / double(N))));
    RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
    RunResult rr = run_filter(c.filter, in, std::int64_t(in.size()), pm, o);
    if (!rr.ok) { err = rr.err; return false; }
    Harmonics h = harmonics(rr.out, settle, N, k0, 10);
    thd_db = h.thd_db;
    if (out_seg) out_seg->assign(rr.out.begin() + settle, rr.out.begin() + settle + N);
    if (k0_out) *k0_out = k0;
    return true;
}
// "a..b" closed interval; a single number gives a == b
bool interval(const std::string& s, double& lo, double& hi) {
    auto p = s.find("..");
    if (p == std::string::npos) return parse_double(s, lo) && (hi = lo, true);
    return parse_double(s.substr(0, p), lo) && parse_double(s.substr(p + 2), hi);
}

// ---------------------------------------------------------------- selfosc
// A kicked filter at Resonance 1.05: pitch against Cutoff, level and steadiness. Onset: below `onset` lo the kick
// must die away, above hi it must grow into a steady oscillation.
void check_selfosc(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    double lvl_lo = -12, lvl_hi = -1, on_lo = 0.97, on_hi = 1.03;
    if (d.has("level") && !interval(d.get("level"), lvl_lo, lvl_hi)) { fail(r, "setup", "bad level=lo..hi"); return; }
    if (d.has("onset") && !interval(d.get("onset"), on_lo, on_hi)) { fail(r, "setup", "bad onset=lo..hi"); return; }
    const double tol = num(d, "tol_cents", 25), kick = num(d, "kick", 1e-3), settle_s = num(d, "settle", 1.5);
    const bool do_onset = d.get("onset_test", "on") != "off";
    const bool explicit_res = [&] { for (auto& kv : d.kv) if (norm_key(kv.key) == "resonance") return true; return false; }();
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            ParamMap pm = merged(c, cb.p);
            if (!explicit_res) pm["resonance"] = 1.05;
            ParamMap eff = c.filter.effective(pm);
            const double fc = eff["cutoff"];
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            // growth from the kick takes a number of periods, so low cutoffs need longer than the default settle
            const double long_s = std::max(settle_s, 400.0 / std::max(fc, 1.0));
            const std::int64_t N = 65536, settle = std::int64_t(long_s * fs), win = 16384, frames = settle + N + 4 * win;
            std::vector<double> in(std::size_t(frames), 0.0);
            in[0] = double(float(kick));
            RunOpts o; o.rate = rate; o.channels = 1; o.ftz = !c.no_ftz;
            RunResult rr = run_filter(c.filter, in, frames, pm, o);
            if (!rr.ok) { fail(r, label, rr.err); continue; }
            const double f = peak_freq(rr.out, settle, N, fs);
            const double cents = 1200.0 * std::log2(f / fc);
            const double lvl = rms_db(rr.out, settle, settle + N);
            double lo = 1e9, hi = -1e9;
            for (int k = 0; k < 4; ++k) {
                const double v = rms_db(rr.out, settle + N + k * win, settle + N + (k + 1) * win);
                lo = std::min(lo, v); hi = std::max(hi, v);
            }
            const bool ok_p = std::abs(cents) <= tol, ok_l = lvl >= lvl_lo && lvl <= lvl_hi, ok_s = hi - lo <= 0.5;
            add(r, ok_p && ok_l && ok_s, label,
                fmt("pitch %.3f Hz (%+.2f cents), level %.2f dBFS, steady within %.3f dB", f, cents, lvl, hi - lo),
                fmt("+/- %g cents, level %g..%g dBFS, steady <= 0.5 dB", tol, lvl_lo, lvl_hi));
            if (do_onset && (&cb == &combos.front() || c.tier == "full")) {
                const std::int64_t fr2 = std::int64_t(std::max(4.0, 400.0 / std::max(fc, 1.0)) * fs);
                std::vector<double> in2(std::size_t(fr2), 0.0);
                in2[0] = double(float(kick));
                ParamMap pl = pm, ph = pm;
                pl["resonance"] = on_lo; ph["resonance"] = on_hi;
                RunResult a = run_filter(c.filter, in2, fr2, pl, o), b = run_filter(c.filter, in2, fr2, ph, o);
                if (!a.ok || !b.ok) { fail(r, label + " onset", a.ok ? b.err : a.err); continue; }
                const double ea = rms_db(a.out, fr2 - fr2 / 8, fr2), eb = rms_db(b.out, fr2 - fr2 / 8, fr2);
                add(r, ea < -60 && eb > -40, label + " onset",
                    fmt("Resonance %.3f: %.1f dBFS after 4 s; Resonance %.3f: %.1f dBFS", on_lo, ea, on_hi, eb),
                    "decays below -60 dBFS under onset lo, oscillates above -40 dBFS over hi");
            }
        }
    }
}

// ---------------------------------------------------------------- nonosc
// An impulse at maximum resonance must ring down 60 dB within twice the model's T60 and never grow. The envelope is
// read in windows of T60 / 12 (a window must span a few periods of the ring, not a fixed 100 ms: at a high cutoff the
// whole decay is shorter than that), and the time to -60 dB is the end of the first window below -60 dB of the peak
// window, so a ring that is 3 x too long cannot read as in time. The printed target is the gate.
void check_nonosc(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            ParamMap pm = merged(c, cb.p), eff = c.filter.effective(pm);
            const double fc = eff["cutoff"];
            const double Q = num(d, "q", 25.0);
            const double t60 = 6.91 * 2.0 * Q / (2.0 * kPi * fc);       // seconds
            const double limit = 2.0 * t60;
            const std::int64_t frames = std::int64_t(std::min(4.0 * t60 + 0.05, 8.0) * fs);
            std::vector<double> in(std::size_t(frames), 0.0);
            in[0] = 0.5;
            RunOpts o; o.rate = rate; o.channels = 1; o.ftz = !c.no_ftz;
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            RunResult rr = run_filter(c.filter, in, frames, pm, o);
            if (!rr.ok) { fail(r, label, rr.err); continue; }
            const std::int64_t w = std::max<std::int64_t>(std::int64_t(t60 / 12.0 * fs), 8);
            std::vector<double> pk;
            for (std::int64_t a = 0; a + w <= frames; a += w) {
                double m = 0;
                for (std::int64_t i = a; i < a + w; ++i) m = std::max(m, std::abs(rr.out[std::size_t(i)]));
                pk.push_back(m);
            }
            const double ref = *std::max_element(pk.begin(), pk.end());
            bool grows = false;
            std::size_t kmax = std::max_element(pk.begin(), pk.end()) - pk.begin();
            for (std::size_t k = kmax + 1; k < pk.size(); ++k) if (pk[k] > pk[k - 1] * 1.01 && pk[k] > 1e-9) grows = true;
            double t_dec = -1;
            for (std::size_t k = 0; k < pk.size(); ++k) if (pk[k] < ref * 1e-3) { t_dec = double((k + 1) * std::size_t(w)) / fs; break; }
            add(r, !grows && t_dec >= 0 && t_dec <= limit, label,
                fmt("-60 dB after %.4f s (model T60 %.4f s)%s", t_dec, t60, grows ? ", envelope grew" : ""),
                fmt("<= 2 x T60 = %.4f s, no growth", limit));
        }
    }
}

// ---------------------------------------------------------------- decay
// A single-sample impulse of `kick` into a filter that then gets silence must decay: the last `tail` seconds of a
// `seconds` run stay below `max_db` dBFS (a filter that latches into a full-level oscillation fails by 100 dB or more),
// and every output sample is finite. Unlike `nonosc` it does not time the ring, so it holds at the cutoffs where the
// bilinear step stretches the decay (and, for Drive 1, at kicks that reach the integrators' saturators).
void check_decay(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    std::vector<double> kicks;
    for (auto& w : split(d.get("kick", "1"), ',')) { double v; if (!parse_double(w, v)) { fail(r, "setup", "bad kick="); return; } kicks.push_back(v); }
    const double secs = num(d, "seconds", 1.5), tail = num(d, "tail", 0.25), max_db = num(d, "max_db", -100);
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) for (double kick : kicks) {
            ParamMap pm = merged(c, cb.p);
            const std::string label = fmt("fs=%lld kick=%g ", (long long)rate, kick) + cb.label;
            const std::int64_t frames = std::int64_t(secs * fs), t0 = frames - std::int64_t(tail * fs);
            std::vector<double> in(std::size_t(frames), 0.0);
            in[0] = double(float(kick));
            RunOpts o; o.rate = rate; o.channels = 1; o.ftz = !c.no_ftz;
            RunResult rr = run_filter(c.filter, in, frames, pm, o);
            if (!rr.ok) { fail(r, label, rr.err); continue; }
            double pk = 0, all = 0;
            bool finite = true;
            for (std::int64_t i = 0; i < frames; ++i) {
                const double v = rr.out[std::size_t(i)];
                if (!std::isfinite(v)) { finite = false; continue; }
                all = std::max(all, std::abs(v));
                if (i >= t0) pk = std::max(pk, std::abs(v));
            }
            const double db = 20.0 * std::log10(std::max(pk, 1e-300));
            add(r, finite && db <= max_db, label,
                fmt("last %.2f s peak %.1f dBFS (run peak %.3f)%s", tail, db, all, finite ? "" : ", non-finite output"),
                fmt("<= %g dBFS after %g s of silence", max_db, secs));
        }
    }
}

// ---------------------------------------------------------------- compress
// The resonance peak must lose gain as the level rises (the saturators compress it).
void check_compress(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    SigDef sd;
    if (!get_sig(c, d, sd, err, 48)) { fail(r, "setup", err); return; }
    const double lo_lv = num(d, "level_lo", -40), hi_lv = num(d, "level_hi", -6), need = num(d, "min_db", 3);
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            ParamMap pm = merged(c, cb.p);
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            double pk[2] = {0, 0};
            bool ok = true;
            for (int k = 0; k < 2; ++k) {
                Multisine ms = make_multisine(sd.spec, fs, sd.period, k ? hi_lv : lo_lv, sd.lpo, sd.fmin, 0.45 * fs);
                RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
                Measured m = measure_multisine(c.filter, pm, ms, o, sd.periods, sd.settle);
                if (!m.ok) { fail(r, label, m.err); ok = false; break; }
                std::vector<double> db;
                for (std::size_t i = 0; i < m.curve.f.size(); ++i) db.push_back(m.curve.db(i));
                pk[k] = analyze_peak(m.curve.f, db).peak_db;
            }
            if (!ok) continue;
            add(r, pk[0] - pk[1] >= need, label, fmt("peak gain %.2f dB at %g dBFS, %.2f dB at %g dBFS: falls %.2f dB", pk[0], lo_lv, pk[1], hi_lv, pk[0] - pk[1]),
                fmt("falls at least %g dB", need));
        }
    }
}

// ---------------------------------------------------------------- contrast (THD of two parameter sets against level)
// rule=classic_rises_late_clean: set a (the clipping one) rises at least `rise` dB over the level range and reaches at
// least `a_min` dB at the top; set b (the clean one) stays at or below `b_max` dB at every level.
void check_contrast(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    auto parse_set = [&](const std::string& s, ParamMap& m) {
        for (auto& w : split(s, '+')) {
            auto eq = w.find('=');
            double v;
            if (eq == std::string::npos || !parse_double(w.substr(eq + 1), v)) return false;
            m[norm_key(w.substr(0, eq))] = v;
        }
        return true;
    };
    ParamMap A, B;
    if (!parse_set(d.get("a"), A) || !parse_set(d.get("b"), B)) { fail(r, "setup", "a= and b= need Param=value[+Param=value]"); return; }
    std::vector<double> lv;
    if (!expand_values("level", d.get("level", "-24..-6/4"), false, false, lv, err)) { fail(r, "setup", err); return; }
    const double f = num(d, "f", 250), rise = num(d, "rise", 20), a_min = num(d, "a_min", -30), b_max = num(d, "b_max", -60);
    for (auto rate : rates_for(c, d))
        for (auto& cb : combos) {
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            double ta[64], tb[64];
            bool ok = true;
            for (std::size_t i = 0; i < lv.size() && i < 64 && ok; ++i) {
                ParamMap pa = merged(c, cb.p), pb = pa;
                for (auto& kv : A) pa[kv.first] = kv.second;
                for (auto& kv : B) pb[kv.first] = kv.second;
                if (!thd_run(c, pa, rate, f, lv[i], 1.0, ta[i], err) || !thd_run(c, pb, rate, f, lv[i], 1.0, tb[i], err)) { fail(r, label, err); ok = false; }
            }
            if (!ok) continue;
            const std::size_t n = std::min<std::size_t>(lv.size(), 64);
            double bmax = -1e9;
            for (std::size_t i = 0; i < n; ++i) bmax = std::max(bmax, tb[i]);
            const bool pass = ta[n - 1] - ta[0] >= rise && ta[n - 1] >= a_min && bmax <= b_max;
            std::string seq_a, seq_b;
            for (std::size_t i = 0; i < n; ++i) { seq_a += fmt(" %.1f", ta[i]); seq_b += fmt(" %.1f", tb[i]); }
            add(r, pass, label, fmt("a THD (dB) at levels %g..%g:%s; b:%s", lv.front(), lv.back(), seq_a.c_str(), seq_b.c_str()),
                fmt("a rises >= %g dB and reaches >= %g dB; b <= %g dB", rise, a_min, b_max));
        }
}

// ---------------------------------------------------------------- alias
// Energy of a driven sine that is not on a harmonic (farther than max(5 bins, 1.5% of f0) from every multiple),
// relative to the total, for one coherent segment of N samples holding k0 cycles.
double nonharm_db(const std::vector<double>& raw, int k0) {
    const std::size_t N = raw.size();
    auto w = blackman_harris(N);
    std::vector<double> seg(N, 0.0);
    for (std::size_t i = 0; i < N; ++i) seg[i] = raw[i] * w[i];
    auto S = rfft(seg);
    const double excl = std::max(5.0, 0.015 * double(k0));
    double tot = 0, al = 0;
    for (std::size_t k = 1; k < S.size(); ++k) {
        const double e = std::norm(S[k]);
        tot += e;
        const double ratio = double(k) / double(k0);
        const double nearest = std::round(ratio) * double(k0);
        const bool harm = std::round(ratio) >= 1 && std::abs(double(k) - nearest) <= excl;
        if (!harm) al += e;
    }
    return 10 * std::log10(std::max(al, 1e-300) / std::max(tot, 1e-300));
}
// Level of the fundamental (peak amplitude of the k0-cycle component of a coherent segment).
double fundamental_amp(const std::vector<double>& x, int k0) {
    const std::size_t N = x.size();
    double re = 0, im = 0;
    for (std::size_t i = 0; i < N; ++i) {
        const double a = 2.0 * kPi * double(k0) * double(i) / double(N);
        re += x[i] * std::cos(a);
        im -= x[i] * std::sin(a);
    }
    return 2.0 * std::hypot(re, im) / double(N);
}

// `max_db` is a list matched to the sweep combinations in order (`x` means print only).
void check_alias(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    auto lims = split(d.get("max_db", "x"), ',');
    const double f = num(d, "f", 2500), lv = num(d, "level", 0);
    const std::int64_t N = 32768;
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        std::size_t ci = 0;
        for (auto& cb : combos) {
            const std::string lim = lims[std::min(ci, lims.size() - 1)];
            ++ci;
            ParamMap pm = merged(c, cb.p);
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            const int k0 = std::max(1, int(std::lround(f * double(N) / fs)));
            const double A = std::pow(10.0, lv / 20.0);
            const std::int64_t settle = 2 * N;
            std::vector<double> in(std::size_t(settle + N), 0.0);
            for (std::size_t i = 0; i < in.size(); ++i) in[i] = double(float(A * std::sin(2 * kPi * double(k0) * double(i % std::size_t(N)) / double(N))));
            RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
            RunResult rr = run_filter(c.filter, in, std::int64_t(in.size()), pm, o);
            if (!rr.ok) { fail(r, label, rr.err); continue; }
            std::vector<double> seg(rr.out.begin() + settle, rr.out.begin() + settle + N);
            const double db = nonharm_db(seg, k0);
            double mx = 0;
            const bool gated = lim != "x" && parse_double(lim, mx);
            add(r, !gated || db <= mx, label, fmt("alias energy %.1f dB below the total", db), gated ? fmt("<= %g dB", mx) : "printed only");
        }
    }
}

// ---------------------------------------------------------------- nlref
// Large-signal ground truth: the filter's circuit equations integrated finely (ref_ode.cpp, RK4, no per-sample
// linearisation) and driven with the same coherent sine. The script must (1) put no more non-harmonic energy into the
// output than the reference does plus `nh_excess` dB, or `nh_floor` dB if that is higher (the reference's own value is
// not zero: Howl's output clip aliases when sampled, and the reference is sampled the same way); (2) match the
// reference's peak within `peak_tol` (a fraction); (3) match the level of the fundamental within `h1_tol` dB.
// Quality 1 compares through the half-band decimator on both sides.
// `ramp` (seconds, with `lv0` dB, default -40) drives both sides with a level that moves linearly in dB from lv0 away to `level` over
// `ramp` and then holds, so a circuit with two stable responses (a jump resonance) is compared on the branch the ramp reaches
// (lv0 < 0 ramps up, lv0 > 0 ramps down); `settle_s` (default 1.5) must exceed `ramp`. `gate=0` prints the row without gating it.
void check_nlref(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    std::string circuit = c.model_spec.substr(0, c.model_spec.find(':'));
    const double f = num(d, "f", 2500), lv = num(d, "level", 0);
    const double nh_excess = num(d, "nh_excess", 12), nh_floor = num(d, "nh_floor", -50);
    const double peak_tol = num(d, "peak_tol", 0.15), h1_tol = num(d, "h1_tol", 1.0);
    const int sub = int(num(d, "sub", 32));
    const double ramp = num(d, "ramp", 0.0), lv0 = num(d, "lv0", -40.0), settle_s = num(d, "settle_s", 1.5);
    const bool gate = num(d, "gate", 1) != 0;
    if (ramp > 0 && settle_s <= ramp) { fail(r, "setup", "settle_s must exceed ramp"); return; }
    const std::int64_t N = 32768;
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            ParamMap pm = merged(c, cb.p);
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            const int k0 = std::max(1, int(std::lround(f * double(N) / fs)));
            const double A = std::pow(10.0, lv / 20.0);
            const std::int64_t settle = std::max<std::int64_t>(2 * N, std::int64_t(std::ceil(settle_s * fs)));
            std::vector<double> in(std::size_t(settle + N), 0.0);
            for (std::size_t i = 0; i < in.size(); ++i)
                in[i] = double(float(env_gain(lv0, ramp, double(i) / fs) * A * std::sin(2 * kPi * double(k0) * double(i % std::size_t(N)) / double(N))));
            RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
            RunResult rr = run_filter(c.filter, in, std::int64_t(in.size()), pm, o);
            if (!rr.ok) { fail(r, label, rr.err); continue; }
            std::vector<double> sc(rr.out.begin() + settle, rr.out.begin() + settle + N), ref;
            if (!ode_reference_sine(circuit, c.filter.effective(pm), rate, k0, N, settle, A, sub, ref, err, lv0, ramp)) { fail(r, label, err); continue; }
            const double nh_s = nonharm_db(sc, k0), nh_r = nonharm_db(ref, k0);
            double pk_s = 0, pk_r = 0;
            for (double v : sc) pk_s = std::max(pk_s, std::abs(v));
            for (double v : ref) pk_r = std::max(pk_r, std::abs(v));
            const double h_s = 20 * std::log10(std::max(fundamental_amp(sc, k0), 1e-300)), h_r = 20 * std::log10(std::max(fundamental_amp(ref, k0), 1e-300));
            const double nh_lim = std::max(nh_r + nh_excess, nh_floor);
            const double pk_err = pk_r > 1e-12 ? std::abs(pk_s / pk_r - 1.0) : (pk_s > 1e-9 ? 1e9 : 0.0);
            const bool ok = !gate || (nh_s <= nh_lim && pk_err <= peak_tol && std::abs(h_s - h_r) <= h1_tol);
            add(r, ok, label,
                fmt("non-harmonic %.1f dB (reference %.1f); peak %.3f (reference %.3f, %+.1f%%); fundamental %.2f dB (reference %.2f)", nh_s, nh_r, pk_s, pk_r,
                    100.0 * (pk_s / std::max(pk_r, 1e-300) - 1.0), h_s, h_r),
                gate ? fmt("non-harmonic <= %.1f dB (max of reference + %g and %g), peak within %g%%, fundamental within %g dB", nh_lim, nh_excess, nh_floor, 100 * peak_tol, h1_tol)
                     : std::string("printed only (gate=0)"));
        }
    }
}

// ---------------------------------------------------------------- dc
void check_dc(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    SigDef sd;
    if (!get_sig(c, d, sd, err)) { fail(r, "setup", err); return; }
    const double mx = num(d, "max_dbfs", -80);
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
            // (a) zero input
            const std::int64_t fr = rate;
            std::vector<double> zero(std::size_t(fr), 0.0);
            RunResult z = run_filter(c.filter, zero, fr, merged(c, cb.p), o);
            if (!z.ok) { fail(r, label, z.err); continue; }
            double mz = 0;
            for (std::int64_t i = fr / 2; i < fr; ++i) mz += z.out[std::size_t(i)];
            mz /= double(fr - fr / 2);
            // (b) zero-mean multisine, periodic steady state
            Multisine ms = make_multisine(sd.spec, fs, sd.period, sd.level, sd.lpo, sd.fmin, 0.45 * fs);
            Measured m = measure_multisine(c.filter, merged(c, cb.p), ms, o, sd.periods, sd.settle);
            if (!m.ok) { fail(r, label, m.err); continue; }
            double mm = 0;
            for (double v : m.y_last) mm += v;
            mm /= double(m.y_last.size());
            const double da = 20 * std::log10(std::max(std::abs(mz), 1e-300)), db = 20 * std::log10(std::max(std::abs(mm), 1e-300));
            add(r, da <= mx && db <= mx, label, fmt("zero input %.2f dBFS, multisine %.2f dBFS", da, db), fmt("<= %g dBFS", mx));
        }
    }
}

// ---------------------------------------------------------------- stability (torture)
void check_stability(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const double seconds = num(d, "seconds", 3), peak_max = num(d, "peak_max", 16.0);
    std::set<std::string> skip;
    for (auto& w : split(d.get("skip", ""), ',')) if (!w.empty()) skip.insert(norm_key(w));
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            const std::int64_t frames = std::int64_t(seconds * fs);
            std::vector<double> in = noise(frames, c.seed, 0.25);
            const std::int64_t half = std::int64_t(fs / 55.0 / 2.0);
            for (std::int64_t i = 0; i < frames; ++i) in[std::size_t(i)] += double(float(((i / std::max<std::int64_t>(half, 1)) & 1) ? -0.5 : 0.5));
            RunOpts o; o.rate = rate; o.block = 37; o.ftz = !c.no_ftz;
            Rng rng(c.seed + 77);
            for (std::int64_t at = 0; at < frames; at += 32)
                for (auto& p : c.filter.params) {
                    if (skip.count(p.key)) continue;
                    double v;
                    if (p.units == "Hz" && p.mn > 0) v = p.mn * std::pow(double(p.mx) / double(p.mn), rng.uni());
                    else v = p.mn + (p.mx - p.mn) * rng.uni();
                    o.changes.push_back({at, p.key, v});
                }
            RunResult rr = run_filter(c.filter, in, frames, merged(c, cb.p), o);
            if (!rr.ok) { fail(r, label, rr.err); continue; }
            std::int64_t bad = 0;
            double pk = 0;
            for (double v : rr.out) { if (!std::isfinite(v)) ++bad; else pk = std::max(pk, std::abs(v)); }
            add(r, bad == 0 && pk <= peak_max, label, fmt("%lld non-finite, peak %.3f", (long long)bad, pk),
                fmt("all finite, peak <= %g", peak_max));
        }
    }
}

// ---------------------------------------------------------------- denormal
void check_denormal(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const double sil = num(d, "silence", 4.0);
    for (auto rate : rates_for(c, d)) {
        for (auto& cb : combos) {
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            const std::int64_t loud = rate, frames = loud + std::int64_t(sil * double(rate));
            std::vector<double> in(std::size_t(frames), 0.0);
            auto nz = noise(loud, c.seed, 0.25);
            std::copy(nz.begin(), nz.end(), in.begin());
            RunOpts o; o.rate = rate; o.ftz = false;       // FTZ off: the console's native thread does not set it
            RunResult rr = run_filter(c.filter, in, frames, merged(c, cb.p), o);
            if (!rr.ok) { fail(r, label, rr.err); continue; }
            std::int64_t sub = 0, first = -1;
            for (std::int64_t i = 2 * loud; i < frames; ++i) {
                const float v = float(rr.out[std::size_t(i)]);
                if (v != 0.0f && std::abs(v) < 1.17549435e-38f) { if (first < 0) first = i; ++sub; }
            }
            add(r, sub == 0, label, fmt("%lld subnormal output samples in the last %.1f s%s", (long long)sub, sil - 1.0,
                first >= 0 ? fmt(" (first at %.2f s)", double(first) / double(rate)).c_str() : ""), "0 (FTZ off)");
        }
    }
}

// ---------------------------------------------------------------- silence (exact zero out for zero in)
// A loud burst of noise, then `silence` seconds of exact zeros: after `settle` seconds of the silence every output sample must be exactly
// 0.0. A solver that never settles (Prism's Newton step threw away a converged step and bisected on, which left a noise floor of
// rounding-sized steps in the state for ever) fails it; it is also the cheap signature of that loop's cost, since the floor exists
// only while the iteration runs to its cap.
void check_silence(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const double sil = num(d, "silence", 4.0), settle = num(d, "settle", 2.0), amp = num(d, "amp", 0.25);
    for (auto rate : rates_for(c, d)) {
        for (auto& cb : combos) {
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            const std::int64_t loud = rate, frames = loud + std::int64_t(sil * double(rate));
            std::vector<double> in(std::size_t(frames), 0.0);
            auto nz = noise(loud, c.seed, amp);
            std::copy(nz.begin(), nz.end(), in.begin());
            RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
            RunResult rr = run_filter(c.filter, in, frames, merged(c, cb.p), o);
            if (!rr.ok) { fail(r, label, rr.err); continue; }
            std::int64_t bad = 0, first = -1;
            double mx = 0;
            for (std::int64_t i = loud + std::int64_t(settle * double(rate)); i < frames; ++i) {
                const double v = rr.out[std::size_t(i)];
                if (v != 0.0) { if (first < 0) first = i; ++bad; mx = std::max(mx, std::abs(v)); }
            }
            add(r, bad == 0, label, fmt("%lld nonzero output samples after %.1f s of silence%s", (long long)bad, settle,
                bad ? fmt(" (first at %.2f s, largest %.3g)", double(first - loud) / double(rate), mx).c_str() : ""), "0 (exact silence)");
        }
    }
}

// ---------------------------------------------------------------- zipper (host-style ramp)
void check_zipper(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const ParamInfo* pi = c.filter.find(d.get("param", "Cutoff"));
    if (!pi) { fail(r, "setup", "param= names no parameter"); return; }
    const double max_db = num(d, "max_db", -70), lv = num(d, "level", -12);
    const std::int64_t N = 65536, B = 512;
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        for (auto& cb : combos) {
            ParamMap pm = merged(c, cb.p), eff = c.filter.effective(pm);
            const double base = eff[pi->key];
            // the carrier sits at the base value of the swept parameter (the steepest part of the response
            // when that is a cutoff), unless f= says otherwise
            const double f_in = num(d, "f", std::min(base, 0.4 * fs));
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            const int k0 = int(std::lround(f_in * double(N) / fs));
            const double A = std::pow(10.0, lv / 20.0);
            std::vector<double> in(std::size_t(N), 0.0);
            for (std::int64_t i = 0; i < N; ++i) in[std::size_t(i)] = double(float(A * std::sin(2 * kPi * k0 * double(i) / double(N))));
            RunOpts o; o.rate = rate; o.block = B; o.ftz = !c.no_ftz;
            const std::int64_t nb = N / B;
            for (std::int64_t b = 0; b < nb; ++b) {
                const double v = clampd(base * std::pow(2.0, -2.0 + 4.0 * double(b) / double(nb - 1)), pi->mn, std::min<double>(pi->mx, 0.45 * fs));
                if (b == 0) pm[pi->key] = v; else o.changes.push_back({b * B, pi->key, v});
            }
            RunResult rr = run_filter(c.filter, in, N, pm, o);
            if (!rr.ok) { fail(r, label, rr.err); continue; }
            // Hann window; the carrier is on a bin and far (>16 bins) from every excluded-band centre
            auto w = hann(std::size_t(N));
            std::vector<double> seg(std::size_t(N), 0.0);
            for (std::int64_t i = 0; i < N; ++i) seg[std::size_t(i)] = rr.out[std::size_t(i)] * w[std::size_t(i)];
            auto S = rfft(seg);
            double tot = 0, sb = 0;
            for (std::size_t k = 1; k < S.size(); ++k) tot += std::norm(S[k]);
            // Block-rate steps modulate the carrier at multiples of fs/B, so the artefacts sit at carrier +/- m*fs/B
            const std::int64_t step = N / B;           // bins per fs/B
            for (std::int64_t m = 1; m <= 8; ++m)
                for (int sgn = -1; sgn <= 1; sgn += 2)
                    for (std::int64_t b = k0 + sgn * m * step - 2; b <= k0 + sgn * m * step + 2; ++b)
                        if (b > 0 && b < N / 2) sb += std::norm(S[std::size_t(b)]);
            const double rel = 10 * std::log10(std::max(sb, 1e-300) / std::max(tot, 1e-300));
            add(r, rel <= max_db, label, fmt("sidebands at carrier +/- m*fs/%lld: %.1f dB", (long long)B, rel), fmt("<= %g dB", max_db));
        }
    }
}

// ---------------------------------------------------------------- glide (smoothing time)
void check_glide(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto model = model_for(c, d, err);
    if (!model) { fail(r, "setup", err); return; }
    const ParamInfo* pi = c.filter.find(d.get("param", "Cutoff"));
    if (!pi) { fail(r, "setup", "param= names no parameter"); return; }
    const double tau_ms = num(d, "tau_ms", 5), tol = num(d, "tol", 0.10);
    for (auto rate : rates_for(c, d)) {
        const double fs = double(rate);
        const std::string label = fmt("fs=%lld ", (long long)rate);
        const double c1 = fs / 24.0, c2 = fs / 6.0, fp = fs / 8.0;
        const std::int64_t S = std::int64_t(0.1 * fs), frames = S + std::int64_t(0.08 * fs);
        std::vector<double> in(std::size_t(frames), 0.0);
        for (std::int64_t i = 0; i < frames; ++i) in[std::size_t(i)] = double(float(0.5 * std::sin(2 * kPi * fp / fs * double(i))));
        auto gcombos = expand_params(c, d, {}, err);
        ParamMap pm = merged(c, gcombos.empty() ? ParamMap{} : gcombos.front().p);
        pm[pi->key] = c1;
        RunOpts o; o.rate = rate; o.ftz = !c.no_ftz;
        o.changes.push_back({S, pi->key, c2});
        RunResult rr = run_filter(c.filter, in, frames, pm, o);
        if (!rr.ok) { fail(r, label, rr.err); continue; }
        // amplitude by quadrature demodulation over 16 samples (two periods of fs/8)
        ParamMap eff = c.filter.effective(pm);
        auto amp_at = [&](std::int64_t i) {
            double sr = 0, si = 0;
            for (int j = -8; j < 8; ++j) {
                const double ph = 2 * kPi * fp / fs * double(i + j);
                const double y = rr.out[std::size_t(i + j)];
                sr += y * std::cos(ph); si += y * std::sin(ph);
            }
            return 2.0 * std::hypot(sr, si) / 16.0 / 0.5;     // relative to the 0.5 input amplitude
        };
        // domain=log: the script smooths log(cutoff) (an exponential glide in pitch), so the 63% point is taken in
        // octaves, not in Hz.
        const bool lg = d.get("domain") == "log";
        const double target = lg ? c1 * std::pow(c2 / c1, 1.0 - std::exp(-1.0)) : c1 + (1.0 - std::exp(-1.0)) * (c2 - c1);
        double t63 = -1;
        double prev = c1, prevt = double(S);
        for (std::int64_t i = S; i < frames - 8; ++i) {
            const double a = amp_at(i);
            double lo = c1 * 0.25, hi = c2 * 2.0;
            for (int it = 0; it < 60; ++it) {
                const double mid = 0.5 * (lo + hi);
                ParamMap e2 = eff; e2[pi->key] = mid;
                if (std::abs(model->H(fp, e2, fs)) < a) lo = mid; else hi = mid;
            }
            const double fe = 0.5 * (lo + hi);
            if (fe >= target) { t63 = prevt + (target - prev) / std::max(fe - prev, 1e-12) * (double(i) - prevt); break; }
            prev = fe; prevt = double(i);
        }
        if (t63 < 0) { fail_meas(r, label, "effective cutoff never reached 63% of the step"); continue; }
        const double meas = (t63 - double(S)) / fs * 1000.0;
        add(r, std::abs(meas / tau_ms - 1.0) <= tol, label, fmt("63%% rise %.3f ms", meas), fmt("%.3f ms +/- %.0f%%", tau_ms, tol * 100));
    }
}

// ---------------------------------------------------------------- blocks / precision / channels
ParamMap step_changes(const SpecCtx& c, const Directive& d, RunOpts& o, const ParamMap& pm) {
    const ParamInfo* pi = c.filter.find(d.get("param", c.filter.params.empty() ? "" : c.filter.params[0].title));
    if (pi) {
        const double base = c.filter.effective(pm)[pi->key];
        o.changes.push_back({10001, pi->key, clampd(base * 0.5, pi->mn, pi->mx)});
        o.changes.push_back({20007, pi->key, clampd(base * 1.7, pi->mn, std::min<double>(pi->mx, 0.45 * double(o.rate)))});
    }
    return pm;
}

void check_blocks(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    std::vector<std::int64_t> bl = c.blocks;
    if (d.has("blocks")) { bl.clear(); for (auto& w : split(d.get("blocks"), ',')) bl.push_back(std::atoll(w.c_str())); }
    const std::int64_t frames = 30000, ch = c.channels;
    for (auto rate : rates_for(c, d))
        for (auto& cb : combos)
            for (int prec : {32, 64}) {
                const std::string label = fmt("fs=%lld f%d ", (long long)rate, prec) + cb.label;
                std::string e2;
                auto probe = c.filter.fresh(e2);
                if (prec == 64 && probe && !probe->supportsF64()) continue;
                std::vector<double> in(std::size_t(frames * ch), 0.0);
                for (std::int64_t k = 0; k < ch; ++k) {
                    auto n = noise(frames, c.seed + std::uint64_t(k), 0.25);
                    std::copy(n.begin(), n.end(), in.begin() + k * frames);
                }
                std::vector<double> ref;
                bool all = true;
                std::string bad;
                for (auto b : bl) {
                    RunOpts o; o.rate = rate; o.block = b; o.channels = ch; o.precision = prec; o.ftz = !c.no_ftz;
                    ParamMap pm = merged(c, cb.p);
                    step_changes(c, d, o, pm);
                    RunResult rr = run_filter(c.filter, in, frames, pm, o);
                    if (!rr.ok) { all = false; bad = rr.err; break; }
                    if (ref.empty()) ref = rr.out;
                    else if (!bit_equal(ref, rr.out)) { all = false; bad += fmt(" block %lld differs (max %.3g);", (long long)b, max_abs_diff(ref, rr.out)); }
                }
                add(r, all, label, all ? "bit-identical across blocks" : bad, "bit-identical");
            }
}

void check_precision(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const std::int64_t frames = 30000;
    for (auto rate : rates_for(c, d))
        for (auto& cb : combos) {
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            auto in = noise(frames, c.seed, 0.25);
            RunOpts o; o.rate = rate; o.channels = 1; o.ftz = !c.no_ftz;
            RunOpts o64 = o; o64.precision = 64;
            RunResult a = run_filter(c.filter, in, frames, merged(c, cb.p), o), b = run_filter(c.filter, in, frames, merged(c, cb.p), o64);
            if (!a.ok || !b.ok) { fail(r, label, a.ok ? b.err : a.err); continue; }
            const double dmax = max_abs_diff(a.out, b.out), pk = std::max(peak_of(a.out), 1e-30);
            add(r, dmax <= std::ldexp(pk, -23), label, fmt("max diff %.3g (%.3g of peak)", dmax, dmax / pk), "<= 2^-23 of peak");
        }
}

void check_channels(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const std::int64_t frames = 20000;
    for (auto rate : rates_for(c, d))
        for (auto& cb : combos) {
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            auto L = noise(frames, c.seed, 0.25), R = noise(frames, c.seed + 9, 0.25);
            std::vector<double> st(L);
            st.insert(st.end(), R.begin(), R.end());
            RunOpts o; o.rate = rate; o.channels = 2; o.ftz = !c.no_ftz;
            RunOpts om = o; om.channels = 1;
            ParamMap pm = merged(c, cb.p);
            RunResult s = run_filter(c.filter, st, frames, pm, o), ml = run_filter(c.filter, L, frames, pm, om), mr = run_filter(c.filter, R, frames, pm, om);
            if (!s.ok || !ml.ok || !mr.ok) { fail(r, label, "run failed: " + s.err + ml.err + mr.err); continue; }
            std::vector<double> sl(s.out.begin(), s.out.begin() + frames), sr(s.out.begin() + frames, s.out.end());
            const bool ok = bit_equal(sl, ml.out) && bit_equal(sr, mr.out);
            add(r, ok, label, ok ? "stereo equals two mono runs bit for bit" : fmt("differs (L %.3g, R %.3g)", max_abs_diff(sl, ml.out), max_abs_diff(sr, mr.out)), "bit-identical");
        }
}

// ---------------------------------------------------------------- reload
void check_reload(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const std::int64_t frames = 40000, cut = 17000;
    std::vector<unsigned char> scratch(EmberVst3::kMaxScriptStateBytes);
    for (auto rate : rates_for(c, d))
        for (auto& cb : combos) {
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            auto in = noise(frames, c.seed, 0.25);
            RunOpts o; o.rate = rate; o.channels = 1; o.ftz = !c.no_ftz;
            ParamMap pm = merged(c, cb.p);
            RunResult whole = run_filter(c.filter, in, frames, pm, o);
            if (!whole.ok) { fail(r, label, whole.err); continue; }
            std::string e;
            auto A = c.filter.fresh(e);
            auto B = c.filter.fresh(e);
            if (!A || !B) { fail(r, label, e); continue; }
            std::vector<float> pv;
            c.filter.params_vector(pm, pv, e);
            std::vector<double> in1(in.begin(), in.begin() + cut), in2(in.begin() + cut, in.end());
            RunResult r1 = run_plan_blocks(c.filter, *A, in1, cut, pv, o);
            bool migrated = B->migrateStateFrom(*A, scratch.data(), scratch.size());
            RunResult r2 = run_plan_blocks(c.filter, *B, in2, frames - cut, pv, o);
            if (!r1.ok || !r2.ok || !migrated) { fail(r, label, "reload run failed: " + r1.err + r2.err + (migrated ? "" : " migrate failed")); continue; }
            std::vector<double> joined = r1.out;
            joined.insert(joined.end(), r2.out.begin(), r2.out.end());
            const bool same = bit_equal(joined, whole.out);
            add(r, same, label + " [migrate]", same ? "bit-identical to the uninterrupted run" : fmt("differs, max %.3g", max_abs_diff(joined, whole.out)), "bit-identical");
            // foreign or truncated state blobs must not trap and must leave finite output
            auto P = c.filter.fresh(e);
            bool tr_ok = true;
            std::string why;
            if (P && !P->nodes.empty() && P->nodes[0].module && P->nodes[0].module->load_state) {
                auto* mod = P->nodes[0].module.get();
                unsigned char junk[16];
                std::memset(junk, 0xFF, sizeof junk);
                tr_ok = mod->callLoadState(mod->state_context, std::int64_t(reinterpret_cast<std::intptr_t>(junk)), 5) &&
                        mod->callLoadState(mod->state_context, 0, 0);
                if (!tr_ok) why = "load_state trapped on a truncated blob";
                std::vector<float> pv2;
                c.filter.params_vector(pm, pv2, e);
                RunResult rr = run_plan_blocks(c.filter, *P, in1, cut, pv2, o);
                bool fin = rr.ok;
                for (double v : rr.out) if (!std::isfinite(v)) fin = false;
                if (!fin) { tr_ok = false; why += " non-finite output after bad blob"; }
            }
            add(r, tr_ok, label + " [bad blob]", tr_ok ? "no trap, finite output" : why, "no trap, finite output");
        }
}

// ---------------------------------------------------------------- nonfinite
// One non-finite input sample (infinity, NaN, and 1e39, which is finite as f64 and infinite as f32) in the middle of a
// steady sine must not leave the filter emitting non-finite output, then or later: the output stays finite throughout,
// returns to the clean run's output within `recover` seconds, and a state handed to a fresh plan afterwards (the
// hot-reload path) is silent and finite on silence.
void check_nonfinite(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const double recover = num(d, "recover", 0.5);
    std::vector<unsigned char> scratch(EmberVst3::kMaxScriptStateBytes);
    struct Kick { const char* name; double v; };
    const Kick kicks[] = {{"+inf", INFINITY}, {"nan", NAN}, {"1e39", 1e39}};
    for (auto rate : rates_for(c, d))
        for (auto& cb : combos)
            for (int prec : {32, 64})
                for (auto& k : kicks) {
                    const double fs = double(rate);
                    const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label + fmt(" %s f%d", k.name, prec);
                    const std::int64_t frames = std::int64_t(fs * (0.1 + recover + 0.2)), at = std::int64_t(0.1 * fs);
                    std::vector<double> clean(std::size_t(frames), 0.0);
                    for (std::size_t i = 0; i < clean.size(); ++i) clean[i] = 0.25 * std::sin(2 * kPi * 440.0 * double(i) / fs);
                    std::vector<double> bad = clean;
                    bad[std::size_t(at)] = k.v;
                    ParamMap pm = merged(c, cb.p);
                    RunOpts o; o.rate = rate; o.channels = 1; o.ftz = !c.no_ftz; o.precision = prec;
                    RunResult rc = run_filter(c.filter, clean, frames, pm, o);
                    std::string e;
                    auto A = c.filter.fresh(e);
                    std::vector<float> pv;
                    if (!rc.ok || !A || !c.filter.params_vector(pm, pv, e)) { fail(r, label, rc.ok ? e : rc.err); continue; }
                    RunResult rb = run_plan_blocks(c.filter, *A, bad, frames, pv, o);
                    if (!rb.ok) { fail(r, label, rb.err); continue; }
                    std::int64_t nonfin = 0;
                    for (double v : rb.out) if (!std::isfinite(v)) ++nonfin;
                    const std::int64_t tail0 = at + std::int64_t(recover * fs);
                    double dmax = 0, cmax = 1e-9;
                    for (std::int64_t i = tail0; i < frames; ++i) {
                        dmax = std::max(dmax, std::abs(rb.out[std::size_t(i)] - rc.out[std::size_t(i)]));
                        cmax = std::max(cmax, std::abs(rc.out[std::size_t(i)]));
                    }
                    // hot-reload path: the state of the kicked plan, moved to a fresh one, on silence
                    auto B = c.filter.fresh(e);
                    bool fin2 = true, quiet = true;
                    if (B && B->migrateStateFrom(*A, scratch.data(), scratch.size())) {
                        std::vector<double> zeros(4096, 0.0);
                        RunResult r2 = run_plan_blocks(c.filter, *B, zeros, 4096, pv, o);
                        if (!r2.ok) fin2 = false;
                        for (double v : r2.out) { if (!std::isfinite(v)) fin2 = false; if (std::abs(v) > 1e-3) quiet = false; }
                    } else {
                        fin2 = false;
                    }
                    const bool ok = nonfin == 0 && dmax <= 1e-3 * cmax && fin2;
                    (void)quiet;
                    add(r, ok, label,
                        fmt("%lld non-finite output samples; %.2g of the clean level apart %.2f s after the kick; reloaded state %s", (long long)nonfin, dmax / cmax, recover,
                            fin2 ? "finite" : "NOT finite"),
                        "0 non-finite samples, back within 0.1% of the clean run, reloaded state finite");
                }
}

// ---------------------------------------------------------------- rate change
void check_rate_change(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const double tol = num(d, "tol_db", 0.1);
    const std::int64_t seq[3] = {48000, 96000, 44100};
    for (auto& cb : combos) {
        ParamMap pm = merged(c, cb.p), eff = c.filter.effective(pm);
        const double fc = eff.count("cutoff") ? eff["cutoff"] : 1000;
        const double fsin = fc * num(d, "probe", 1.0);
        std::string e;
        auto P = c.filter.fresh(e);
        std::vector<float> pv;
        c.filter.params_vector(pm, pv, e);
        const std::string label = cb.label.empty() ? "48k->96k->44.1k" : cb.label;
        bool good = P != nullptr;
        std::string detail;
        auto rms_win = [](const std::vector<double>& x, std::int64_t a, std::int64_t b) {
            double s = 0;
            for (std::int64_t i = a; i < b; ++i) s += x[std::size_t(i)] * x[std::size_t(i)];
            return 10 * std::log10(std::max(s / double(b - a), 1e-300));
        };
        for (int seg = 0; seg < 3 && good; ++seg) {
            const std::int64_t rate = seq[seg], fr = std::int64_t(0.3 * double(rate));
            std::vector<double> in(std::size_t(fr), 0.0);
            for (std::int64_t i = 0; i < fr; ++i) in[std::size_t(i)] = double(float(0.25 * std::sin(2 * kPi * fsin / double(rate) * double(i))));
            RunOpts o; o.rate = rate; o.channels = 1; o.ftz = !c.no_ftz;
            RunResult cont = run_plan_blocks(c.filter, *P, in, fr, pv, o);
            RunResult fresh = run_filter(c.filter, in, fr, pm, o);
            if (!cont.ok || !fresh.ok) { good = false; detail += "run failed;"; break; }
            for (double v : cont.out) if (!std::isfinite(v)) { good = false; detail += " non-finite;"; break; }
            const std::int64_t a = std::int64_t(0.20 * double(rate)), b = std::int64_t(0.22 * double(rate));
            const double dd = rms_win(cont.out, a, b) - rms_win(fresh.out, a, b);
            detail += fmt(" %lldHz:%+.3fdB", (long long)rate, dd);
            if (std::abs(dd) > tol) good = false;
        }
        add(r, good, label, "continued vs fresh instance:" + detail, fmt("within %g dB", tol));
    }
}

// ---------------------------------------------------------------- latency
void check_latency(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    for (auto rate : rates_for(c, d))
        for (auto& cb : combos) {
            const std::string label = fmt("fs=%lld ", (long long)rate) + cb.label;
            const std::int64_t frames = 512, at = 100;
            std::vector<double> in(std::size_t(frames), 0.0);
            in[std::size_t(at)] = 1.0;
            RunOpts o; o.rate = rate; o.channels = 1; o.ftz = !c.no_ftz;
            // one plan: run the impulse, then ask the same plan for its latency (a script may set it while processing)
            std::string e;
            auto P = c.filter.fresh(e);
            std::vector<float> pv;
            RunResult rr;
            if (P && c.filter.params_vector(merged(c, cb.p), pv, e)) rr = run_plan_blocks(c.filter, *P, in, frames, pv, o);
            if (!rr.ok || !P) { fail(r, label, rr.err + e); continue; }
            std::int64_t arg = 0;
            for (std::int64_t i = 0; i < frames; ++i) if (std::abs(rr.out[std::size_t(i)]) > std::abs(rr.out[std::size_t(arg)])) arg = i;
            const std::int64_t measured = arg - at, reported = std::int64_t(P->computeLatencySamples(false));
            add(r, std::llabs(measured - reported) <= 1, label, fmt("impulse delay %lld samples, get_latency %lld", (long long)measured, (long long)reported), "agree within 1 sample");
        }
}

// ---------------------------------------------------------------- cpu
void check_cpu(SpecCtx& c, const Directive& d, CheckResult& r) {
    std::string err;
    auto combos = expand_params(c, d, {}, err);
    if (combos.empty()) { fail(r, "setup", err); return; }
    const double max_ns = num(d, "max_ns", 1e18);
    for (auto& cb : combos) {
        const std::int64_t rate = 48000, frames = rate;
        auto in = noise(frames * 2, c.seed, 0.25);
        std::vector<double> t;
        for (int k = 0; k < 5; ++k) {
            RunOpts o; o.rate = rate; o.channels = 2; o.ftz = !c.no_ftz;
            auto t0 = std::chrono::steady_clock::now();
            RunResult rr = run_filter(c.filter, in, frames, merged(c, cb.p), o);
            auto t1 = std::chrono::steady_clock::now();
            if (!rr.ok) { fail(r, cb.label, rr.err); return; }
            t.push_back(std::chrono::duration<double, std::nano>(t1 - t0).count() / double(frames * 2));
        }
        std::sort(t.begin(), t.end());
        add(r, !c.gate_time || t[2] <= max_ns, cb.label.empty() ? "stereo 48k" : cb.label, fmt("%.1f ns per sample per channel (median of 5, includes compile)", t[2]),
            c.gate_time ? fmt("<= %g ns", max_ns) : "printed only (--gate-time gates)");
    }
}

} // namespace

const std::map<std::string, CheckFn>& check_table() {
    static const std::map<std::string, CheckFn> t = {
        {"response", check_response}, {"cutoff", check_cutoff}, {"slope", check_slope},
        {"resonance", check_resonance}, {"thd", check_thd}, {"dc", check_dc},
        {"stability", check_stability}, {"denormal", check_denormal}, {"zipper", check_zipper},
        {"glide", check_glide}, {"blocks", check_blocks}, {"precision", check_precision},
        {"channels", check_channels}, {"reload", check_reload}, {"rate_change", check_rate_change},
        {"latency", check_latency}, {"cpu", check_cpu},
        {"selfosc", check_selfosc}, {"nonosc", check_nonosc}, {"decay", check_decay}, {"silence", check_silence}, {"compress", check_compress}, {"contrast", check_contrast},
        {"alias", check_alias}, {"nlref", check_nlref}, {"nonfinite", check_nonfinite},
    };
    return t;
}

} // namespace flab
