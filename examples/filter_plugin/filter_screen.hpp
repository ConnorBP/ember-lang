#pragma once
#include "shell_view.hpp"
#include <cmath>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fp {

// The measured frequency response of one slot, as the window draws it: kPoints values in dB at log-spaced
// frequencies from 20 Hz to 20 kHz. `valid` is false for an empty slot.
struct CurveData {
    static constexpr int kPoints = 140;
    float db[kPoints] {};
    bool valid {false};
    float peakDb {0};
    static double freqAt(int i) { return 20.0 * std::pow(1000.0, double(i) / double(kPoints - 1)); }
};

struct ScriptParamInfo { std::string name, units; double lo {0}, hi {1}, def {0}; int knob {-1}; };   // knob: 0..7 when it goes to Knob n, else -1

// What the code page shows for a slot's script (the built-in's source, or the player's file).
struct ScriptInfo {
    enum State { None, Live, Error, Missing, Changed, Blocked, Stopped };
    State state {None};
    std::string name;             // file name
    std::string path;
    std::string source;           // what is playing (the last good version)
    std::string message;          // the error, or the note for a missing / changed file
    int errorLine {0};            // 1-based line of a compile error in the file on disk, else 0
    std::string errorSource;      // the file text that did not compile (so the page can show the line)
    long savedAt {0};             // time_t of the version that plays
    double compileMs {0};
    double load {0};              // the best block of the trial: its time / the time it lasts, at the rate of the trial
    double costUnits {0};         // budget units per sample in the trial (a measure of the cost, not of the clock)
    std::uint64_t version {0};
    std::vector<ScriptParamInfo> params;
};
enum class ScriptAction { EditCopy, OpenInEditor, NewFromTemplate, UseFile, KeepThis };

// What is remembered with the project besides the parameters.
struct UiSettings { int page {1}; int slot {0}; bool bootOff {false}; bool bootSeen {false}; /* bootSeen is not saved */ };

// What the screen needs from the plugin: read a parameter, and edit one the way a host expects
// (begin, any number of sets, end). Values are the host's 0..1.
class ParamPort {
public:
    virtual ~ParamPort() = default;
    virtual double get(std::size_t index) = 0;
    virtual void begin(std::size_t index) = 0;
    virtual void set(std::size_t index, double norm) = 0;
    virtual void end(std::size_t index) = 0;
    virtual double meter() { return 0.0; }          // output level 0..1, for the flame and the meter
    virtual double meterIn() { return 0.0; }        // input level 0..1
    virtual double reductionDb() { return 0.0; }    // gain the safety limiter takes off now (>= 0)
    virtual bool safetyTripped() { return false; }  // the runaway guard has faded the output
    virtual void safetyReset() {}                   // the user clicked the SAFETY mark
    // milliseconds since the HOST (not this window) last moved the parameter; a large number when it did not
    virtual int movedByHostMs(std::size_t index) { (void)index; return 1 << 30; }
    virtual double sampleRate() { return 48000.0; }
    virtual bool curve(int slot, CurveData& out) { (void)slot; out = CurveData(); return false; }
    virtual std::string presetName() { return {}; }
    virtual void setPresetName(const std::string&) {}
    virtual std::string userFolder() { return {}; }
    virtual bool openUserFolder() { return false; }      // shows the player's folder in the system's file browser; false when there is none
    virtual ScriptInfo scriptInfo(int slot) { (void)slot; return ScriptInfo(); }
    virtual void scriptAction(ScriptAction a, int slot) { (void)a; (void)slot; }
    virtual UiSettings& ui() { static UiSettings u; return u; }
    // a number that changes whenever scriptInfo(slot) would return something else (cheap: the window asks it every frame)
    virtual std::uint64_t scriptStamp(int slot) { (void)slot; return 0; }
    virtual int cpuPercent(int slot) { (void)slot; return -1; }      // cost of the slot, percent of real time, or -1 when unknown
};

std::unique_ptr<shell::Screen> makeFilterScreen(ParamPort& port);

} // namespace fp
