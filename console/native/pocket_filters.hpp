// console/native/pocket_filters.hpp - the console music's lane filters: the Ember filter scripts (examples/filters) compiled
// made into machine code at build time by ember_aot (examples/filter_plugin/aot, the same compiler as the JIT) and called from the
// audio thread (docs/planning/plan_FILTER_LAB.md 6, plan_WASM_BACKEND.md 5.7, 7, plan_MUSIC_FILTERS.md 2).
//
// Main thread: init() makes an instance of every script for every lane (each lane has its own globals, so its own state): no
// compile, no wait, so a lane is filtered from the first note. Audio thread: LaneHook::start sets a lane's parameters, process runs the script over a block; nothing
// allocates, locks or logs there. A script that traps marks that lane's instance dead (the lane then passes its input
// through and the main thread can read dead_count()). Quality 0 (1x) on the handheld, 1 (2x oversampling) elsewhere: that is the lane filters'
// alone. The reverb, the glue and the pads' detune are the web's on every machine; they cost next to nothing more (the glue 15, the reverb 57 ARM
// instructions a sample), and the glue at its quality 0, which goes by the peaks alone, took 2.4 dB off the music that the web left on.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "pocket_audio.hpp"

namespace ember::pocket {

class EmberLaneFilters final : public LaneHook {
public:
    EmberLaneFilters();
    ~EmberLaneFilters() override;
    // Make the instances of the four scripts for the three lanes (microseconds; the code is part of the binary).
    // quality 0 = 1x, 1 = 2x oversampling. False when an instance could not be made (errors()); that lane plays dry.
    bool init(int sample_rate, int quality, std::string& err);
    // Kept for the tests and tools that waited for the compile: true when every instance is there.
    bool wait_ready(double timeout_s = 120.0);
    std::string errors() const;
    double init_ms() const { return init_ms_; }   // wall time of init(), ms
    int quality() const { return quality_; }
    int dead_count() const { return dead_.load(std::memory_order_relaxed); }
    void prepare(const int32_t* rows) override;
    void reset() override;   // every lane, the reverb and the glue back to a fresh instance (a new game; the lock of the scheduler is held)
    void glue_reset() override;   // the glue alone (its tune's glue and ducking went off)
    bool available(int lane, int type) const override;
    void start(int lane, const int32_t* settings, double note_hz, bool retrigger) override;
    void process(int lane, float* buf, int n) override;
    bool reverb_available() const override;
    bool glue_available() const override;
    bool pad_detune() const override { return true; }
    void reverb_process(const float* in, float* out, int n, int size, int damp) override;
    void glue_process(float* buf, int n, int preset, int mix, int duck_amt, int duck_rel_ms, uint32_t kick_trig) override;
    // Test and tools: the parameter vector a lane runs with (16 floats).
    const float* params_for_test(int lane) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    double init_ms_ = 0.0;
    int quality_ = 1;
    std::atomic<int> dead_{0};
};

}  // namespace ember::pocket
