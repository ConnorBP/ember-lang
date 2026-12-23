// filter_engine.hpp - the audio engine of the filter plugin: two filter slots in series, click-free switching,
// constant latency, silence handling. No allocation, lock or wait in process(); everything is made in activate().
//
//   in -> input gain -> [slot A] -> [slot B] -> output gain -> mix with the dry signal -> bypass -> safety stage -> out
//
// Rules the tests pin:
//  * Output depends only on the input samples and the parameter values, never on how the host cut the blocks.
//  * Latency is constant: every slot delays by exactly kSlotLatency samples (a "Good" filter is 35 by itself and
//    an "Eco" filter or an empty slot is padded to 35), the dry path by 2 * kSlotLatency.
//  * A change of filter or quality never steps the output: the new filter warms up unheard for 5 ms, then a 20 ms
//    linear crossfade moves to it. A choice made during a fade waits for its end; only the last one counts.
//  * "Silence" is flagged only for output that really is zero. A quiet, silent-input plugin sleeps (calls no
//    filters); a filter that rings or self-oscillates keeps sounding.
#pragma once

#include "aot_info.hpp"
#include "filter_params.hpp"
#include "safety_limiter.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace fp {

class ScriptHost;

inline constexpr int kSlotLatency = 35;
inline constexpr int kFilterLatency = kSlots * kSlotLatency;                      // the two filter slots, and the dry path
inline constexpr int kTotalLatency = kFilterLatency + shell::SafetyLimiter::kLatency;   // what the host is told
inline constexpr int kChunk = 512;      // internal chunk: bigger host blocks are cut into pieces

class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Control thread. Allocates every filter instance; resets all state.
    bool activate(double sampleRate, int channels);
    void deactivate();
    bool active() const noexcept { return active_; }

    // Audio thread (or the control thread while not active). `norm` is the host's 0..1 value.
    void setNormalized(std::size_t index, double norm) noexcept;
    double plain(std::size_t index) const noexcept { return plain_[index]; }

    // frames may be anything >= 0. Returns true when every output sample is exactly zero.
    bool process(const float* const* in, float* const* out, int frames) noexcept;
    bool process(const double* const* in, double* const* out, int frames) noexcept;

    int channels() const noexcept { return channels_; }
    double sampleRate() const noexcept { return sr_; }
    // diagnostics, readable from any thread
    std::uint64_t trapCount() const noexcept { return traps_.load(std::memory_order_relaxed); }
    bool asleep() const noexcept { return asleep_.load(std::memory_order_relaxed); }
    // the safety stage (shell/safety_limiter.hpp)
    double gainReductionDb() const noexcept { return safety_.gainReductionDb(); }
    bool safetyTripped() const noexcept { return safety_.tripped(); }
    std::uint64_t nonFiniteCount() const noexcept { return safety_.nonFiniteCount(); }
    void safetyReset() noexcept { safety_.requestReset(); }
    // the player's own scripts (filter position 63 plays the script of that slot). Set before activate(); may stay null.
    void setScriptHost(ScriptHost* h) noexcept { host_ = h; }
    int scriptLatency(int slot) const noexcept { return scriptLat_[slot].load(std::memory_order_relaxed); }
    int activeFilter(int slot) const noexcept { return shownType_[slot].load(std::memory_order_relaxed); }

    struct Impl;
private:
    template <class T> bool run(const T* const* in, T* const* out, int frames) noexcept;
    template <class T> void runChunk(const T* const* in, T* const* out, int n) noexcept;

    std::unique_ptr<Impl> impl_;
    shell::SafetyLimiter safety_;
    bool active_ {false};
    int channels_ {2};
    double sr_ {48000.0};
    std::array<double, 64> plain_ {};          // plain value of each parameter, by index in params()
    std::array<std::atomic<int>, kSlots> shownType_ {};
    std::atomic<std::uint64_t> traps_ {0};
    std::atomic<bool> asleep_ {false};
    ScriptHost* host_ {nullptr};
    std::array<std::atomic<int>, kSlots> scriptLat_ {};
};

} // namespace fp
