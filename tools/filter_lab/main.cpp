// filter_lab CLI. See docs/FILTER_LAB.md.
#include "lab.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sstream>

using namespace flab;

namespace flab { int cmd_render(int argc, char** argv); }

static int usage() {
    std::fputs(
        "usage:\n"
        "  filter_lab run <spec.flab> [--tier quick|full] [--out DIR] [--only CHECK[,CHECK...]] [--no-ftz]\n"
        "                             [--gate-time] [--seed N] [--no-plots]\n"
        "  filter_lab measure <script.ember> [--param NAME=VALUE]... [--signal \"<signal spec>\"] [--rate HZ]\n"
        "                             [--model NAME] [--out DIR]\n"
        "  filter_lab render <script.ember> [--out x.wav] [--sweep lo,hi] [--param NAME=VALUE]... [--seconds S] [--bpm B]\n"
        "                             [--rate HZ] [--gain G]\n"
        "  filter_lab design-halfband [--taps N] [--beta B] [--pass F]\n"
        "  filter_lab selftest\n"
        "exit: 0 all as expected, 1 a check failed (or an expected failure passed), 2 usage/spec error,\n"
        "      3 compile error or trap outside a check\n", stderr);
    return 2;
}

static void print_results(const std::vector<CheckResult>& rs, int& bad) {
    for (auto& r : rs) {
        for (auto& p : r.points)
            std::printf("[%s] %s %s measured=%s target=%s\n", p.pass ? "PASS" : "FAIL", r.name.c_str(), p.label.c_str(),
                        p.measured.c_str(), p.target.c_str());
        if (!r.note.empty()) std::printf("  note: %s\n", r.note.c_str());
        const bool ok = !r.errored && r.pass == (r.expect == "PASS");
        if (!ok) ++bad;
        std::printf("== %s#%d (%s:%d): %s%s\n", r.name.c_str(), r.index, r.file.c_str(), r.line, r.pass ? "PASS" : "FAIL",
                    r.errored ? " (ERROR: a setup or run error is never an expected failure)"
                              : r.expect == "FAIL" ? (ok ? " (expected FAIL: ok)" : " (expected FAIL: it PASSED)") : (ok ? "" : " (unexpected)"));
    }
}

static int cmd_run(int argc, char** argv) {
    if (argc < 1) return usage();
    std::string spec = argv[0], out;
    SpecCtx ctx;
    std::vector<std::string> only;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--tier") ctx.tier = next();
        else if (a == "--out") out = next();
        else if (a == "--only") only = split(next(), ',');
        else if (a == "--no-ftz") ctx.no_ftz = true;
        else if (a == "--gate-time") ctx.gate_time = true;
        else if (a == "--no-plots") ctx.no_plots = true;
        else if (a == "--seed") ctx.seed = std::strtoull(next(), nullptr, 10);
        else return usage();
    }
    if (ctx.tier != "quick" && ctx.tier != "full") return usage();
    if (out.empty()) {
        auto s = spec.find_last_of('/');
        std::string stem = s == std::string::npos ? spec : spec.substr(s + 1);
        auto dot = stem.rfind('.');
        if (dot != std::string::npos) stem = stem.substr(0, dot);
        out = "filter_lab_out/" + stem;
    }
    std::vector<CheckResult> all;
    std::string err;
    int rc = run_spec(spec, ctx, all, err, only);
    if (rc) { std::fprintf(stderr, "filter_lab: %s\n", err.c_str()); return rc; }
    int bad = 0;
    print_results(all, bad);
    SpecCtx rep = ctx;
    if (rep.filter.path.empty() && !all.empty()) rep.filter.path = spec;
    write_report(out, spec, rep, all);
    std::printf("report: %s/report.md\n%s (%zu checks, %d not as expected)\n", out.c_str(), bad ? "FAIL" : "OK", all.size(), bad);
    return bad ? 1 : 0;
}

