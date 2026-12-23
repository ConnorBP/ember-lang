// script_host.hpp - the player's own scripts. A slot can run an Ember file the player wrote ("MY SCRIPT"); the file is
// watched, and a saved change is compiled, tried out and swapped in while the sound plays.
//
// Threads (plan 5.3): the WORKER reads the file, compiles, tries the new version on noise and silence with extreme
// settings, and frees old versions. The AUDIO thread only takes a finished runner from an atomic slot, runs it under a
// budget, and gives the old one back through a ring; it never allocates, locks, or frees. The WINDOW reads a snapshot.
//
// What never reaches the audio thread: a script that does not compile, one that traps in the trial (an index out of range, a
// division by zero, a loop that never ends: the budget stops it), one whose output is not a number or is huge, one that
// costs more than kMaxUnitsPerSample, one that reports more latency than a slot has. The last good version keeps playing.
//
// Executable memory is made only here, on the worker, and only when a script is first loaded: a player who never loads a
// script never makes any. (macOS decides per host whether that is allowed; plan 3.1.)
#pragma once

#include "filter_params.hpp"
#include "filter_screen.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ember::ext_audio { struct AudioContext; }

namespace fp {

// Budget units one sample may cost. A unit is what the compiler charges at a loop pass or a call: about 25 for one pass of a
// small loop. The built-in filters cost 80,000 to 98,000 a sample (their worst case with every knob at an end). A call may spend
// frames * kBudgetPerSample + kBudgetBase before the budget stops it.
//
// Two limits keep a script from starving the host, and neither depends on guessing the speed of the machine from units:
//  1. kMaxUnitsPerSample: a fixed ceiling in units, the same at every sample rate (units are what the script does, not how fast
//     the rate is). It refuses a script that is plainly too dear on any machine.
//  2. TIME against the real length of the sound. A unit says nothing about a call into the math library, so the trial and the audio
//     thread both measure the clock: the time a block took divided by the time the block lasts (its LOAD; 1.0 = exactly real time).
//     The trial refuses a script whose best block takes more than kTrialMaxLoad of a block. The audio thread keeps a leaky bucket of the
//     time the script ran beyond the length of its sound; when it holds more than kMaxOverrunSeconds (or kOverrunBlocks blocks) the
//     script is stopped. This holds at every rate and every block size: the host never overruns for more than a few blocks.
inline constexpr std::int64_t kBudgetPerSample = 300000;
inline constexpr std::int64_t kBudgetBase = 200000;
inline constexpr double kMaxUnitsPerSample = 150000.0;
inline constexpr double kTrialMaxLoad = 0.9;                // best time of a block in the trial / the time the block lasts
inline constexpr double kMaxOverrunSeconds = 0.020;         // the overrun the audio thread allows before it stops a script (at least this, or kOverrunBlocks blocks)
inline constexpr double kOverrunBlocks = 4.0;
inline constexpr double kLoadWindowSeconds = 0.010;         // the units of short blocks are added up until they last this long before they are judged
inline constexpr int kSlowBlocksToStop = 4;                 // windows in a row over the limit before the audio thread stops a script
inline constexpr std::size_t kMaxScriptBytes_() { return 256 * 1024; }
inline constexpr int kMaxScriptLatency = 35;                // a slot has 35 samples of latency to give

// One compiled copy of a script, with its own globals. Created and destroyed on the worker (or the control thread).
class ScriptRunner {
public:
    struct Param { std::string name, units; double lo {0}, hi {1}, def {0}; int knob {-1}; int named {0}; };   // named: see script_host.cpp
    ~ScriptRunner();
    // `blocked` (if given) is set when the system refused executable memory: a refusal by the host, not a mistake in the script.
    static std::unique_ptr<ScriptRunner> compile(const std::string& source, const std::string& path, std::string& error, int& errorLine, bool* blocked = nullptr);

    bool process32(ember::ext_audio::AudioContext& c, std::int64_t frames) noexcept;
    bool process64(ember::ext_audio::AudioContext& c, std::int64_t frames) noexcept;
    bool hasF64() const noexcept;
    int latency() noexcept;                         // get_latency(), or 0; never more than kMaxScriptLatency is accepted
    void reset() noexcept;                          // the globals as they were after compiling
    int lastTrap() const noexcept;
    const char* lastTrapText() const noexcept;
    std::int64_t lastUnits() const noexcept { return used_; }
    const std::vector<Param>& params() const noexcept { return params_; }
    // The script's own parameter array from one slot's plain values (see filter_params.hpp), in declared order.
    void values(const double* slotPlain, bool eco, float* out) const noexcept;

    // trial: noise, silence and extreme settings. Fills `why` and returns false when the script must not be heard.
    bool trial(double rate, std::string& why, double& unitsPerSample, double& load);

    std::uint64_t ver {0};                          // set by the worker before the runner is published
    int lat {0};                                    // get_latency(), measured by the worker
    std::vector<float> conv;                        // scratch for a double precision host and a float-only script
    struct Impl;
private:
    ScriptRunner();
    std::unique_ptr<Impl> m_;
    std::vector<Param> params_;
    std::int64_t used_ {0};
};

struct ScriptCounters { std::uint64_t compiles {0}, rejected {0}, published {0}, retired {0}, trialsRun {0}; };

class ScriptHost {
public:
    ScriptHost();
    ~ScriptHost();                                  // joins the worker
    void shutdown();                                // stop the worker now (safe to call twice)
    bool workerRunning() const { return started_; }
    ScriptHost(const ScriptHost&) = delete;
    ScriptHost& operator=(const ScriptHost&) = delete;

