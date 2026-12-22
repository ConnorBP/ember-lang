// filter_lab core: scripts, runs, spectra, multisines, reference models, estimators.
#include "lab.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <numeric>
#include <sstream>

namespace flab {

// ---------------------------------------------------------------- strings
std::string norm_key(const std::string& s) {
    std::string o;
    for (char ch : s) {
        if (ch == ' ' || ch == '_' || ch == '-') continue;
        o += char(std::tolower(static_cast<unsigned char>(ch)));
    }
    return o;
}
std::vector<std::string> split(const std::string& s, char c) {
    std::vector<std::string> o;
    std::string cur;
    for (char ch : s) {
        if (ch == c) { o.push_back(cur); cur.clear(); } else cur += ch;
    }
    o.push_back(cur);
    return o;
}
bool parse_double(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* e = nullptr;
    out = std::strtod(s.c_str(), &e);
    return e != s.c_str() && e == s.c_str() + s.size();
}
std::string fmt(const char* f, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return std::string(buf);
}
double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

double Rng::gauss() {
    double u1 = std::max(uni(), 1e-300), u2 = uni();
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * kPi * u2);
}

// ---------------------------------------------------------------- scripts
bool Filter::load(const std::string& p, std::string& err) {
    path = p;
    source = EmberVst3::readTextFile(p);
    if (source.empty()) { err = "cannot read script: " + p; return false; }
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char ch : source) { h ^= ch; h *= 1099511628211ull; }
    sha = fmt("fnv1a64:%016llx", (unsigned long long)h);
    auto plan = fresh(err);
    if (!plan) return false;
    name = plan->meta.name;
    params.clear();
    for (const auto& ps : plan->params) {
        ParamInfo pi;
        pi.id = int(ps.id);
        pi.title = ps.title;
        pi.key = norm_key(ps.title);
        pi.units = ps.units;
        pi.mn = ps.min_value;
        pi.mx = ps.max_value;
        pi.def = ps.default_value;
        params.push_back(pi);
    }
    std::sort(params.begin(), params.end(), [](const ParamInfo& a, const ParamInfo& b) { return a.id < b.id; });
    return true;
}
std::unique_ptr<EmberVst3::ProcessPlan> Filter::fresh(std::string& err) const {
    return EmberVst3::ProcessPlan::compileSingleScript(source, path, 8192, 8, err);
}
const ParamInfo* Filter::find(const std::string& key) const {
    if (!key.empty() && key[0] == '#') {
        int id = std::atoi(key.c_str() + 1);
        for (auto& p : params) if (p.id == id) return &p;
        return nullptr;
    }
    const std::string k = norm_key(key);
    for (auto& p : params) if (p.key == k) return &p;
    return nullptr;
}
bool Filter::params_vector(const ParamMap& over, std::vector<float>& out, std::string& err) const {
    int maxid = -1;
    for (auto& p : params) maxid = std::max(maxid, p.id);
    out.assign(std::size_t(maxid + 1), 0.0f);
    for (auto& p : params) out[std::size_t(p.id)] = p.def;
    for (auto& kv : over) {
        const ParamInfo* pi = find(kv.first);
        if (!pi) { err = "unknown parameter '" + kv.first + "'"; return false; }
        out[std::size_t(pi->id)] = float(kv.second);
    }
    return true;
}
ParamMap Filter::effective(const ParamMap& over) const {
    ParamMap m;
    for (auto& p : params) m[p.key] = p.def;
    for (auto& kv : over) {
        const ParamInfo* pi = find(kv.first);
        m[pi ? pi->key : norm_key(kv.first)] = kv.second;
    }
    return m;
}

