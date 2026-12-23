// hb_engine.hpp - Hearthbox's audio engine (plan_MUSIC_PLUGIN sections 2, 3, 5, 6, 7): the clock, the sequencer, the voices of
// every part with their filters, the mixer, the safety stage of every bus, and the notes that go out as MIDI.
//
//   host position -> clock -> steps and ticks -> sequencer -> records -> [part voices] -> filter -> level, pan -+-> sum -> console
//                                                                  \                                          |  compressor / delay
//                                                                   +-> MIDI out                              +-> safety stage -> bus
//
// Rules the tests pin: the output depends only on the host's position, the parameters and the saved tune, never on how the
// host cut the blocks; every path has the same latency; nothing is allocated, locked or waited for in process().
#pragma once

#include "clock.hpp"
#include "hb_params.hpp"
#include "seq.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace hb {

inline constexpr int kBuses = 6;                 // Mix, then one for each part (Lead, Bass, Arp, Chords, Drums)
inline constexpr int kFilterLat = 35;
inline constexpr int kLimiterLat = 64;           // shell::SafetyLimiter::kLatency

struct Transport {
    bool valid {false};           // the host gave a process context
    bool playing {false};
    bool positionValid {false};   // project time in quarter notes
    bool tempoValid {false};
    double tempo {120.0};
    double ppq {0.0};
    bool cycle {false};
    double cycleStart {0.0}, cycleEnd {0.0};
};

struct KeyEvent { int sample; bool on; int pitch; int vel; };
struct ParamEvent { int sample; std::uint32_t index; double norm; };      // sorted by sample; applied on the next 32-sample line
struct MidiOut { int sample; bool on; int chan; int pitch; int vel; };

struct Block {
    int frames {0};
    Transport transport;
    const KeyEvent* keys {nullptr};
    int nkeys {0};
    const ParamEvent* pev {nullptr};
    int npev {0};
    float* out[kBuses][2] {};     // null: the bus is not in use
};

class Engine {
public:
    Engine();
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Control thread. Builds every voice, filter and table; resets all state.
    bool activate(double sampleRate);
    void deactivate();
    bool active() const noexcept { return active_; }
    int latency() const noexcept { return latency_; }
    static int latencyFor(double rate) noexcept { unsigned pre = unsigned(0.006f * float(rate)); if (pre > 1023) pre = 1023; return int(pre) + kFilterLat + kLimiterLat; }
    double sampleRate() const noexcept { return sr_; }

    // The host's 0..1 value of a parameter (control thread while inactive; the audio thread otherwise)
    void setNormalized(std::size_t index, double norm) noexcept;
    double plain(std::size_t index) const noexcept { return staged_[index]; }

    // The tune (audio thread): takes over as the Change parameter says. `now` skips the wait.
    void setTune(const TuneBox& t, bool now) noexcept;
    // The window's LISTEN: the tune plays on its own clock while the host is stopped
    void setListen(bool on) noexcept { listen_.store(on, std::memory_order_relaxed); }

    void process(const Block& b) noexcept;
    const MidiOut* midi(int& n) const noexcept { n = int(midiN_); return midi_.data(); }

    // diagnostics, any thread
    double meter() const noexcept { return meter_.load(std::memory_order_relaxed); }
    double reductionDb() const noexcept;
    bool safetyTripped() const noexcept;
    void safetyReset() noexcept;
    std::int64_t globalPos() const noexcept;          // samples since play started (audio thread): the 32-sample lines count from it
    std::int64_t step() const noexcept { return stepNow_.load(std::memory_order_relaxed); }
    int section() const noexcept { return sectionNow_.load(std::memory_order_relaxed); }
    int stepInSection() const noexcept { return stepInSecNow_.load(std::memory_order_relaxed); }
    // the step the sound is at, for the window: the global step and the host's play state as the audio call last saw it
    std::uint32_t noteCount(int part) const noexcept { return notes_[part].load(std::memory_order_relaxed); }   // notes started by a part so far (the window's lamps)
    bool running() const noexcept { return runningNow_.load(std::memory_order_relaxed); }
    bool exactPath() const noexcept { return exactNow_.load(std::memory_order_relaxed); }
    std::uint64_t trapCount() const noexcept { return traps_.load(std::memory_order_relaxed); }
    std::uint64_t nonFiniteCount() const noexcept;
    const double* partPeaks() const noexcept { return peaks_; }

    struct Impl;
private:
    std::unique_ptr<Impl> d_;
    bool active_ {false};
    double sr_ {48000.0};
    int latency_ {0};
    std::vector<double> staged_;
    std::vector<MidiOut> midi_;
    std::size_t midiN_ {0};
    std::atomic<bool> listen_ {false};
    std::atomic<double> meter_ {0.0};
    std::atomic<std::int64_t> stepNow_ {0};
    std::atomic<int> sectionNow_ {0};
    std::atomic<int> stepInSecNow_ {0};
    std::atomic<bool> runningNow_ {false};
    std::atomic<std::uint32_t> notes_[kParts] {};
    std::atomic<bool> exactNow_ {false};
    std::atomic<std::uint64_t> traps_ {0};
    double peaks_[kBuses] {};
};

} // namespace hb
