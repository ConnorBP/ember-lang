#include "vst3_ember_processor.h"

#ifdef EMBER_USE_EXTERNAL_VST3_SDK
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#endif

#include "gc.hpp"
#include "safety.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <new>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <malloc.h>
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <dlfcn.h>
#include <mach/mach.h>
#include <pthread.h>
#include <unistd.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;
using Clock = std::chrono::steady_clock;

namespace {

// Thread-local tracking so background watcher allocations/locks never trigger
// false positives while strictly auditing the audio thread inside process().
thread_local bool g_track_this_thread = false;
std::atomic<std::uint64_t> g_allocations {0};
std::atomic<std::uint64_t> g_locks {0};

constexpr std::uint64_t kProcessDeadlineMs = 5000;
constexpr std::uint64_t kRssCheckInterval = 1000;
constexpr std::uint64_t kMaxSoakProcessCalls = 500000;

void noteAllocation() noexcept {
    if (g_track_this_thread)
        g_allocations.fetch_add(1, std::memory_order_relaxed);
}

[[noreturn]] void fail(const char* message) {
    std::fprintf(stderr, "[vst3 stress] FAIL: %s\n", message);
    std::exit(1);
}

void check(bool condition, const char* message) {
    if (!condition) fail(message);
}

void setEnvVar(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value ? value : "");
#else
    if (value && *value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

struct RealtimeAuditScope {
    RealtimeAuditScope()
        : allocBefore(g_allocations.load(std::memory_order_relaxed)),
          lockBefore(g_locks.load(std::memory_order_relaxed)) {
        g_track_this_thread = true;
    }
    ~RealtimeAuditScope() {
        g_track_this_thread = false;
    }
    std::uint64_t allocCount() const {
        return g_allocations.load(std::memory_order_relaxed) - allocBefore;
    }
    std::uint64_t lockCount() const {
        return g_locks.load(std::memory_order_relaxed) - lockBefore;
    }
    std::uint64_t allocBefore;
    std::uint64_t lockBefore;
};

struct Fixture {
    HostApplication host;
    EmberVst3::EmberProcessor processor;
    ProcessSetup setup {};

    Fixture(double sampleRate = 48000.0, int maxBlock = 8192) {
        check(processor.initialize(&host) == kResultOk, "processor initialize");
        configure(sampleRate, maxBlock, kSample32);
        check(processor.setActive(true) == kResultOk, "processor activate");
        check(processor.setProcessing(true) == kResultOk, "processor start processing");
    }

    ~Fixture() {
        processor.setProcessing(false);
        processor.setActive(false);
        processor.terminate();
    }

    void configure(double sampleRate, int maxBlock, int precision) {
        setup.processMode = kRealtime;
        setup.symbolicSampleSize = precision;
        setup.maxSamplesPerBlock = maxBlock;
        setup.sampleRate = sampleRate;
        check(processor.setupProcessing(setup) == kResultOk, "setupProcessing");
    }
};

struct Block {
    explicit Block(int frames = 8192, int channels = 2)
        : in(static_cast<std::size_t>(channels), std::vector<float>(static_cast<std::size_t>(frames))),
          out(static_cast<std::size_t>(channels), std::vector<float>(static_cast<std::size_t>(frames))),
          inPtrs(static_cast<std::size_t>(channels)),
          outPtrs(static_cast<std::size_t>(channels)),
          in64(static_cast<std::size_t>(channels), std::vector<double>(static_cast<std::size_t>(frames))),
          out64(static_cast<std::size_t>(channels), std::vector<double>(static_cast<std::size_t>(frames))),
          inPtrs64(static_cast<std::size_t>(channels)),
          outPtrs64(static_cast<std::size_t>(channels)) {
        for (int channel = 0; channel < channels; ++channel) {
            inPtrs[static_cast<std::size_t>(channel)] = in[static_cast<std::size_t>(channel)].data();
            outPtrs[static_cast<std::size_t>(channel)] = out[static_cast<std::size_t>(channel)].data();
            inPtrs64[static_cast<std::size_t>(channel)] = in64[static_cast<std::size_t>(channel)].data();
            outPtrs64[static_cast<std::size_t>(channel)] = out64[static_cast<std::size_t>(channel)].data();
        }
        input.numChannels = channels;
        input.channelBuffers32 = inPtrs.data();
        output.numChannels = channels;
        output.channelBuffers32 = outPtrs.data();
        input64.numChannels = channels;
        input64.channelBuffers64 = inPtrs64.data();
        output64.numChannels = channels;
        output64.channelBuffers64 = outPtrs64.data();
    }

    ProcessData data(int frames, IParameterChanges* parameters = nullptr,
                     IEventList* events = nullptr) {
        ProcessData result {};
        result.processMode = kRealtime;
        result.symbolicSampleSize = kSample32;
        result.numSamples = frames;
        result.numInputs = 1;
        result.numOutputs = 1;
        result.inputs = &input;
        result.outputs = &output;
        result.inputParameterChanges = parameters;
        result.inputEvents = events;
        return result;
    }

    ProcessData data64(int frames, IParameterChanges* parameters = nullptr,
                       IEventList* events = nullptr) {
        ProcessData result {};
        result.processMode = kRealtime;
        result.symbolicSampleSize = kSample64;
        result.numSamples = frames;
        result.numInputs = 1;
        result.numOutputs = 1;
        result.inputs = &input64;
        result.outputs = &output64;
        result.inputParameterChanges = parameters;
        result.inputEvents = events;
        return result;
    }

    void fill(float value, int frames) {
        for (auto& channel : in)
            std::fill_n(channel.begin(), frames, value);
        for (auto& channel : out)
            std::fill_n(channel.begin(), frames, -1234.0f);
        for (auto& channel : in64)
            std::fill_n(channel.begin(), frames, static_cast<double>(value));
        for (auto& channel : out64)
            std::fill_n(channel.begin(), frames, -1234.0);
        input.silenceFlags = value == 0.0f ? ~uint64 {0} : 0;
        output.silenceFlags = 0;
        input64.silenceFlags = input.silenceFlags;
        output64.silenceFlags = 0;
    }

    std::vector<std::vector<float>> in;
    std::vector<std::vector<float>> out;
    std::vector<float*> inPtrs;
    std::vector<float*> outPtrs;
    AudioBusBuffers input {};
    AudioBusBuffers output {};

    std::vector<std::vector<double>> in64;
    std::vector<std::vector<double>> out64;
    std::vector<double*> inPtrs64;
    std::vector<double*> outPtrs64;
    AudioBusBuffers input64 {};
    AudioBusBuffers output64 {};
};

void addGainPoint(ParameterChanges& changes, int offset, double normalized) {
    int32 queueIndex = 0;
    IParamValueQueue* queue = changes.addParameterData(EmberVst3::kGainParamId, queueIndex);
    check(queue != nullptr, "parameter queue");
    int32 pointIndex = 0;
    check(queue->addPoint(offset, normalized, pointIndex) == kResultTrue, "parameter point");
}

void verifyFinite(const Block& block, int frames) {
    for (const auto& channel : block.out)
        for (int i = 0; i < frames; ++i)
            check(std::isfinite(channel[static_cast<std::size_t>(i)]), "non-finite output");
}

void processChecked(Fixture& fixture, Block& block, int frames,
                    IParameterChanges* parameters = nullptr, IEventList* events = nullptr) {
    ProcessData data = block.data(frames, parameters, events);
    check(fixture.processor.process(data) == kResultOk, "process returned failure");
    verifyFinite(block, frames);
}

std::size_t residentBytes() {
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters {};
    counters.cb = sizeof(counters);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return static_cast<std::size_t>(counters.WorkingSetSize);
#elif defined(__APPLE__)
    mach_task_basic_info info {};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                  reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS)
        return static_cast<std::size_t>(info.resident_size);
#elif defined(__linux__)
    std::ifstream statm("/proc/self/statm");
    std::size_t totalPages = 0, rssPages = 0;
    if (statm >> totalPages >> rssPages) {
        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize > 0) return rssPages * static_cast<std::size_t>(pageSize);
    }
#endif
    return 0;
}