RunResult run_plan_blocks(const Filter& f, EmberVst3::ProcessPlan& plan, const std::vector<double>& in,
                          std::int64_t frames, std::vector<float>& cur, const RunOpts& o) {
    RunResult r;
    EmberVst3::RunConfig cfg;
    cfg.rate = o.rate;
    cfg.channels = o.channels;
    cfg.block = o.block;
    std::vector<ember::ext_audio::ParameterChange> changes;
    for (auto& c : o.changes) {
        const ParamInfo* pi = f.find(c.key);
        if (!pi) { r.err = "unknown parameter in change list: " + c.key; return r; }
        ember::ext_audio::ParameterChange pc {};
        pc.sample_offset = c.at;
        pc.param_id = pi->id;
        pc.value = float(c.value);
        changes.push_back(pc);
    }
    std::stable_sort(changes.begin(), changes.end(),
                     [](auto& a, auto& b) { return a.sample_offset < b.sample_offset; });
    std::vector<ember::ext_audio::AudioEvent> events;
    std::unique_ptr<EmberVst3::ScopedDenormalDisabler> guard;
    if (o.ftz) guard.reset(new EmberVst3::ScopedDenormalDisabler());
    if (o.precision == 64) {
        std::vector<double> out64;
        std::vector<float> fin;
        r.ok = EmberVst3::run_blocks<double>(plan, in, frames, cfg, cur, changes, events, out64, &r.err, &fin);
        r.out = std::move(out64);
        if (r.ok) cur = fin;
    } else {
        std::vector<float> in32(in.begin(), in.end()), out32, fin;
        r.ok = EmberVst3::run_blocks<float>(plan, in32, frames, cfg, cur, changes, events, out32, &r.err, &fin);
        r.out.assign(out32.begin(), out32.end());
        if (r.ok) cur = fin;
    }
    return r;
}

RunResult run_filter(const Filter& f, const std::vector<double>& in, std::int64_t frames,
                     const ParamMap& params, const RunOpts& o) {
    RunResult r;
    auto plan = f.fresh(r.err);
    if (!plan) return r;
    std::vector<float> pv;
    if (!f.params_vector(params, pv, r.err)) return r;
    return run_plan_blocks(f, *plan, in, frames, pv, o);
}

// ---------------------------------------------------------------- spectra
double Spectrum::db(double f) const {
    if (band) return (f >= band_lo && f <= band_hi) ? 0.0 : -300.0;
    if (pts.empty()) return slope_db_oct * std::log2(std::max(f, 1e-9) / 1000.0);
    if (f <= pts.front().first) return pts.front().second;
    if (f >= pts.back().first) return pts.back().second;
    for (std::size_t i = 1; i < pts.size(); ++i) {
        if (f <= pts[i].first) {
            const double t = std::log(f / pts[i - 1].first) / std::log(pts[i].first / pts[i - 1].first);
            return pts[i - 1].second + t * (pts[i].second - pts[i - 1].second);
        }
    }
    return pts.back().second;
}
bool Spectrum::parse(const std::string& s, Spectrum& out, std::string& err) {
    out = Spectrum();
    if (s == "white") { out.slope_db_oct = 0; return true; }
    if (s == "pink") { out.slope_db_oct = -3.0103; return true; }
    if (s == "brown") { out.slope_db_oct = -6.0206; return true; }
    if (s.rfind("tilt:", 0) == 0) {
        if (!parse_double(s.substr(5), out.slope_db_oct)) { err = "bad tilt: " + s; return false; }
        return true;
    }
    if (s.rfind("band:", 0) == 0) {
        auto w = split(s.substr(5), '-');
        if (w.size() != 2 || !parse_double(w[0], out.band_lo) || !parse_double(w[1], out.band_hi)) {
            err = "bad band: " + s; return false;
        }
        out.band = true;
        return true;
    }
    if (s.rfind("points:", 0) == 0) {
        for (auto& pr : split(s.substr(7), ',')) {
            auto w = split(pr, '/');
            double f, d;
            if (w.size() != 2 || !parse_double(w[0], f) || !parse_double(w[1], d) || f <= 0) {
                err = "bad breakpoint '" + pr + "' (want Hz/dB)"; return false;
            }
            out.pts.push_back({f, d});
        }
        if (out.pts.empty()) { err = "no breakpoints"; return false; }
        std::sort(out.pts.begin(), out.pts.end());
        return true;
    }
    err = "unknown spectrum '" + s + "' (white, pink, brown, tilt:<dB/oct>, points:f/dB,..., band:f1-f2)";
    return false;
}

