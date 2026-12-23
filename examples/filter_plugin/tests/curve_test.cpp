// curve_test.cpp - the curve the window draws (measured from a spare copy of the filter) against the lab's model of the
// circuit, at several settings of every filter. A control is a deliberately wrong model setting: it must be told apart, or
// the tolerance is too loose to mean anything.
#include "filter_curve.hpp"
#include "filter_params.hpp"
#include "lab.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

using namespace fp;

static int g_pass = 0, g_fail = 0;
static bool check(bool ok, const std::string& name, const std::string& why = "") {
    if (ok) { ++g_pass; std::printf("PASS %s\n", name.c_str()); }
    else { ++g_fail; std::printf("FAIL %s: %s\n", name.c_str(), why.empty() ? "condition false" : why.c_str()); }
    std::fflush(stdout);
    return ok;
}

struct Setting { const char* what; int filter; std::map<int, double> plain; };   // slot parameter order -> plain value

static void baseSlot(int filter, double* sp) {
    const std::size_t base = paramIndex(slotId(0, 0));
    for (std::size_t k = 0; k < kSlotParamCount; ++k) sp[k] = params()[base + k].def;
    sp[0] = filter;
}

struct Fit { double maxDb {0}, rmsDb {0}; int n {0}; double at {0}; };

// the measured curve against the model's, over the frequencies where the response is above -60 dB (below that the 24-bit
// float noise of a quiet click is all there is) and below 0.45 of the rate
static Fit compare(const CurveData& cd, const flab::Model& model, const flab::ParamMap& pm, double fs) {
    Fit f; double sum = 0;
    for (int i = 0; i < CurveData::kPoints; ++i) {
        const double hz = CurveData::freqAt(i);
        if (hz > 0.45 * fs) continue;
        const double mdb = 20.0 * std::log10(std::max(std::abs(model.H(hz, pm, fs)), 1e-12));
        if (mdb < -60.0) continue;
        const double e = std::fabs(double(cd.db[i]) - mdb);
        sum += e * e; ++f.n;
        if (e > f.maxDb) { f.maxDb = e; f.at = hz; }
    }
    f.rmsDb = f.n ? std::sqrt(sum / f.n) : 0;
    return f;
}