    // ---- control thread
    void setPollMs(int ms) { pollMs_.store(ms); }
    void setLauncherLog(const std::string& file) { std::lock_guard<std::mutex> g(mu_); launcherLog_ = file; }
    void setRate(double r) { rate_.store(r); }
    // Start watching `path` for a slot. `projectSource` is the copy saved in the project (may be empty).
    // `chosenByPlayer`: the path was made or picked by the player in this session. A path that comes out of a saved project
    // (false) is read if it is a .ember file, but never written to and never opened with anything but the text editor.
    void attach(int slot, const std::string& path, const std::string& projectSource, bool chosenByPlayer = false);
    void detach(int slot);
    std::string path(int slot) const;
    std::string projectSource(int slot) const;      // what plays now (the last good source); for saving into the project
    ScriptInfo info(int slot) const;
    std::uint64_t stamp(int slot) const noexcept { return slot >= 0 && slot < kSlots ? slots_[std::size_t(slot)].stamp.load(std::memory_order_relaxed) : 0; }
    // the actions of the code page; `folder` is where new files go. Returns the file the editor was opened on, or "".
    std::string editCopy(int slot, const std::string& folder, const std::string& baseName, const std::string& source);
    std::string newFromTemplate(int slot, const std::string& folder);
    void useFile(int slot);
    void keepThis(int slot);
    void openInEditor(int slot);
    bool pokeNow();                                 // wake the worker (tests); returns once it has done a pass
    bool waitIdle(int timeoutMs);                   // no work pending on any slot
    // true once after a script from a file first went live: the plugin then sets the script's knobs to its own defaults
    bool takeDefaultsDue(int slot);
    ScriptCounters counters() const;
    // the curve of a script slot: measured on the worker's spare copy. False when the slot has no live script.
    bool measure(int slot, const double* slotPlain, bool eco, double rate, CurveData& out);
    static std::string templateSource();

    // ---- audio thread
    bool ready(int slot) const noexcept { return slot >= 0 && slot < kSlots && slots_[std::size_t(slot)].version.load(std::memory_order_acquire) != 0; }
    std::uint64_t version(int slot) const noexcept { return slot >= 0 && slot < kSlots ? slots_[std::size_t(slot)].version.load(std::memory_order_acquire) : 0; }
    ScriptRunner* take(int slot) noexcept;          // the newest finished runner, or null. Ownership moves to the caller.
    void giveBack(int slot, ScriptRunner* r) noexcept;   // a runner the audio thread is done with: the worker frees it
    void reportStopped(int slot, const char* why) noexcept;   // the audio thread saw a script stop or blow up
    // after the engine restarted (a new sample rate): publish the live source again
    void republish(int slot) noexcept { if (slot >= 0 && slot < kSlots) slots_[std::size_t(slot)].republish.store(true); wake(); }

private:
    struct Slot {
        std::string path, live, name, message, errorSource, ignored, lastRead, rejected, projectPending;
        ScriptInfo::State state {ScriptInfo::None};
        int errorLine {0}, agree {0};
        long savedAt {0};
        double compileMs {0}, cost {0}, load {0};
        std::uint64_t verSeq {0};
        bool pathChosen {false}, awaitingChoice {false}, attached {false}, fileSeen {false}, projectLoaded {false}, freshAttach {false}, defaultsDue {false};
        std::vector<ScriptParamInfo> params;
        std::unique_ptr<ScriptRunner> probe;
        std::atomic<ScriptRunner*> pending {nullptr};
        std::atomic<std::uint64_t> version {0};
        std::atomic<std::uint64_t> stamp {0};
        std::atomic<bool> republish {false};
        std::atomic<bool> stoppedFlag {false};
        std::array<std::atomic<ScriptRunner*>, 64> ring {};
        std::atomic<unsigned> ringHead {0}, ringTail {0};
    };
    void workerMain();
    void pass();
    void passSlot(int slot);
    bool compileAndPublish(int slot, const std::string& source, bool fromFile);
    void setState(Slot& s, ScriptInfo::State st, const std::string& msg, int line = 0);
    void bump(Slot& s) { s.stamp.fetch_add(1, std::memory_order_release); }
    void drainRing(Slot& s);
    void wake();
    static void launch(const std::string& path, const std::string& logFile);

    std::array<Slot, kSlots> slots_;
    std::array<std::atomic<const char*>, kSlots> stopWhy_ {};
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::thread worker_;
    std::atomic<bool> quit_ {false};
    std::atomic<int> pollMs_ {100};
    std::atomic<double> rate_ {48000.0};
    std::atomic<std::uint64_t> passes_ {0};
    std::atomic<bool> kick_ {false};
    std::string launcherLog_;
    ScriptCounters counters_;
    bool started_ {false};
    void start();
};

} // namespace fp