Multisine make_multisine(const Spectrum& s, double fs, std::int64_t N, double level_db, double lpo,
                         double fmin, double fmax) {
    Multisine m;
    m.N = N;
    m.fs = fs;
    const int kmax = int(std::min<double>(double(N / 2 - 1), std::floor(fmax * double(N) / fs)));
    int k = std::max(1, int(std::ceil(fmin * double(N) / fs)));
    while (k <= kmax) {
        m.bins.push_back(k);
        if (lpo <= 0) { ++k; continue; }
        k = std::max(k + 1, int(std::lround(double(k) * std::pow(2.0, 1.0 / lpo))));
    }
    const std::size_t K = m.bins.size();
    m.amp.assign(K, 0.0);
    m.phase.assign(K, 0.0);
    double pw = 0;
    for (std::size_t i = 0; i < K; ++i) {
        // Frequency spacing this line stands for (power = PSD x spacing).
        const double lo = i ? double(m.bins[i - 1]) : double(m.bins[i]) - 1;
        const double hi = i + 1 < K ? double(m.bins[i + 1]) : double(m.bins[i]) + 1;
        const double spacing = 0.5 * (hi - lo);
        const double db = s.db(m.f(m.bins[i]));
        m.amp[i] = std::pow(10.0, db / 20.0) * std::sqrt(spacing);
        // Schroeder phases: low crest factor.
        m.phase[i] = -kPi * double(i) * double(i + 1) / double(K);
        pw += 0.5 * m.amp[i] * m.amp[i];
    }
    const double target_rms = std::pow(10.0, level_db / 20.0);
    const double g = pw > 0 ? target_rms / std::sqrt(pw) : 0.0;
    for (auto& a : m.amp) a *= g;
    std::vector<cd> spec(std::size_t(N), cd(0, 0));
    for (std::size_t i = 0; i < K; ++i) {
        const cd c = std::polar(m.amp[i] * double(N) / 2.0, m.phase[i]);
        spec[std::size_t(m.bins[i])] = c;
        spec[std::size_t(N - m.bins[i])] = std::conj(c);
    }
    fft(spec, true);
    m.period.resize(std::size_t(N));
    for (std::int64_t i = 0; i < N; ++i)
        m.period[std::size_t(i)] = double(float(spec[std::size_t(i)].real() / double(N)));
    m.X = rfft(m.period);
    return m;
}