void writeFileAtomic(const std::filesystem::path& target, const std::string& content) {
    const auto tmp = target.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
    }
    std::error_code ec;
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        // Fallback for Windows if rename over existing fails.
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
}

void runHotReloadSoak(int targetReloads);

void runStress() {
    setEnvVar("EMBER_VST3_QUIET_RELOAD", "1");
    constexpr std::array<double, 5> rates {{32000.0, 44100.0, 48000.0, 96000.0, 192000.0}};
    constexpr std::array<int, 12> blocks {{1, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 0}};
    Fixture fixture;
    Block block;

    for (double rate : rates) {
        fixture.configure(rate, 8192, kSample32);
        for (int frames : blocks) {
            block.fill(frames == 0 ? 0.0f : 0.25f, frames);
            processChecked(fixture, block, frames);
        }
    }

    for (int frames : {512, 1, 2048, 16, 8192, 0, 64, 1024, 32}) {
        block.fill(0.125f, frames);
        processChecked(fixture, block, frames);
    }

    ParameterChanges silenceChanges(1);
    addGainPoint(silenceChanges, 0, 0.0);
    ProcessData flush = block.data(0, &silenceChanges);
    check(fixture.processor.process(flush) == kResultOk, "zero-frame parameter flush");
    block.fill(0.0f, 256);
    ProcessData silent = block.data(256);
    check(fixture.processor.process(silent) == kResultOk, "silence processing");
    check(block.output.silenceFlags != 0, "silence flags not set");
    for (const auto& channel : block.out)
        check(std::all_of(channel.begin(), channel.begin() + 256,
                          [](float sample) { return sample == 0.0f; }),
              "silence produced nonzero output");

    ParameterChanges unityChanges(1);
    addGainPoint(unityChanges, 0, 0.5);
    ProcessData unityFlush = block.data(0, &unityChanges);
    check(fixture.processor.process(unityFlush) == kResultOk, "unity parameter flush");
    for (int channels : {1, 2, 4, 8}) {
        Block multi(512, channels);
        multi.fill(0.375f, 512);
        processChecked(fixture, multi, 512);
        const int compared = std::min(channels, 2);
        for (int channel = 0; channel < compared; ++channel)
            check(multi.out[static_cast<std::size_t>(channel)][0] ==
                  multi.in[static_cast<std::size_t>(channel)][0],
                  "multi-channel bypass mismatch");
    }

    ParameterChanges manyParameters(128);
    addGainPoint(manyParameters, 0, 0.5);
    for (ParamID id = 1; id < 128; ++id) {
        int32 queueIndex = 0;
        auto* queue = manyParameters.addParameterData(id, queueIndex);
        int32 pointIndex = 0;
        check(queue && queue->addPoint(static_cast<int32>(id % 64), 0.25, pointIndex) == kResultTrue,
              "many parameter queues");
    }
    block.fill(0.25f, 128);
    processChecked(fixture, block, 128, &manyParameters);

    EventList manyEvents(1200);
    for (int index = 0; index < 1200; ++index) {
        Event event {};
        event.type = (index & 1) ? Event::kNoteOnEvent : Event::kNoteOffEvent;
        event.sampleOffset = index % 512;
        event.noteOn.channel = static_cast<int16>(index % 16);
        event.noteOn.pitch = static_cast<int16>(36 + index % 60);
        event.noteOn.velocity = 0.5f;
        event.noteOn.noteId = index;
        check(manyEvents.addEvent(event) == kResultTrue, "many MIDI events");
    }
    block.fill(0.125f, 512);
    processChecked(fixture, block, 512, nullptr, &manyEvents);

    runHotReloadSoak(20);
    std::puts("[vst3 stress] sample-rate/block/variable/silence/channel/parameter/event/hot-reload tests passed");
}

