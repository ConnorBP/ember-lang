// filter_curve.hpp - the response curve the window draws is MEASURED, not drawn from a formula: a spare copy of the
// filter gets a short quiet click, and the spectrum of what comes out is the curve. So it is right for every filter, for
// later fixes to the scripts, and for the player's own scripts. UI thread only; it never touches a playing filter.
#pragma once

#include "aot_info.hpp"
#include "filter_screen.hpp"

#include <functional>
#include <memory>

namespace fp {

// Runs the filter one block at a time: fills `out` (mono, float) from `in`. Returns false when the filter stopped.
using BlockRunner = std::function<bool(const float* in, float* out, int frames)>;

// Measure a filter given by a block runner that has been reset. `rate` is the sample rate the filter runs at.
// The click is 0.001 in size: the nonlinear parts of the filters are in their linear range.
bool measureResponse(const BlockRunner& run, double rate, CurveData& out);

class CurveProbe {
public:
    CurveProbe();
    ~CurveProbe();
    // A built-in filter (position 1..4) at the slot's plain values (see scriptValues). False for anything else.
    bool measureBuiltin(int filterPosition, const double* slotPlain, bool eco, double sampleRate, CurveData& out);
private:
    std::unique_ptr<aot::Instance> inst_[5];
};

} // namespace fp