// ---------------------------------------------------------------- models
namespace {

cd zinv_poly(const double* c, int n, double w) {   // sum c[i] z^-i at z = e^{jw}
    cd s(0, 0);
    for (int i = 0; i < n; ++i) s += c[i] * std::polar(1.0, -w * double(i));
    return s;
}
double pget(const ParamMap& p, const char* k, double d) {
    auto it = p.find(k);
    return it == p.end() ? d : it->second;
}

struct ThruModel : Model {
    cd H(double, const ParamMap&, double) const override { return cd(1, 0); }
    std::string name() const override { return "thru"; }
};
struct DelayModel : Model {
    double d;
    explicit DelayModel(double n) : d(n) {}
    cd H(double f, const ParamMap&, double fs) const override { return std::polar(1.0, -2.0 * kPi * f / fs * d); }
    std::string name() const override { return fmt("delay:%g", d); }
};
// RBJ cookbook biquads in f64, with the clamps the shipped filter_vst applies to its parameters.
struct RbjModel : Model {
    char kind;
    explicit RbjModel(char k) : kind(k) {}
    cd H(double f, const ParamMap& p, double fs) const override {
        double fc = clampd(pget(p, "cutoff", 1000.0), 20.0, fs * 0.45);
        double Q = clampd(pget(p, "q", 0.707), 0.1, 10.0);
        const double w0 = 2.0 * kPi * fc / fs, c = std::cos(w0), s = std::sin(w0), al = s / (2.0 * Q);
        double b[3], a[3] = {1.0 + al, -2.0 * c, 1.0 - al};
        if (kind == 'l') { b[0] = (1 - c) / 2; b[1] = 1 - c; b[2] = (1 - c) / 2; }
        else if (kind == 'h') { b[0] = (1 + c) / 2; b[1] = -(1 + c); b[2] = (1 + c) / 2; }
        else { b[0] = al; b[1] = 0; b[2] = -al; }
        const double w = 2.0 * kPi * f / fs;
        return zinv_poly(b, 3, w) / zinv_poly(a, 3, w);
    }
    std::string name() const override { return std::string("rbj_") + (kind == 'l' ? "lp" : kind == 'h' ? "hp" : "bp"); }
};
// Trapezoidal (TPT) one-pole low-pass, prewarped at the cutoff.
struct OnePoleModel : Model {
    bool hp;
    explicit OnePoleModel(bool h) : hp(h) {}
    cd H(double f, const ParamMap& p, double fs) const override {
        const double fc = clampd(pget(p, "cutoff", 1000.0), 20.0, fs * 0.45);
        const double g = std::tan(kPi * fc / fs);
        const double w = 2.0 * kPi * f / fs;
        const double b[2] = {g / (1 + g), g / (1 + g)}, a[2] = {1.0, -(1 - g) / (1 + g)};
        const cd lp = zinv_poly(b, 2, w) / zinv_poly(a, 2, w);
        return hp ? cd(1, 0) - lp : lp;
    }
    std::string name() const override { return hp ? "onepole_hp" : "onepole_lp"; }
};

} // namespace

std::unique_ptr<Model> make_model(const std::string& spec, std::string& err) {
    if (spec == "thru") return std::make_unique<ThruModel>();
    if (spec.rfind("delay:", 0) == 0) {
        double n;
        if (!parse_double(spec.substr(6), n)) { err = "bad delay model"; return nullptr; }
        return std::make_unique<DelayModel>(n);
    }
    if (spec == "rbj_lp") return std::make_unique<RbjModel>('l');
    if (spec == "rbj_hp") return std::make_unique<RbjModel>('h');
    if (spec == "rbj_bp") return std::make_unique<RbjModel>('b');
    if (spec == "onepole_lp") return std::make_unique<OnePoleModel>(false);
    if (spec == "onepole_hp") return std::make_unique<OnePoleModel>(true);
    if (auto m = make_circuit_model(spec)) return m;
    err = "unknown model '" + spec + "' (howl, cascade, prism, squelch [:tpt|:analog], thru, delay:N, rbj_lp, rbj_hp, rbj_bp, onepole_lp, onepole_hp)";
    return nullptr;
}