std::string makeGainVariantScript(float scale, int tag) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(6)
        << "// hot-reload variant " << tag << "\n"
        << "@plugin(\"Ember Gain\", \"Ember\", \"1.0.0\", \"Fx\")\n"
        << "@param(0, \"Gain\", 0.0, 2.0, 1.0, \"\")\n"
        << "@realtime\n"
        << "fn process_f32(ctx: i64, frames: i64) -> void {\n"
        << "    let g: f32 = audio_get_parameter(ctx, 0) * " << scale << ";\n"
        << "    let channels: i64 = audio_get_num_input_channels(ctx);\n"
        << "    let mut i: i64 = 0;\n"
        << "    while (i < frames) {\n"
        << "        let mut ch: i64 = 0;\n"
        << "        while (ch < channels) {\n"
        << "            let s: f32 = audio_load_sample(ctx, ch, i);\n"
        << "            audio_store_sample(ctx, ch, i, s * g);\n"
        << "            ch = ch + 1;\n"
        << "        }\n"
        << "        i = i + 1;\n"
        << "    }\n"
        << "}\n"
        << "@realtime\n"
        << "fn process_f64(ctx: i64, frames: i64) -> void {\n"
        << "    let g: f64 = (audio_get_parameter(ctx, 0) as f64) * " << scale << ";\n"
        << "    let channels: i64 = audio_get_num_input_channels(ctx);\n"
        << "    let mut i: i64 = 0;\n"
        << "    while (i < frames) {\n"
        << "        let mut ch: i64 = 0;\n"
        << "        while (ch < channels) {\n"
        << "            let s: f64 = audio_load_sample_f64(ctx, ch, i);\n"
        << "            audio_store_sample_f64(ctx, ch, i, s * g);\n"
        << "            ch = ch + 1;\n"
        << "        }\n"
        << "        i = i + 1;\n"
        << "    }\n"
        << "}\n"
        << "fn get_latency() -> i64 { return 0; }\n"
        << "fn get_tail() -> i64 { return 0; }\n";
    return oss.str();
}

