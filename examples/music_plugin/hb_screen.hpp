// hb_screen.hpp - what Hearthbox's window needs from the plugin. The window itself is a plain test screen for now; the console-style
// menu replaces it without touching the plugin (it uses only this port).
#pragma once

#include "shell_view.hpp"
#include "make.hpp"

#include <cstddef>
#include <memory>
#include <string>

namespace hb {

class Port {
public:
    virtual ~Port() = default;
    virtual double get(std::size_t index) = 0;
    virtual void begin(std::size_t index) = 0;
    virtual void set(std::size_t index, double norm) = 0;
    virtual void end(std::size_t index) = 0;
    virtual Recipe recipe() = 0;
    virtual void setRecipe(const Recipe& r) = 0;
    virtual void generate(int part) = 0;            // -1 a new tune, else one part again
    virtual void newSeed() = 0;
    virtual std::string saveMidi() = 0;             // where the file went, or the reason it did not
    virtual void setListen(bool on) = 0;
    virtual bool listening() = 0;
    virtual std::int64_t step() = 0;
    virtual double meter() { return 0.0; }
    virtual double reductionDb() { return 0.0; }
    virtual bool safetyTripped() { return false; }
    virtual void safetyReset() {}
    virtual std::string tuneName() = 0;
};

std::unique_ptr<shell::Screen> makeScreen(Port& port);

} // namespace hb
