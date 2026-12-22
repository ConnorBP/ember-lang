// filter_lab CLI. See docs/FILTER_LAB.md.
#include "lab.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sstream>

using namespace flab;

static int usage() {
    std::fputs(
        "usage:\n"
        "  filter_lab run <spec.flab> [--tier quick|full] [--out DIR] [--only CHECK[,CHECK...]] [--no-ftz]\n"
        "                             [--gate-time] [--seed N] [--no-plots]\n"
        "  filter_lab measure <script.ember> [--param NAME=VALUE]... [--signal \"<signal spec>\"] [--rate HZ]\n"
        "                             [--model NAME] [--out DIR]\n"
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

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    if (cmd == "run") return cmd_run(argc - 2, argv + 2);
    if (cmd == "measure") return cmd_measure(argc - 2, argv + 2);
    if (cmd == "selftest") return selftest();
    return usage();
}
