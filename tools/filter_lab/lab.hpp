// filter_lab: a lab for Ember @realtime VST filter scripts. It compiles a script with the same
// call the VST wrapper uses (ProcessPlan::compileSingleScript), feeds it test signals entered as
// spectra, and checks the results against reference models.
#pragma once

#include "fft.hpp"

#include "audio_pipeline.hpp"
#include "denormal_guard.hpp"
#include "plan_runner.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace flab {

// ---------------------------------------------------------------- strings and keys
std::string norm_key(const std::string& s);                 // lowercase, no spaces/underscores
std::vector<std::string> split(const std::string& s, char c);
bool parse_double(const std::string& s, double& out);
std::string fmt(const char* f, ...);

// A parameter set, keyed by norm_key(title).
using ParamMap = std::map<std::string, double>;

// ---------------------------------------------------------------- scripts
struct ParamInfo {
    int id {0};
    std::string title, key, units;
    float mn {0}, mx {1}, def {0};
};

struct Filter {
    std::string path, source, sha;
    std::vector<ParamInfo> params;
    std::string name;
    bool load(const std::string& path, std::string& err);
    std::unique_ptr<EmberVst3::ProcessPlan> fresh(std::string& err) const;
    const ParamInfo* find(const std::string& key) const;    // by norm_key(title) or "#id"
    // defaults overlaid with `over`; unknown keys are an error
    bool params_vector(const ParamMap& over, std::vector<float>& out, std::string& err) const;
    ParamMap effective(const ParamMap& over) const;         // defaults overlaid with `over`
};

struct Change { std::int64_t at; std::string key; double value; };

struct RunOpts {
    std::int64_t rate {48000};
    std::int64_t block {512};
    std::int64_t channels {1};
    int precision {32};            // 32 or 64
    bool ftz {true};
    std::vector<Change> changes;
    const std::vector<double>* sidechain {nullptr};
};

struct RunResult {
    bool ok {false};
    std::string err;
    std::vector<double> out;       // channel-major
};

// Run `frames` frames of `in` (channel-major) through a FRESH plan.
RunResult run_filter(const Filter& f, const std::vector<double>& in, std::int64_t frames,
                     const ParamMap& params, const RunOpts& o);
// Same, but through a caller-owned plan (for continued runs). `cur` is the parameter vector,
// updated with the final values.
RunResult run_plan_blocks(const Filter& f, EmberVst3::ProcessPlan& plan, const std::vector<double>& in,
                          std::int64_t frames, std::vector<float>& cur, const RunOpts& o);

// ---------------------------------------------------------------- spectra and signals
struct Spectrum {
    // Breakpoints (Hz, dB), linear in dB over log f, flat beyond the ends.
    std::vector<std::pair<double, double>> pts;
    double slope_db_oct {0};       // used when pts is empty
    double band_lo {0}, band_hi {0}; // band: flat in, nothing out
    bool band {false};
    double db(double f) const;     // power spectral density in dB at f
    static bool parse(const std::string& s, Spectrum& out, std::string& err);
};

struct Multisine {
    std::int64_t N {65536};
    double fs {48000};
    std::vector<int> bins;
    std::vector<double> amp, phase;
    std::vector<double> period;    // one period, f32-rounded values
    std::vector<cd> X;             // spectrum of the (f32-rounded) period, bins 0..N/2
    double f(int k) const { return double(k) * fs / double(N); }
};
// `level_db` is the RMS in dBFS. `lpo` lines per octave (0 = all bins). Spectrum is a PSD, so a
// line's power is PSD(f) times the frequency spacing it stands for.
Multisine make_multisine(const Spectrum& s, double fs, std::int64_t N, double level_db, double lpo,
                         double fmin, double fmax);

struct Rng {
    std::uint64_t s;
    explicit Rng(std::uint64_t seed = 1) : s(seed * 0x9E3779B97F4A7C15ull + 0x1234567ull) {}
    std::uint64_t next() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; }
    double uni() { return double(next() >> 11) / 9007199254740992.0; }
    double gauss();
};

// ---------------------------------------------------------------- models
struct Model {
    virtual ~Model() = default;
    virtual cd H(double f, const ParamMap& p, double fs) const = 0;
    virtual std::string name() const = 0;
};
std::unique_ptr<Model> make_model(const std::string& spec, std::string& err);
std::unique_ptr<Model> make_circuit_model(const std::string& spec);   // howl, cascade, prism, squelch [:tpt|:analog]
double clampd(double v, double lo, double hi);
// The half-band FIR the filter scripts use (`pass` is only the design target, it does not enter the taps).
std::vector<double> halfband_taps(int taps, double beta, double pass);
// Large-signal reference (ref_ode.cpp): the named circuit's equations (howl, cascade, prism, squelch) integrated by RK4 with
// `sub` steps per internal-rate sample, driven by amp x sin(2 pi k0 rate t / N) at the parameters `eff` (effective values, keyed
// by norm_key). Writes N base-rate output samples after `settle` base-rate samples (Quality 1 goes through the half-band).
// ramp > 0: the drive level starts lv0 dB away from amp and moves to it linearly in dB over `ramp` seconds (lv0 < 0 ramps up,
// lv0 > 0 ramps down), then holds; env_gain gives the same envelope for the input fed to the script.
double env_gain(double lv0, double ramp, double t);
bool ode_reference_sine(const std::string& circuit, const ParamMap& eff, std::int64_t rate, int k0, std::int64_t N,
                        std::int64_t settle, double amp, int sub, std::vector<double>& out, std::string& err,
                        double lv0 = 0.0, double ramp = 0.0);