// ---------------------------------------------------------------- estimators
Measured measure_multisine(const Filter& f, const ParamMap& params, const Multisine& ms, const RunOpts& o0,
                           int periods, int settle) {
    Measured m;
    RunOpts o = o0;
    o.channels = 1;
    const std::int64_t N = ms.N, frames = N * periods;
    std::vector<double> in(std::size_t(frames), 0.0);
    for (std::int64_t i = 0; i < frames; ++i) in[std::size_t(i)] = ms.period[std::size_t(i % N)];
    RunResult r = run_filter(f, in, frames, params, o);
    if (!r.ok) { m.err = r.err.empty() ? "run failed" : r.err; return m; }
    for (double v : r.out) if (!std::isfinite(v)) { m.err = "non-finite output"; return m; }
    std::vector<cd> Y(std::size_t(N / 2 + 1), cd(0, 0));
    const int kept = periods - settle;
    for (int p = settle; p < periods; ++p) {
        std::vector<double> seg(r.out.begin() + std::int64_t(p) * N, r.out.begin() + std::int64_t(p + 1) * N);
        auto S = rfft(seg);
        for (std::size_t k = 0; k < S.size(); ++k) Y[k] += S[k] / double(kept);
        if (p == periods - 1) m.y_last = std::move(seg);
    }
    std::vector<char> excited(Y.size(), 0);
    for (int k : ms.bins) {
        m.curve.f.push_back(ms.f(k));
        m.curve.H.push_back(Y[std::size_t(k)] / ms.X[std::size_t(k)]);
        excited[std::size_t(k)] = 1;
    }
    double pe = 0, pu = 0;
    for (std::size_t k = 1; k < Y.size(); ++k) (excited[k] ? pe : pu) += std::norm(Y[k]);
    m.nl_db = pe > 0 ? 10.0 * std::log10(std::max(pu, 1e-300) / pe) : -300.0;
    m.ok = true;
    return m;
}

CurveStats analyze_peak(const std::vector<double>& f, const std::vector<double>& db) {
    CurveStats s;
    std::size_t ip = 0;
    for (std::size_t i = 1; i < db.size(); ++i) if (db[i] > db[ip]) ip = i;
    s.peak_db = db[ip];
    s.peak_f = f[ip];
    if (ip > 0 && ip + 1 < db.size()) {
        // parabola through three points on log f
        const double x0 = std::log(f[ip - 1]), x1 = std::log(f[ip]), x2 = std::log(f[ip + 1]);
        const double y0 = db[ip - 1], y1 = db[ip], y2 = db[ip + 1];
        const double d1 = (y1 - y0) / (x1 - x0), d2 = (y2 - y1) / (x2 - x1);
        const double a = (d2 - d1) / (x2 - x0);
        if (a < 0) {
            const double b = d1 - a * (x0 + x1);
            const double xv = -b / (2 * a);
            if (xv > x0 && xv < x2) {
                s.peak_f = std::exp(xv);
                s.peak_db = y0 + d1 * (xv - x0) + a * (xv - x0) * (xv - x1);
            }
        }
    }
    const double target = s.peak_db - 3.0103;
    double lo = f.front(), hi = f.back();
    for (std::size_t i = ip; i > 0; --i)
        if (db[i - 1] <= target) {
            const double t = (target - db[i - 1]) / (db[i] - db[i - 1]);
            lo = std::exp(std::log(f[i - 1]) + t * (std::log(f[i]) - std::log(f[i - 1])));
            break;
        }
    for (std::size_t i = ip; i + 1 < db.size(); ++i)
        if (db[i + 1] <= target) {
            const double t = (target - db[i]) / (db[i + 1] - db[i]);
            hi = std::exp(std::log(f[i]) + t * (std::log(f[i + 1]) - std::log(f[i])));
            break;
        }
    s.q = hi > lo ? s.peak_f / (hi - lo) : 0.0;
    return s;
}

double minus3db(const std::vector<double>& f, const std::vector<double>& db, bool lp, double ref_db) {
    const std::size_t n = db.size();
    if (n < 3) return 0;
    double ref = 0;
    int cnt = std::min<int>(3, int(n));
    for (int i = 0; i < cnt; ++i) ref += lp ? db[std::size_t(i)] : db[n - 1 - std::size_t(i)];
    ref /= cnt;
    if (!std::isnan(ref_db)) ref = ref_db;
    const double target = ref - 3.0103;
    if (lp) {
        for (std::size_t i = 1; i < n; ++i)
            if (db[i - 1] > target && db[i] <= target) {
                const double t = (target - db[i - 1]) / (db[i] - db[i - 1]);
                return std::exp(std::log(f[i - 1]) + t * (std::log(f[i]) - std::log(f[i - 1])));
            }
    } else {
        for (std::size_t i = n - 1; i > 0; --i)
            if (db[i] > target && db[i - 1] <= target) {
                const double t = (target - db[i - 1]) / (db[i] - db[i - 1]);
                return std::exp(std::log(f[i - 1]) + t * (std::log(f[i]) - std::log(f[i - 1])));
            }
    }
    return 0;
}

