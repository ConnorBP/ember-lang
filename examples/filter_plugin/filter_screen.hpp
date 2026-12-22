#pragma once
#include "shell_view.hpp"
#include <cstddef>
#include <memory>

namespace fp {

// What the screen needs from the plugin: read a parameter, and edit one the way a host expects
// (begin, any number of sets, end). Values are the host's 0..1.
class ParamPort {
public:
    virtual ~ParamPort() = default;
    virtual double get(std::size_t index) = 0;
    virtual void begin(std::size_t index) = 0;
    virtual void set(std::size_t index, double norm) = 0;
    virtual void end(std::size_t index) = 0;
    virtual double meter() { return 0.0; }       // output level 0..1, for the flame
    virtual double reductionDb() { return 0.0; } // gain the safety limiter takes off now (>= 0)
    virtual bool safetyTripped() { return false; }  // the runaway guard has faded the output
    virtual void safetyReset() {}                // the user clicked the SAFETY mark
};

std::unique_ptr<shell::Screen> makeFilterScreen(ParamPort& port);

} // namespace fp