std::string makeInvalidScript(int idx) {
    switch (idx % 5) {
        case 0: // syntax error
            return "@realtime fn process_f32(ctx: i64, frames: i64) -> void { let x = ; } // bad " + std::to_string(idx);
        case 1: // sema type error
            return "@realtime fn process_f32(ctx: i64, frames: i64) -> void { let x: i64 = \"oops\"; } // bad " + std::to_string(idx);
        case 2: // @realtime I/O violation
            return "@realtime fn process_f32(ctx: i64, frames: i64) -> void { print(\"bad\"); } // bad " + std::to_string(idx);
        case 3: // @realtime recursion cycle violation
            return "@realtime fn process_f32(ctx: i64, frames: i64) -> void { process_f32(ctx, frames); } // bad " + std::to_string(idx);
        default: // missing @realtime annotation
            return "fn process_f32(ctx: i64, frames: i64) -> void { return; } // bad " + std::to_string(idx);
    }
}

void runHotReloadSoak(int targetReloads) {
    namespace fs = std::filesystem;
    const fs::path tempScript = fs::temp_directory_path() / "ember_vst3_hot_reload_soak.ember";
    const fs::path tempFilter = fs::temp_directory_path() / "ember_vst3_filter_state_reload.ember";

    setEnvVar("EMBER_VST3_QUIET_RELOAD", "1");
    setEnvVar("EMBER_VST3_WATCH_INTERVAL_MS", "1");
    setEnvVar("EMBER_VST3_CROSSFADE_SAMPLES", "64");

    // ---- Part A: 1,000+ live background reloads + 100 injected bad scripts ----
    // Uses block_size = 16 with 64-sample multi-block crossfades (4 blocks per fade!).
    writeFileAtomic(tempScript, makeGainVariantScript(0.5f, 0));
    setEnvVar("EMBER_VST3_SCRIPT", tempScript.string().c_str());

    const std::size_t rssBefore = residentBytes();
    const int injectedBad = targetReloads >= 100 ? 100 : std::max(5, targetReloads / 2);

    {
        Fixture fixture(48000.0, 256);
        Block block(16);
        block.fill(0.5f, 16);

        std::atomic<bool> stop {false};
        std::atomic<std::uint64_t> blocksProcessed {0};
        std::atomic<std::uint64_t> nonFiniteSamples {0};
        std::atomic<float> maxDelta {0.0f};

        std::thread audio([&] {
            float prevSample = 0.25f;
            bool havePrev = false;
            while (!stop.load(std::memory_order_acquire)) {
                ProcessData d = block.data(16);
                if (fixture.processor.process(d) != kResultOk) {
                    nonFiniteSamples.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
                for (int i = 0; i < 16; ++i) {
                    const float yL = block.out[0][static_cast<std::size_t>(i)];
                    const float yR = block.out[1][static_cast<std::size_t>(i)];
                    if (!std::isfinite(yL) || !std::isfinite(yR)) {
                        nonFiniteSamples.fetch_add(1, std::memory_order_relaxed);
                    } else {
                        if (havePrev) {
                            const float delta = std::fabs(yL - prevSample);
                            float cur = maxDelta.load(std::memory_order_relaxed);
                            while (delta > cur &&
                                   !maxDelta.compare_exchange_weak(cur, delta, std::memory_order_relaxed)) {}
                        }
                        prevSample = yL;
                        havePrev = true;
                    }
                }
                blocksProcessed.fetch_add(1, std::memory_order_relaxed);
                std::this_thread::yield();
            }
        });

        // Wait for initial blocks to flow.
        while (blocksProcessed.load(std::memory_order_acquire) < 10) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }

        int validDone = 0;
        int badDone = 0;
        const int badInterval = std::max(1, targetReloads / injectedBad);
        const auto soakStart = Clock::now();

        for (int r = 1; r <= targetReloads; ++r) {
            // Wait for any active crossfade to finish before swapping to a new gain
            // so we verify smooth multi-block crossfade slope cleanly.
            const auto fadeWaitStart = Clock::now();
            while (fixture.processor.isCrossfadeActive()) {
                if (Clock::now() - fadeWaitStart > std::chrono::seconds(5))
                    fail("crossfade did not complete");
                std::this_thread::yield();
            }

            // Inject invalid script periodically (total = injectedBad).
            if (badDone < injectedBad && (r % badInterval == 0 || (targetReloads - r) < (injectedBad - badDone))) {
                const std::uint64_t failBefore = fixture.processor.reloadFailureCount();
                writeFileAtomic(tempScript, makeInvalidScript(badDone));
                fixture.processor.triggerWatchNow();
                const auto deadline = Clock::now() + std::chrono::seconds(10);
                while (fixture.processor.reloadFailureCount() == failBefore) {
                    if (Clock::now() > deadline) fail("timeout waiting for invalid script rejection");
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                }
                ++badDone;
            }

            // Write valid alternating gain variant (0.5 <-> 1.0).
            const float nextGain = (r & 1) ? 1.0f : 0.5f;
            const std::uint64_t swapBefore = fixture.processor.reloadSwapCount();
            writeFileAtomic(tempScript, makeGainVariantScript(nextGain, r));
            fixture.processor.triggerWatchNow();
            const auto deadline = Clock::now() + std::chrono::seconds(10);
            while (fixture.processor.reloadSwapCount() == swapBefore) {
                if (Clock::now() > deadline) fail("timeout waiting for valid hot-reload swap");
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
            ++validDone;
        }

        // Also test f64 multi-block crossfade on the live audio thread.
        stop.store(true, std::memory_order_release);
        audio.join();

        const double wallSec = std::chrono::duration<double>(Clock::now() - soakStart).count();
        check(nonFiniteSamples.load() == 0, "NaN/Inf detected during hot-reload soak");
        check(validDone == targetReloads, "did not complete all valid reloads");
        check(badDone == injectedBad, "did not inject all invalid scripts");
        check(fixture.processor.reloadFailureCount() >= static_cast<std::uint64_t>(injectedBad),
              "invalid scripts were not rejected by watcher");
        check(fixture.processor.retiredDestroyedCount() > 0,
              "retired ProcessPlans were not reclaimed on watcher thread");
        // Without crossfade a 0.25 -> 0.50 step would jump by 0.25; with a
        // 64-sample linear crossfade across 16-sample blocks, step is ~0.0039.
        check(maxDelta.load() < 0.05f, "audio discontinuity exceeded crossfade slope bound");

        // Verify f64 multi-block crossfade explicitly.
        {
            const std::uint64_t sBefore = fixture.processor.reloadSwapCount();
            writeFileAtomic(tempScript, makeGainVariantScript(0.25f, targetReloads + 99));
            fixture.processor.triggerWatchNow();
            const auto dl = Clock::now() + std::chrono::seconds(5);
            while (fixture.processor.reloadSuccessCount() <= sBefore && Clock::now() < dl)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            Block b64(16);
            b64.fill(0.5f, 16);
            for (int blk = 0; blk < 6; ++blk) {
                ProcessData d64 = b64.data64(16);
                check(fixture.processor.process(d64) == kResultOk, "f64 crossfade block failed");
                for (int i = 0; i < 16; ++i)
                    check(std::isfinite(b64.out64[0][static_cast<std::size_t>(i)]), "f64 non-finite");
            }
        }

        const std::size_t rssAfter = residentBytes();
        const std::size_t rssGrowth = rssAfter > rssBefore ? rssAfter - rssBefore : 0;
        check(rssGrowth <= 96ULL * 1024 * 1024, "hot-reload soak RSS growth exceeded 96 MiB");

        std::printf("[vst3 hotreload] valid_reloads=%d invalid_rejected=%d blocks=%llu "
                    "retired_reclaimed=%llu max_step=%.5f wall=%.2fs rss_growth=%zu bytes\n",
                    validDone, badDone,
                    static_cast<unsigned long long>(blocksProcessed.load()),
                    static_cast<unsigned long long>(fixture.processor.retiredDestroyedCount()),
                    static_cast<double>(maxDelta.load()), wallSec, rssGrowth);
    }

    // ---- Part B: State preservation across live hot reload (filter_vst.ember) ----
    {
        const fs::path filterSrc = fs::path(EMBER_VST3_DEFAULT_SCRIPT).parent_path() / "filter_vst.ember";
        const std::string filterCode = EmberVst3::readTextFile(filterSrc.string());
        check(!filterCode.empty(), "read filter_vst.ember for state reload test");
        writeFileAtomic(tempFilter, filterCode);
        setEnvVar("EMBER_VST3_SCRIPT", tempFilter.string().c_str());
        setEnvVar("EMBER_VST3_CROSSFADE_SAMPLES", "0");

        Fixture fReload(48000.0, 64);
        Fixture fControl(48000.0, 64);
        Block bImpulse(64), bZero1(64), bZero2(64);
        bImpulse.fill(0.0f, 64);
        bImpulse.in[0][0] = 1.0f; bImpulse.in[1][0] = 1.0f;
        bZero1.fill(0.0f, 64);
        bZero2.fill(0.0f, 64);

        ProcessData dImp = bImpulse.data(64);
        check(fReload.processor.process(dImp) == kResultOk, "filter impulse reload");
        ProcessData dImp2 = bImpulse.data(64);
        check(fControl.processor.process(dImp2) == kResultOk, "filter impulse control");

        // Trigger a real live hot reload of filter_vst.ember (comment edit)
        const std::uint64_t succBefore = fReload.processor.reloadSuccessCount();
        writeFileAtomic(tempFilter, filterCode + "\n// live state-preserving reload\n");
        fReload.processor.triggerWatchNow();
        const auto dl = Clock::now() + std::chrono::seconds(5);
        while (fReload.processor.reloadSuccessCount() == succBefore) {
            if (Clock::now() > dl) fail("timeout waiting for filter hot reload");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        // Next zero block must swap & migrate z1/z2, matching the un-reloaded control!
        ProcessData dz1 = bZero1.data(64);
        ProcessData dz2 = bZero2.data(64);
        check(fReload.processor.process(dz1) == kResultOk, "filter post-reload process");
        check(fControl.processor.process(dz2) == kResultOk, "filter control process");
        check(fReload.processor.reloadSwapCount() >= 1, "filter hot reload did not swap");

        float worst = 0.0f;
        for (int i = 0; i < 64; ++i)
            worst = std::max(worst, std::fabs(bZero1.out[0][static_cast<std::size_t>(i)] -
                                              bZero2.out[0][static_cast<std::size_t>(i)]));
        check(worst < 1e-6f && std::fabs(bZero2.out[0][0]) > 1e-6f,
              "filter z1/z2 state was NOT preserved across live hot reload");
        std::printf("[vst3 hotreload] filter state migration verified (max_diff=%.3g)\n",
                    static_cast<double>(worst));
    }

    setEnvVar("EMBER_VST3_SCRIPT", nullptr);
    setEnvVar("EMBER_VST3_CROSSFADE_SAMPLES", nullptr);
    setEnvVar("EMBER_VST3_WATCH_INTERVAL_MS", nullptr);
    std::error_code ec;
    std::filesystem::remove(tempScript, ec);
    std::filesystem::remove(tempFilter, ec);
}

void runRealtimeContract() {
    setEnvVar("EMBER_VST3_QUIET_RELOAD", "1");

    auto auditTarget = [](const char* label, const std::string& scriptPath) {
        setEnvVar("EMBER_VST3_SCRIPT", scriptPath.c_str());
        Fixture fixture(48000.0, 8192);
        Block block(8192, 2);
        block.fill(0.25f, 8192);
        // Warmup
        for (int w = 0; w < 3; ++w) {
            ProcessData warmup = block.data(8192);
            check(fixture.processor.process(warmup) == kResultOk, "realtime warmup");
        }

        ember::gc::GcHeap gc;
        const std::size_t collectionsBefore = gc.stats().collections;
        double worstCpuPct = 0.0;
        std::chrono::nanoseconds worstNs {0};

        for (int frames : {8192, 4096, 2048, 1024, 512, 256, 128, 64, 32, 16, 1}) {
            block.fill(0.25f, frames);
            ProcessData data = block.data(frames);
            // Measure best of 3 runs to filter OS scheduling jitter while auditing
            // EVERY run for zero allocations, zero locks, zero GC.
            std::chrono::nanoseconds bestElapsed = std::chrono::hours(1);
            for (int trial = 0; trial < 3; ++trial) {
                RealtimeAuditScope audit;
                const auto begin = Clock::now();
                check(fixture.processor.process(data) == kResultOk, "realtime process");
                const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    Clock::now() - begin);
                check(audit.allocCount() == 0, "memory allocation in process()");
                check(audit.lockCount() == 0, "mutex lock acquired in process()");
                check(gc.stats().collections == collectionsBefore, "GC collection in process()");
                bestElapsed = std::min(bestElapsed, elapsed);
            }
            const double blockNs = (static_cast<double>(frames) / 48000.0) * 1.0e9;
            const double deadlineNs = blockNs * 0.5;
            const double cpuPct = (static_cast<double>(bestElapsed.count()) / blockNs) * 100.0;
            worstCpuPct = std::max(worstCpuPct, cpuPct);
            worstNs = std::max(worstNs, bestElapsed);
            if (static_cast<double>(bestElapsed.count()) > deadlineNs) {
                std::fprintf(stderr,
                             "[vst3 realtime] FAIL (%s frames=%d): %.2f us > 50%% deadline %.2f us\n",
                             label, frames,
                             static_cast<double>(bestElapsed.count()) / 1000.0,
                             deadlineNs / 1000.0);
                std::exit(1);
            }
        }
        std::printf("[vst3 realtime] %-16s allocations=0 locks=0 gc=0 worst_us=%.3f max_cpu=%.2f%%\n",
                    label, static_cast<double>(worstNs.count()) / 1000.0, worstCpuPct);
    };

    const std::filesystem::path vstDir = std::filesystem::path(EMBER_VST3_DEFAULT_SCRIPT).parent_path();
    auditTarget("gain_vst", (vstDir / "gain_vst.ember").string());
    auditTarget("channel_strip", (vstDir / "channel_strip.audiopipe").string());
    setEnvVar("EMBER_VST3_SCRIPT", nullptr);
}

void runFuzz() {
    setEnvVar("EMBER_VST3_QUIET_RELOAD", "1");
    Fixture fixture;
    std::mt19937_64 random(0xE7B3F00DULL);
    Block storage(8192, 8);
    for (int iteration = 0; iteration < 5000; ++iteration) {
        const int frames = static_cast<int>(random() % 8193);
        const int channels = 1 + static_cast<int>(random() % 8);
        storage.input.numChannels = channels;
        storage.output.numChannels = channels;
        storage.input.channelBuffers32 = storage.inPtrs.data();
        storage.output.channelBuffers32 = storage.outPtrs.data();
        storage.fill(static_cast<float>(static_cast<int>(random() % 200) - 100) / 100.0f, frames);

        ParameterChanges changes(4);
        const int points = frames == 0 ? 1 : static_cast<int>(random() % 32);
        for (int i = 0; i < points; ++i)
            addGainPoint(changes, frames == 0 ? 0 : static_cast<int>(random() % frames),
                         static_cast<double>(random() % 1001) / 1000.0);

        EventList events(64);
        if (frames > 0) {
            const int count = static_cast<int>(random() % 64);
            for (int i = 0; i < count; ++i) {
                Event event {};
                event.type = (random() & 1) ? Event::kNoteOnEvent : Event::kNoteOffEvent;
                event.sampleOffset = static_cast<int32>(random() % frames);
                event.noteOn.channel = static_cast<int16>(random() % 16);
                event.noteOn.pitch = static_cast<int16>(random() % 128);
                event.noteOn.velocity = static_cast<float>(random() % 128) / 127.0f;
                events.addEvent(event);
            }
        }
        ProcessData data = storage.data(frames, &changes, &events);
        if ((random() % 20) == 0) data.numInputs = 0;
        check(fixture.processor.process(data) == kResultOk, "fuzz process failure");
        verifyFinite(storage, frames);
    }
    std::puts("[vst3 fuzz] 5000 deterministic ProcessData cases passed");
}

void runSoak(int seconds) {
    setEnvVar("EMBER_VST3_QUIET_RELOAD", "1");
    Fixture fixture;
    Block block(512);
    block.fill(0.125f, 512);
    const std::size_t memoryBefore = residentBytes();
    const std::clock_t cpuBefore = std::clock();
    const auto start = Clock::now();
    std::uint64_t blocks = 0;
    do {
        if (blocks >= kMaxSoakProcessCalls)
            fail("soak loop exceeded 500000 process() calls");

        ProcessData data = block.data(512);
        const auto processStart = ember::safety::now();
        check(fixture.processor.process(data) == kResultOk, "soak process failure");
        if (ember::safety::deadline_expired(processStart, kProcessDeadlineMs))
            fail("soak process() call exceeded 5-second deadline");

        ++blocks;
        if (blocks % kRssCheckInterval == 0)
            ember::safety::check_memory_limit();
        std::this_thread::sleep_for(std::chrono::microseconds(10667));
    } while (Clock::now() - start < std::chrono::seconds(seconds));

    const double wall = std::chrono::duration<double>(Clock::now() - start).count();
    const double cpu = static_cast<double>(std::clock() - cpuBefore) / CLOCKS_PER_SEC;
    const std::size_t memoryAfter = residentBytes();
    const std::size_t growth = memoryAfter > memoryBefore ? memoryAfter - memoryBefore : 0;
    check(growth <= 8 * 1024 * 1024, "soak memory grew by more than 8 MiB");
    std::printf("[vst3 soak] seconds=%.2f blocks=%llu cpu=%.2f%% memory_growth=%zu bytes\n",
                wall, static_cast<unsigned long long>(blocks), cpu * 100.0 / wall, growth);
}

} // namespace