int main() {
    const double fs = 48000.0;
    CurveProbe probe;
    const char* names[5] = {"", "howl", "cascade", "prism", "squelch"};
    std::vector<Setting> settings;
    for (int f = 1; f <= 4; ++f) {
        for (double cut : {250.0, 1000.0, 4000.0})
            for (double reso : {10.0, 50.0, 85.0}) {
                std::map<int, double> m {{1, cut}, {2, reso}};
                settings.push_back({"", f, m});
            }
    }
    // the modes
    for (double m : {0.0, 1.0, 2.0}) settings.push_back({"howl mode", 1, {{1, 1500}, {2, 60}, {5, m}}});
    for (double m : {0.0, 1.0, 2.0, 3.0}) settings.push_back({"cascade mode", 2, {{1, 1500}, {2, 60}, {9, m}}});
    for (double m : {0.0, 1.0}) settings.push_back({"prism mode", 3, {{1, 1500}, {2, 60}, {11, m}}});
    for (double mo : {0.0, 40.0, 100.0}) settings.push_back({"prism morph", 3, {{1, 1500}, {2, 40}, {11, 0}, {12, mo}}});
    settings.push_back({"squelch comp", 4, {{1, 800}, {2, 70}, {13, 100}}});
    settings.push_back({"cascade comp", 2, {{1, 800}, {2, 70}, {10, 100}}});

    double worstMax = 0, worstRms = 0; std::string worstWhere; int total = 0;
    std::map<std::string, std::pair<double, double>> perFilter;
    for (const auto& st : settings) {
        double sp[kSlotParamCount]; baseSlot(st.filter, sp);
        for (const auto& [k, v] : st.plain) sp[k] = v;
        CurveData cd;
        const bool ok = probe.measureBuiltin(st.filter, sp, false, fs, cd);
        const aot::FilterInfo* info = filterInfo(st.filter);
        float vals[32] = {};
        scriptValues(*info, st.filter, sp, false, vals);
        flab::ParamMap pm;
        for (std::size_t i = 0; i < info->param_count; ++i) pm[flab::norm_key(info->params[i].name)] = vals[i];
        auto model = flab::make_circuit_model(names[st.filter]);
        char label[160];
        std::snprintf(label, sizeof label, "%s %s cutoff %.0f reso %.0f", names[st.filter], st.what, sp[1], sp[2]);
        if (!ok || !model) { check(false, std::string("curve: ") + label, "no measurement or no model"); continue; }
        const Fit f = compare(cd, *model, pm, fs);
        ++total;
        auto& pf = perFilter[names[st.filter]];
        pf.first = std::max(pf.first, f.maxDb); pf.second = std::max(pf.second, f.rmsDb);
        if (f.maxDb > worstMax) { worstMax = f.maxDb; worstWhere = std::string(label) + " at " + std::to_string(int(f.at)) + " Hz"; }
        worstRms = std::max(worstRms, f.rmsDb);
        std::printf("  %-44s max %5.2f dB at %6.0f Hz, rms %5.2f dB (%d points)\n", label, f.maxDb, f.at, f.rmsDb, f.n);
    }
    for (const auto& [n, p] : perFilter)
        check(p.first <= 0.25 && p.second <= 0.1, "curve: " + n + " matches the lab's circuit model at every setting (max <= 0.25 dB, rms <= 0.1 dB)",
              "max " + std::to_string(p.first) + " rms " + std::to_string(p.second));
    check(total >= 40, "curve: " + std::to_string(total) + " settings compared");
    std::printf("  worst case: %.2f dB (%s), worst rms %.2f dB\n", worstMax, worstWhere.c_str(), worstRms);

    // ---- controls: the same measurement against a model with the wrong setting must be told apart
    for (int f = 1; f <= 4; ++f) {
        double sp[kSlotParamCount]; baseSlot(f, sp);
        sp[1] = 1000; sp[2] = 60;
        CurveData cd; probe.measureBuiltin(f, sp, false, fs, cd);
        const aot::FilterInfo* info = filterInfo(f);
        float vals[32] = {};
        scriptValues(*info, f, sp, false, vals);
        flab::ParamMap pm;
        for (std::size_t i = 0; i < info->param_count; ++i) pm[flab::norm_key(info->params[i].name)] = vals[i];
        auto model = flab::make_circuit_model(names[f]);
        const Fit right = compare(cd, *model, pm, fs);
        flab::ParamMap wrongCut = pm, wrongReso = pm;
        wrongCut["cutoff"] = pm["cutoff"] * 1.15;                      // 15 percent off: about 2.4 semitones
        wrongReso["resonance"] = std::min(1.0, pm["resonance"] + 0.25);
        const Fit a = compare(cd, *model, wrongCut, fs), b = compare(cd, *model, wrongReso, fs);
        check(right.maxDb < 0.25 && a.maxDb > 1.5, std::string("curve: control, ") + names[f] + " measured at 1000 Hz is told apart from a model with the cutoff 15 percent off",
              "right " + std::to_string(right.maxDb) + " wrong " + std::to_string(a.maxDb));
        check(b.maxDb > 1.5, std::string("curve: control, ") + names[f] + " is told apart from a model with more resonance", std::to_string(b.maxDb));
    }
    // the window's curve changes with the knob: two settings give two curves
    {
        double a[kSlotParamCount], b[kSlotParamCount]; baseSlot(1, a); baseSlot(1, b);
        a[1] = 500; b[1] = 3000;
        CurveData ca, cb; probe.measureBuiltin(1, a, false, fs, ca); probe.measureBuiltin(1, b, false, fs, cb);
        double d = 0; for (int i = 0; i < CurveData::kPoints; ++i) d = std::max(d, std::fabs(double(ca.db[i]) - cb.db[i]));
        check(d > 10.0, "curve: moving the cutoff moves the curve (largest difference over 10 dB)", std::to_string(d));
    }
    std::printf("fp_curve_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