static int cmd_measure(int argc, char** argv) {
    if (argc < 1) return usage();
    SpecCtx ctx;
    std::string script = argv[0], out = "filter_lab_out/measure", sig = "multisine spectrum=pink level=-30 period=65536 periods=4 settle=2 lines=48", model;
    std::int64_t rate = 48000;
    ParamMap pm;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--param") {
            std::string kv = next();
            auto eq = kv.find('=');
            double v;
            if (eq == std::string::npos || !parse_double(kv.substr(eq + 1), v)) return usage();
            pm[norm_key(kv.substr(0, eq))] = v;
        } else if (a == "--signal") sig = next();
        else if (a == "--rate") rate = std::atoll(next());
        else if (a == "--model") model = next();
        else if (a == "--out") out = next();
        else return usage();
    }
    std::string err;
    if (!ctx.filter.load(script, err)) { std::fprintf(stderr, "filter_lab: %s\n", err.c_str()); return 3; }
    // Signal spec: "<kind> key=value ...". Only multisine is available in this build.
    Directive sd;
    sd.verb = "signal";
    {
        std::istringstream ss(sig);
        std::string t, kind;
        ss >> kind;
        sd.pos = {"sig", kind};
        while (ss >> t) { auto eq = t.find('='); if (eq != std::string::npos) sd.kv.push_back({t.substr(0, eq), t.substr(eq + 1)}); }
    }
    if (sd.pos[1] != "multisine") { std::fprintf(stderr, "filter_lab: this build measures multisine signals only\n"); return 2; }
    ctx.signal_defs["sig"] = sd;
    ctx.rates = {rate};
    ctx.base = pm;
    ctx.model_spec = model;
    Directive chk;
    chk.verb = "check";
    chk.pos = {"response"};
    chk.kv.push_back({"signal", "sig"});
    if (model.empty()) chk.kv.push_back({"against", "thru"});
    // measure: report only; tolerances are irrelevant, so open them
    chk.kv.push_back({"tol_db", "1e9"});
    chk.kv.push_back({"tol_deg", "1e9"});
    chk.kv.push_back({"floor_db", "-400"});
    CheckResult r;
    r.name = "response"; r.index = 1; r.file = script; r.expect = "PASS";
    check_table().at("response")(ctx, chk, r);
    write_report(out, "measure " + script, ctx, {r});
    for (auto& p : r.points) std::printf("%s %s %s\n", p.label.c_str(), p.measured.c_str(), model.empty() ? "" : p.target.c_str());
    std::printf("report: %s/report.md\n", out.c_str());
    return r.pass ? 0 : 3;
}

// design-halfband: a Kaiser-windowed-sinc half-band FIR of odd length N = 4m + 3 (all taps at even offsets from the
// centre are zero except the centre, 0.5). Prints Ember const lines for the polyphase form used by the filters, and
// measures the passband ripple and the stopband rejection of the result (direct DFT of the taps).
static double bessel_i0(double x) {
    double s = 1.0, t = 1.0;
    for (int k = 1; k < 60; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; }
    return s;
}
static int cmd_design_halfband(int argc, char** argv) {
    int taps = 71;
    double beta = 8.0, pass = 0.42;
    for (int i = 0; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--taps") taps = std::atoi(next());
        else if (a == "--beta") beta = std::atof(next());
        else if (a == "--pass") pass = std::atof(next());
        else return usage();
    }
    if (taps < 7 || (taps - 3) % 4 != 0) { std::fputs("filter_lab: --taps must be 4m+3\n", stderr); return 2; }
    const int c = taps / 2;                          // centre index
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
    // frequency response at the high rate; f in cycles per high-rate sample (0.25 is the half-band edge)
    auto resp = [&](double f) { cd z(0, 0); for (int n = 0; n < taps; ++n) z += h[std::size_t(n)] * std::polar(1.0, -2.0 * kPi * f * double(n)); return std::abs(z); };
    double rip = 0, smax = 0;
    for (int i = 0; i <= 2000; ++i) rip = std::max(rip, std::abs(20 * std::log10(resp(0.5 * pass * double(i) / 2000.0))));
    for (int i = 0; i <= 2000; ++i) smax = std::max(smax, resp(0.5 * (1.0 - pass) + 0.5 * pass * double(i) / 2000.0));
    const double rej = -20 * std::log10(smax);
    std::printf("// half-band FIR, %d taps, Kaiser beta %g; passband edge %.3f fs, stopband from %.3f fs\n", taps, beta, pass, 1.0 - pass);
    std::printf("// passband ripple %.5f dB, stopband rejection %.2f dB, latency %d base-rate samples\n", rip, rej, c);
    std::printf("const HB_N: i64 = %d;\n", (c + 1) / 2);
    std::printf("const HB_E: f64[%d] = [", (taps + 1) / 2);
    for (int n = 0; n < taps; n += 2) std::printf("%s%.17g", n ? ", " : "", 2.0 * h[std::size_t(n)]);
    std::printf("];\n// centre tap (odd phase gain): %.17g\n", h[std::size_t(c)]);
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    if (cmd == "run") return cmd_run(argc - 2, argv + 2);
    if (cmd == "measure") return cmd_measure(argc - 2, argv + 2);
    if (cmd == "selftest") return selftest();
    if (cmd == "render") return cmd_render(argc - 2, argv + 2);
    if (cmd == "design-halfband") return cmd_design_halfband(argc - 2, argv + 2);
    return usage();
}