double fit_slope(const std::vector<double>& f, const std::vector<double>& db, double lo, double hi) {
    double sx = 0, sy = 0, sxx = 0, sxy = 0, n = 0;
    for (std::size_t i = 0; i < f.size(); ++i) {
        if (f[i] < lo || f[i] > hi) continue;
        const double x = std::log2(f[i]);
        sx += x; sy += db[i]; sxx += x * x; sxy += x * db[i]; n += 1;
    }
    if (n < 3) return 0;
    return (n * sxy - sx * sy) / (n * sxx - sx * sx);
}

Harmonics harmonics(const std::vector<double>& x, std::int64_t off, std::int64_t N, int k0, int nh) {
    Harmonics h;
    h.amp.assign(std::size_t(nh + 1), 0.0);
    auto w = blackman_harris(std::size_t(N));
    std::vector<double> seg(std::size_t(N), 0.0);
    double sw2 = 0, sum = 0;
    for (std::int64_t i = 0; i < N; ++i) {
        seg[std::size_t(i)] = x[std::size_t(off + i)] * w[std::size_t(i)];
        sw2 += w[std::size_t(i)] * w[std::size_t(i)];
        sum += x[std::size_t(off + i)];
    }
    h.dc = sum / double(N);
    auto S = rfft(seg);
    double hp = 0;
    for (int n = 1; n <= nh; ++n) {
        const std::int64_t kc = std::int64_t(k0) * n;
        if (kc + 4 >= N / 2) break;
        double e = 0;
        for (std::int64_t b = kc - 3; b <= kc + 3; ++b) e += std::norm(S[std::size_t(b)]);
        h.amp[std::size_t(n)] = std::sqrt(4.0 * e / (double(N) * sw2));
        if (n >= 2) hp += h.amp[std::size_t(n)] * h.amp[std::size_t(n)];
    }
    h.thd_db = h.amp[1] > 0 ? 10.0 * std::log10(std::max(hp, 1e-300) / (h.amp[1] * h.amp[1])) : 0.0;
    return h;
}

double mean_db_power(const std::vector<double>& x) {
    double s = 0;
    for (double v : x) s += v * v;
    return 10.0 * std::log10(std::max(s / double(std::max<std::size_t>(x.size(), 1)), 1e-300));
}


// Kaiser-windowed-sinc half-band FIR of odd length N = 4m + 3 (the design-halfband command, and the reference decimator).
static double bessel_i0(double x) {
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 60; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; }
    return s;
}
std::vector<double> halfband_taps(int taps, double beta, double /*pass*/) {
    const int c = taps / 2;
    std::vector<double> h(std::size_t(taps), 0.0);
    for (int n = 0; n < taps; ++n) {
        const int t = n - c;
        const double sinc = t == 0 ? 1.0 : (std::abs(t) % 2 == 0 ? 0.0 : std::sin(kPi * t / 2.0) / (kPi * t / 2.0));
        const double r = double(t) / double(c);
        h[std::size_t(n)] = 0.5 * sinc * bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / bessel_i0(beta);
    }
    double other = 0;
    for (int n = 0; n < taps; ++n) if (n != c) other += h[std::size_t(n)];
    for (int n = 0; n < taps; ++n) h[std::size_t(n)] = n == c ? 0.5 : h[std::size_t(n)] * 0.5 / other;   // centre exactly 0.5, unit DC gain
    return h;
}

} // namespace flab
