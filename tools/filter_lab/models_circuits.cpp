// Reference models of the four classic-circuit filters (Howl, Cascade, Prism, Squelch). Each is the closed-form
// transfer function of the circuit's linear model (docs/planning/plan_FILTER_LAB.md section 4), written from the
// published analyses and NOT from the scripts' state equations, so a script that disagrees is the script's bug.
//
// `tpt` evaluates H at s = j wcal tan(pi f / fs_int) / tan(pi fc / fs_int) (what a correct trapezoidal
// discretisation prewarped at the cutoff gives exactly); `analog` at s = j wcal f / fc. fs_int is the internal
// (oversampled) rate. A Quality of 1 also adds the half-band's 35-sample delay (its ripple, 0.0007 dB, is ignored).
#include "lab.hpp"

#include <cmath>

namespace flab {
namespace {

double pg(const ParamMap& p, const char* k, double d) {
    auto it = p.find(k);
    return it == p.end() ? d : it->second;
}

using C = cd;

struct CircuitModel : Model {
    enum Kind { HOWL, CASCADE, PRISM, SQUELCH } kind;
    bool analog;
    CircuitModel(Kind k, bool a) : kind(k), analog(a) {}

    std::string name() const override {
        static const char* n[] = {"howl", "cascade", "prism", "squelch"};
        return std::string(n[kind]) + (analog ? ":analog" : ":tpt");
    }

    // normalised Laplace variable at frequency f for a section calibrated at cutoff fc
    C smap(double f, double fc, double fsint, double wcal) const {
        if (analog) return C(0, wcal * f / fc);
        return C(0, wcal * std::tan(kPi * f / fsint) / std::tan(kPi * fc / fsint));
    }

    static C sec_howl(C s, double K, bool late, bool hp) {
        const C D = late ? s * s + (2.0 - K) * s + 1.0 : s * s + (7.0 / 3.0 - K) * s + 1.0;
        const C N = hp ? (late ? s * s + s : s * s + (4.0 / 3.0) * s) : C(1, 0);
        return N / D;
    }

    cd H(double f, const ParamMap& p, double fs) const override {
        const int q = int(clampd(pg(p, "quality", 0), 0, 1) + 0.5);
        const double fsint = fs * (1 + q);
        const double fc0 = clampd(pg(p, "cutoff", 1000), 20, 20000);
        const double fc = clampd(fc0, 5.0, 0.45 * fsint);
        const double res = pg(p, "resonance", 0.2);
        const int mode = int(pg(p, "mode", 0) + 0.5);
        C h(1, 0);
        switch (kind) {
        case HOWL: {
            const bool late = pg(p, "character", 0) >= 0.5;
            const double kc = late ? 2.0 : 7.0 / 3.0;
            const double K = clampd(res, 0, 1.1) * kc;
            const C s = smap(f, fc, fsint, 1.0);
            if (mode == 2) {
                const double fh = clampd(clampd(pg(p, "hpcutoff", 80), 20, 20000), 5.0, 0.45 * fsint);
                const C sh = smap(f, fh, fsint, 1.0);
                h = sec_howl(sh, clampd(pg(p, "hppeak", 0), 0, 1.1) * kc, late, true) * sec_howl(s, K, late, false);
            } else {
                h = sec_howl(s, K, late, mode == 1);
            }
            break;
        }
        case CASCADE: {
            const double K = 4.0 * clampd(res, 0, 1.1);
            const C s = smap(f, fc, fsint, 1.0);
            const C a = 1.0 + s, den = a * a * a * a + K;
            switch (mode) {
            case 1: h = a * a / den; break;
            case 2: h = 4.0 * s * s / den; break;
            case 3: h = s * s * s * s / den; break;
            default: h = C(1, 0) / den; break;
            }
            h *= 1.0 + clampd(pg(p, "comp", 0), 0, 1) * K;
            break;
        }
        case PRISM: {
            const double Q = 0.5 * std::pow(50.0, clampd(res, 0, 1));
            const double R = 1.0 / (2.0 * Q);
            const C s = smap(f, fc, fsint, 1.0);
            const C D = s * s + 2.0 * R * s + 1.0;
            if (mode == 1) h = 2.0 * R * s / D;
            else {
                const double m = clampd(pg(p, "morph", 0), 0, 1);
                h = ((1 - m) * 1.0 + m * s * s) / D;
            }
            break;
        }
        case SQUELCH: {
            const double wcal = std::sqrt(2.0);
            const double K = 17.0 * clampd(res, 0, 1.1);
            const C s = smap(f, fc, fsint, wcal);
            const C P = s * s * s * s + 8.0 * s * s * s + 20.0 * s * s + 16.0 * s + 2.0;
            const double wh = clampd(pg(p, "thin", 0), 0, 1) * wcal / 4.0;
            h = 2.0 * (s + wh) / (P * (s + wh) + 2.0 * K * s);
            h *= 1.0 + clampd(pg(p, "comp", 0.5), 0, 1) * K;
            break;
        }
        }
        h *= std::pow(10.0, pg(p, "output", 0) / 20.0);
        if (q >= 1) h *= std::polar(1.0, -2.0 * kPi * f / fs * 35.0);
        return h;
    }
};

} // namespace

std::unique_ptr<Model> make_circuit_model(const std::string& spec) {
    std::string base = spec;
    bool analog = false;
    auto c = spec.find(':');
    if (c != std::string::npos) {
        base = spec.substr(0, c);
        const std::string v = spec.substr(c + 1);
        if (v == "analog") analog = true;
        else if (v != "tpt") return nullptr;
    }
    if (base == "howl") return std::make_unique<CircuitModel>(CircuitModel::HOWL, analog);
    if (base == "cascade") return std::make_unique<CircuitModel>(CircuitModel::CASCADE, analog);
    if (base == "prism") return std::make_unique<CircuitModel>(CircuitModel::PRISM, analog);
    if (base == "squelch") return std::make_unique<CircuitModel>(CircuitModel::SQUELCH, analog);
    return nullptr;
}

} // namespace flab