// ---------------------------------------------------------------- estimators
struct Curve {
    std::vector<double> f;
    std::vector<cd> H;
    double db(std::size_t i) const { return 20.0 * std::log10(std::max(std::abs(H[i]), 1e-300)); }
};
struct Measured {
    bool ok {false};
    std::string err;
    Curve curve;
    double nl_db {-300};           // energy on unexcited bins relative to excited
    std::vector<double> y_last;    // last period of output
};
// Fresh plan, run a multisine, average the kept periods, divide by the input spectrum.
Measured measure_multisine(const Filter& f, const ParamMap& params, const Multisine& ms, const RunOpts& o,
                           int periods, int settle);

struct CurveStats { double peak_db {0}, peak_f {0}, q {0}; };
CurveStats analyze_peak(const std::vector<double>& f, const std::vector<double>& db);
// Half-power (-3.0103 dB) crossing. lp: first downward crossing scanning up from the lowest line,
// relative to the lowest line. hp: scanning down from the top, relative to the top lines.
double minus3db(const std::vector<double>& f, const std::vector<double>& db, bool lp, double ref_db = NAN);
double fit_slope(const std::vector<double>& f, const std::vector<double>& db, double lo, double hi);

struct Harmonics { std::vector<double> amp; double thd_db {0}; double dc {0}; };   // amp[1..10]
Harmonics harmonics(const std::vector<double>& x, std::int64_t off, std::int64_t N, int k0, int nh);
double mean_db_power(const std::vector<double>& x);

// ---------------------------------------------------------------- spec and checks
struct KV { std::string key; std::string val; };
struct Directive {
    std::string verb;              // filter, rates, check, expect, ...
    std::vector<std::string> pos;  // positional words
    std::vector<KV> kv;
    std::string tier;              // "", "quick", "full"
    int line {0};
    std::string file;
    std::string get(const std::string& k, const std::string& dflt = "") const;
    bool has(const std::string& k) const;
};

struct Point {
    bool pass {true};
    std::string label, measured, target;
};
struct CheckResult {
    std::string name;
    int index {0};                 // nth check of that name in the spec
    int line {0};
    std::string file;
    bool pass {true};
    bool skipped {false};
    bool errored {false};          // a setup or run error (compile, trap, bad key): never counts as an expected FAIL
    std::string expect;            // "PASS" or "FAIL"
    std::vector<Point> points;
    std::string note;
    std::string plot_svg;          // optional
    std::string csv;               // optional measured curves
};

struct SpecCtx {
    std::string dir;               // spec directory
    std::string out_dir;
    std::string tier {"quick"};
    Filter filter;
    std::vector<std::int64_t> rates {48000};
    std::vector<std::int64_t> blocks {1, 3, 64, 128, 333, 512, 4096};
    std::int64_t channels {2};
    ParamMap base;                 // `set`
    std::string model_spec;
    std::map<std::string, std::vector<std::string>> signals;   // id -> key=value words (as Directive)
    std::map<std::string, Directive> signal_defs;
    bool gate_time {false};
    bool no_plots {false};
    bool no_ftz {false};
    std::uint64_t seed {1};
};

using CheckFn = void (*)(SpecCtx&, const Directive&, CheckResult&);
const std::map<std::string, CheckFn>& check_table();

// A parameter sweep: every combination of the parameter keys on a check line.
struct Combo { ParamMap p; std::string label; };
std::vector<Combo> expand_params(const SpecCtx& c, const Directive& d, const std::vector<std::string>& reserved,
                                 std::string& err);

struct SpecOutcome {
    std::vector<CheckResult> results;
    bool ok {true};
    std::string error;
    int exit_code {0};
};
bool parse_spec_file(const std::string& path, std::vector<Directive>& out, std::string& err);
// Runs one spec file (with includes as separate filters). Appends to `all`.
int run_spec(const std::string& path, SpecCtx proto, std::vector<CheckResult>& all, std::string& err,
             const std::vector<std::string>& only);

// ---------------------------------------------------------------- report
std::string svg_plot(const std::string& title, const std::vector<std::string>& names,
                     const std::vector<std::vector<double>>& xs, const std::vector<std::vector<double>>& ys,
                     const std::vector<bool>& dashed, double fmax, double ymin, double ymax,
                     const std::string& ylabel);
bool write_file(const std::string& path, const std::string& data);
bool write_wav_f32(const std::string& path, const std::vector<double>& mono, int rate);
void write_report(const std::string& dir, const std::string& title, const SpecCtx& c,
                  const std::vector<CheckResult>& rs);
int selftest();

} // namespace flab