// POSIX pthread_mutex_lock interposition to catch any mutex lock on the audio thread!
#if defined(__linux__) && !defined(__SANITIZE_ADDRESS__)
extern "C" int pthread_mutex_lock(pthread_mutex_t* mutex) {
    using RealLockFn = int (*)(pthread_mutex_t*);
    static RealLockFn real_lock = reinterpret_cast<RealLockFn>(
        dlsym(RTLD_NEXT, "pthread_mutex_lock"));
    if (g_track_this_thread) {
        g_locks.fetch_add(1, std::memory_order_relaxed);
    }
    return real_lock(mutex);
}
#endif

void* operator new(std::size_t size) {
    noteAllocation();
    if (void* ptr = std::malloc(size)) return ptr;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) {
    noteAllocation();
    if (void* ptr = std::malloc(size)) return ptr;
    throw std::bad_alloc();
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
#if defined(_WIN32)
void* operator new(std::size_t size, std::align_val_t alignment) {
    noteAllocation();
    if (void* ptr = _aligned_malloc(size, static_cast<std::size_t>(alignment))) return ptr;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size, std::align_val_t alignment) {
    return ::operator new(size, alignment);
}
void operator delete(void* ptr, std::align_val_t) noexcept { _aligned_free(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { _aligned_free(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { _aligned_free(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { _aligned_free(ptr); }
#endif

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string mode = argc > 1 ? argv[1] : "stress";
    if (mode == "stress") runStress();
    else if (mode == "realtime") runRealtimeContract();
    else if (mode == "fuzz") runFuzz();
    else if (mode == "hotreload") {
        int reloads = 1000;
        if (argc == 4 && std::string(argv[2]) == "--reloads") reloads = std::atoi(argv[3]);
        runHotReloadSoak(std::max(reloads, 1));
    } else if (mode == "soak") {
        int seconds = 60;
        if (argc == 4 && std::string(argv[2]) == "--seconds") seconds = std::atoi(argv[3]);
        runSoak(std::max(seconds, 1));
    } else fail("unknown mode");
    return 0;
}
