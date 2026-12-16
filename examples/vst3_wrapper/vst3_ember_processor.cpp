#include "vst3_ember_processor.h"

#include "safety.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>
#include <string_view>

#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace EmberVst3 {

using namespace Steinberg;
using namespace Steinberg::Vst;

const FUID kProcessorUID(0xE34B51D2, 0xA44148B8, 0x93D690AD, 0x036CEBD1);

namespace {

constexpr uint32_t kStateMagic = 0x36564245; // "EBV6" little-endian
constexpr int32_t kStateVersionV1 = 1;
constexpr int32_t kStateVersionV2 = 2;
constexpr int32_t kStateVersion = 3;
constexpr std::size_t kDefaultCrossfadeSamples = 64;
constexpr std::size_t kMaxCrossfadeSamples = 4096;
constexpr std::size_t kDefaultWatchIntervalMs = 50;
constexpr float kRunawayClampF32 = 16.0f;
constexpr double kRunawayClampF64 = 16.0;

// Hardware denormal flushing guard for deterministic audio-thread performance.
// Enables FTZ + DAZ on x86-64 (MXCSR |= 0x8040) and FZ on ARM64 (FPCR |= 1<<24),
// restoring the caller's exact FP control register on scope exit.
struct ScopedDenormalDisabler {
#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE__)
    unsigned int saved_mxcsr {0};
    ScopedDenormalDisabler() noexcept {
        saved_mxcsr = _mm_getcsr();
        _mm_setcsr(saved_mxcsr | 0x8040u);
    }
    ~ScopedDenormalDisabler() noexcept {
        _mm_setcsr(saved_mxcsr);
    }
#elif defined(__aarch64__) || defined(_M_ARM64)
    std::uint64_t saved_fpcr {0};
    ScopedDenormalDisabler() noexcept {
        std::uint64_t v = 0;
        __asm__ __volatile__("mrs %0, fpcr" : "=r"(v));
        saved_fpcr = v;
        v |= (1ULL << 24);
        __asm__ __volatile__("msr fpcr, %0" :: "r"(v));
    }
    ~ScopedDenormalDisabler() noexcept {
        __asm__ __volatile__("msr fpcr, %0" :: "r"(saved_fpcr));
    }
#else
    ScopedDenormalDisabler() noexcept = default;
    ~ScopedDenormalDisabler() noexcept = default;
#endif
    ScopedDenormalDisabler(const ScopedDenormalDisabler&) = delete;
    ScopedDenormalDisabler& operator=(const ScopedDenormalDisabler&) = delete;
};

struct ScopedAudioEpochPin {
    std::atomic<std::uint64_t>& pin;
    ScopedAudioEpochPin(const std::atomic<std::uint64_t>& globalEpoch,
                        std::atomic<std::uint64_t>& pinSlot) noexcept
        : pin(pinSlot) {
        const std::uint64_t e = globalEpoch.load(std::memory_order_acquire);
        pin.store(e == 0 ? 1 : e, std::memory_order_release);
    }
    ~ScopedAudioEpochPin() noexcept {
        pin.store(0, std::memory_order_release);
    }
};

std::string configuredScriptPath() {
    if (const char* configured = std::getenv("EMBER_VST3_SCRIPT")) {
        if (*configured) return configured;
    }
#ifdef EMBER_VST3_DEFAULT_SCRIPT
    return EMBER_VST3_DEFAULT_SCRIPT;
#else
    return "gain_vst.ember";
#endif
}

std::size_t parseEnvSize(const char* name, std::size_t fallback,
                         std::size_t lo, std::size_t hi) {
    const char* configured = std::getenv(name);
    if (!configured || !*configured) return fallback;
    std::string_view sv(configured);
    unsigned long long value = 0;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) return fallback;
    return static_cast<std::size_t>(std::clamp<unsigned long long>(value, lo, hi));
}

std::size_t configuredCrossfadeSamples() {
    return parseEnvSize("EMBER_VST3_CROSSFADE_SAMPLES",
                        kDefaultCrossfadeSamples, 0, kMaxCrossfadeSamples);
}

std::size_t configuredWatchIntervalMs() {
    return parseEnvSize("EMBER_VST3_WATCH_INTERVAL_MS",
                        kDefaultWatchIntervalMs, 1, 5000);
}

bool isQuietHotReload() {
    const char* q = std::getenv("EMBER_VST3_QUIET_RELOAD");
    return q && *q && *q != '0';
}

void sanitizeBufferF32(float* buf, int32 frames) noexcept {
    if (!buf || frames <= 0) return;
    for (int32 i = 0; i < frames; ++i) {
        float s = buf[i];
        if (!std::isfinite(s)) s = 0.0f;
        else if (s > kRunawayClampF32) s = kRunawayClampF32;
        else if (s < -kRunawayClampF32) s = -kRunawayClampF32;
        buf[i] = s;
    }
}

void sanitizeBufferF64(double* buf, int32 frames) noexcept {
    if (!buf || frames <= 0) return;
    for (int32 i = 0; i < frames; ++i) {
        double s = buf[i];
        if (!std::isfinite(s)) s = 0.0;
        else if (s > kRunawayClampF64) s = kRunawayClampF64;
        else if (s < -kRunawayClampF64) s = -kRunawayClampF64;
        buf[i] = s;
    }
}

} // namespace

EmberProcessor::EmberProcessor()
    : crossfade_samples_(configuredCrossfadeSamples()),
      watch_interval_ms_(configuredWatchIntervalMs()) {}

EmberProcessor::~EmberProcessor() {
    stopHotReload();
    reclaimRetiredPlans(true);
    delete pending_plan_.exchange(nullptr, std::memory_order_acq_rel);
    delete active_plan_.exchange(nullptr, std::memory_order_acq_rel);
}

FUnknown* EmberProcessor::createInstance(void*) {
    return static_cast<IAudioProcessor*>(new EmberProcessor);
}

void EmberProcessor::allocateCrossfadeScratch(std::size_t maxFrames) {
    const std::size_t frames = std::max<std::size_t>(1, maxFrames);
    crossfade_max_frames_ = frames;
    try {
        crossfade_storage_f32_.assign(frames * 2, 0.0f);
        crossfade_storage_f64_.assign(frames * 2, 0.0);
    } catch (...) {
        crossfade_storage_f32_.clear();
        crossfade_storage_f64_.clear();
    }
    if (crossfade_storage_f32_.size() == frames * 2) {
        crossfade_channels_f32_[0] = crossfade_storage_f32_.data();
        crossfade_channels_f32_[1] = crossfade_storage_f32_.data() + frames;
    } else {
        crossfade_channels_f32_ = {{nullptr, nullptr}};
    }
    if (crossfade_storage_f64_.size() == frames * 2) {
        crossfade_channels_f64_[0] = crossfade_storage_f64_.data();
        crossfade_channels_f64_[1] = crossfade_storage_f64_.data() + frames;
    } else {
        crossfade_channels_f64_ = {{nullptr, nullptr}};
    }
}

void EmberProcessor::configureParametersFromPlan(const ProcessPlan& plan) {
    parameters.removeAll();
    parameter_values_.fill(0.0f);
    parameter_minimums_.fill(0.0f);
    parameter_maximums_.fill(1.0f);

    plugin_parameter_count_ = std::min<std::size_t>(plan.params.size(), kMaxPipelineParams);
    if (plugin_parameter_count_ == 0) {
        plugin_parameter_count_ = 1;
        parameter_values_[0] = 1.0f;
        parameter_minimums_[0] = 0.0f;
        parameter_maximums_[0] = 2.0f;
        parameters.addParameter(new RangeParameter(
            STR16("Gain"), kGainParamId, nullptr, 0.0, 2.0, 1.0, 0,
            ParameterInfo::kCanAutomate));
        gain_profile_ = true;
        return;
    }

    gain_profile_ = (!plan.is_pipeline && plugin_parameter_count_ == 1 &&
                     plan.params[0].title == "Gain");

    for (std::size_t i = 0; i < plugin_parameter_count_; ++i) {
        const auto& spec = plan.params[i];
        parameter_values_[i] = spec.default_value;
        parameter_minimums_[i] = spec.min_value;
        parameter_maximums_[i] = spec.max_value;

        String128 title16 {};
        String128 units16 {};
        copyAsciiToString128(title16, spec.title.c_str());
        copyAsciiToString128(units16, spec.units.c_str());
        parameters.addParameter(new RangeParameter(
            title16, static_cast<ParamID>(i),
            spec.units.empty() ? nullptr : units16,
            static_cast<ParamValue>(spec.min_value),
            static_cast<ParamValue>(spec.max_value),
            static_cast<ParamValue>(spec.default_value),
            0, ParameterInfo::kCanAutomate));
    }
}

std::string EmberProcessor::snapshotWatchedFiles(const std::vector<std::string>& files) const {
    std::ostringstream oss;
    for (const auto& f : files) {
        const std::string content = readTextFile(f);
        oss << f << '\0' << content.size() << '\0' << content << '\0';
    }
    return oss.str();
}

tresult PLUGIN_API EmberProcessor::initialize(FUnknown* context) {
    const tresult result = SingleComponentEffect::initialize(context);
    if (result != kResultOk) return result;

    // Disable process-wide RSS abort failsafe inside host/DAW processes.
    ember::safety::set_memory_limit_kb(0);

    addAudioInput(STR16("Stereo In"), SpeakerArr::kStereo);
    addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
    addEventInput(STR16("Event In"));
    addEventOutput(STR16("Event Out"));
    processContextRequirements.needTransportState().needTempo().needProjectTimeMusic();

    audio_state_scratch_.assign(kStateScratchBytes, 0);
    ui_state_scratch_.assign(kStateScratchBytes, 0);
    allocateCrossfadeScratch(max_block_size_);

    script_path_ = configuredScriptPath();
    if (!loadInitialPlan()) {
        SingleComponentEffect::terminate();
        return kResultFalse;
    }
    if (ProcessPlan* initial = active_plan_.load(std::memory_order_acquire);
        initial && initial->meta.has_sidechain) {
        addAudioInput(STR16("Sidechain In"), SpeakerArr::kStereo, kAux, 0);
        has_sidechain_bus_ = true;
    }
    if (const char* presetEnv = std::getenv("EMBER_VST3_PRESET"); presetEnv && *presetEnv) {
        for (std::size_t pi = 0; pi < presets_.size(); ++pi) {
            if (presets_[pi].name == presetEnv) {
                applyPreset(pi);
                break;
            }
        }
    }
    refreshLatencyAndTail();
    startHotReload();
    return kResultOk;
}

bool EmberProcessor::applyPreset(std::size_t index) {
    if (index >= presets_.size()) return false;
    const auto& preset = presets_[index];
    const std::size_t count = std::min(preset.param_values.size(), plugin_parameter_count_);
    for (std::size_t i = 0; i < count; ++i) {
        const float clamped = std::clamp(
            preset.param_values[i], parameter_minimums_[i], parameter_maximums_[i]);
        parameter_values_[i] = clamped;
        const float span = parameter_maximums_[i] - parameter_minimums_[i];
        setParamNormalized(static_cast<ParamID>(i), span > 0.0f
            ? (clamped - parameter_minimums_[i]) / span : 0.0f);
    }
    active_preset_index_ = static_cast<int>(index);
    return true;
}

bool EmberProcessor::loadInitialPlan() {
    if (script_path_.empty()) script_path_ = configuredScriptPath();
    const std::string source = readTextFile(script_path_);
    std::string error;
    auto plan = ProcessPlan::compileFromPath(script_path_, source, max_block_size_, 2, error);
    if (!plan) {
        std::fprintf(stderr, "[Ember VST3] %s: %s\n", script_path_.c_str(), error.c_str());
        return false;
    }

    watched_files_ = plan->watched_files;
    watched_snapshot_ = snapshotWatchedFiles(watched_files_);
    presets_ = plan->presets;
    active_preset_index_ = presets_.empty() ? -1 : 0;
    configureParametersFromPlan(*plan);

    ProcessPlan* prev = active_plan_.exchange(plan.release(), std::memory_order_acq_rel);
    delete prev;
    return true;
}

void EmberProcessor::startHotReload() {
    stop_watcher_.store(false, std::memory_order_release);
    try {
        watcher_ = std::thread(&EmberProcessor::watchScript, this);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[Ember VST3] cannot start hot-reload watcher: %s\n", error.what());
    }
}

void EmberProcessor::stopHotReload() noexcept {
    stop_watcher_.store(true, std::memory_order_release);
    watcher_cv_.notify_all();
    if (watcher_.joinable()) watcher_.join();
}

void EmberProcessor::triggerWatchNow() noexcept {
    watch_poke_.fetch_add(1, std::memory_order_acq_rel);
    watcher_cv_.notify_all();
}

void EmberProcessor::watchScript() {
    std::uint64_t seenPoke = watch_poke_.load(std::memory_order_acquire);
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(watcher_mutex_);
            watcher_cv_.wait_for(
                lock, std::chrono::milliseconds(watch_interval_ms_),
                [this, seenPoke] {
                    return stop_watcher_.load(std::memory_order_acquire) ||
                           watch_poke_.load(std::memory_order_acquire) != seenPoke;
                });
            if (stop_watcher_.load(std::memory_order_acquire)) break;
            seenPoke = watch_poke_.load(std::memory_order_acquire);
        }

        reclaimRetiredPlans(false);

        // Keep at most one unconsumed candidate plan in flight.
        if (pending_plan_.load(std::memory_order_acquire) != nullptr) continue;

        const std::string snapshot = snapshotWatchedFiles(watched_files_);
        if (snapshot == watched_snapshot_) continue;
        watched_snapshot_ = snapshot;

        const std::string rootSource = readTextFile(script_path_);
        std::string error;
        auto candidate = ProcessPlan::compileFromPath(
            script_path_, rootSource, max_block_size_, 2, error);
        if (!candidate) {
            reload_failure_count_.fetch_add(1, std::memory_order_acq_rel);
            if (!isQuietHotReload()) {
                std::fprintf(stderr,
                             "[Ember VST3] hot reload failed for %s: %s; retaining last known-good plan\n",
                             script_path_.c_str(), error.c_str());
            }
            reclaimRetiredPlans(false);
            continue;
        }

        watched_files_ = candidate->watched_files;
        watched_snapshot_ = snapshotWatchedFiles(watched_files_);

        ProcessPlan* raw = candidate.release();
        ProcessPlan* expected = nullptr;
        if (!pending_plan_.compare_exchange_strong(expected, raw,
                                                   std::memory_order_release,
                                                   std::memory_order_relaxed)) {
            delete raw;
            continue;
        }
        reload_success_count_.fetch_add(1, std::memory_order_acq_rel);
        if (!isQuietHotReload()) {
            std::fprintf(stderr, "[Ember VST3] compiled update for %s; awaiting block boundary\n",
                         script_path_.c_str());
        }
    }
    reclaimRetiredPlans(false);
}

void EmberProcessor::retireFromAudioThread(ProcessPlan* plan) noexcept {
    if (!plan) return;
    plan->retired_epoch = global_epoch_.fetch_add(1, std::memory_order_acq_rel) + 1;
    // Wait-free handoff to watcher thread; never free on the audio thread!
    if (!retired_ring_.push(plan)) {
        // Extremely unlikely (256 un-reclaimed plans in flight); keep in pending
        // or drop without freeing on audio thread. Watcher drains every poll.
    }
}

void EmberProcessor::maybeSwapPendingPlan() noexcept {
    if (pending_plan_.load(std::memory_order_acquire) == nullptr) return;
    // Wait-free deferral if UI thread is currently inside getState/setState.
    if (ui_state_busy_.load(std::memory_order_acquire)) return;

    ProcessPlan* candidate = pending_plan_.exchange(nullptr, std::memory_order_acq_rel);
    if (!candidate) return;

    ProcessPlan* old = active_plan_.load(std::memory_order_acquire);
    if (old) {
        if (!candidate->migrateStateFrom(*old, audio_state_scratch_.data(),
                                         audio_state_scratch_.size())) {
            // load_state trapped: abort swap, keep old active, retire bad candidate!
            reload_failure_count_.fetch_add(1, std::memory_order_acq_rel);
            retireFromAudioThread(candidate);
            return;
        }
    }

    // If a previous crossfade is still in flight, retire its older plan first.
    if (crossfade_old_plan_ != nullptr) {
        ProcessPlan* prevOld = crossfade_old_plan_;
        crossfade_old_plan_ = nullptr;
        crossfade_pinned_plan_.store(nullptr, std::memory_order_release);
        retireFromAudioThread(prevOld);
    }

    if (old && crossfade_samples_ > 0) {
        crossfade_old_plan_ = old;
        crossfade_pinned_plan_.store(old, std::memory_order_release);
        crossfade_pos_ = 0;
        crossfade_len_ = crossfade_samples_;
    } else if (old) {
        retireFromAudioThread(old);
    }

    active_plan_.store(candidate, std::memory_order_release);
    global_epoch_.fetch_add(1, std::memory_order_acq_rel);
    reload_swap_count_.fetch_add(1, std::memory_order_acq_rel);

    latency_samples_.store(candidate->computeLatencySamples(true), std::memory_order_release);
    tail_samples_.store(candidate->computeTailSamples(true), std::memory_order_release);
}

void EmberProcessor::reclaimRetiredPlans(bool forceAll) {
    while (ProcessPlan* p = retired_ring_.pop()) {
        graveyard_.push_back(p);
    }
    if (graveyard_.empty()) return;

    const std::uint64_t pinned = audio_pinned_epoch_.load(std::memory_order_acquire);
    const ProcessPlan* curActive = active_plan_.load(std::memory_order_acquire);
    const ProcessPlan* cfPinned = crossfade_pinned_plan_.load(std::memory_order_acquire);
    const ProcessPlan* uiPinned = ui_active_plan_.load(std::memory_order_acquire);

    std::size_t writeIdx = 0;
    for (std::size_t i = 0; i < graveyard_.size(); ++i) {
        ProcessPlan* p = graveyard_[i];
        const bool inUse = (p == curActive || p == cfPinned || p == uiPinned);
        const bool epochSafe = (pinned == 0 || pinned > p->retired_epoch);
        if (forceAll || (!inUse && epochSafe)) {
            delete p;
            retired_destroyed_count_.fetch_add(1, std::memory_order_acq_rel);
        } else {
            graveyard_[writeIdx++] = p;
        }
    }
    graveyard_.resize(writeIdx);
}

tresult PLUGIN_API EmberProcessor::terminate() {
    active_ = false;
    stopHotReload();

    if (crossfade_old_plan_) {
        retireFromAudioThread(crossfade_old_plan_);
        crossfade_old_plan_ = nullptr;
        crossfade_pinned_plan_.store(nullptr, std::memory_order_release);
    }
    reclaimRetiredPlans(true);

    delete pending_plan_.exchange(nullptr, std::memory_order_acq_rel);
    delete active_plan_.exchange(nullptr, std::memory_order_acq_rel);
    return SingleComponentEffect::terminate();
}

tresult PLUGIN_API EmberProcessor::activateBus(
    MediaType type, BusDirection dir, int32 index, TBool state) {
    const tresult res = SingleComponentEffect::activateBus(type, dir, index, state);
    if (res == kResultOk && type == kAudio && dir == kInput && index == 1 && has_sidechain_bus_) {
        sidechain_bus_active_.store(state != 0, std::memory_order_release);
    }
    return res;
}

tresult PLUGIN_API EmberProcessor::setActive(TBool state) {
    active_ = state != 0;
    return SingleComponentEffect::setActive(state);
}

tresult PLUGIN_API EmberProcessor::setProcessing(TBool) {
    return kResultOk;
}

tresult PLUGIN_API EmberProcessor::setupProcessing(ProcessSetup& setup) {
    const tresult result = SingleComponentEffect::setupProcessing(setup);
    if (result != kResultOk) return result;

    max_block_size_ = static_cast<std::size_t>(std::max<int32>(64, setup.maxSamplesPerBlock));
    allocateCrossfadeScratch(max_block_size_);
    refreshLatencyAndTail();
    return kResultOk;
}

tresult PLUGIN_API EmberProcessor::setBusArrangements(
    SpeakerArrangement* inputs, int32 numInputs,
    SpeakerArrangement* outputs, int32 numOutputs) {
    if (!inputs || !outputs || numOutputs != 1 || outputs[0] != SpeakerArr::kStereo)
        return kResultFalse;
    if (numInputs == 1) {
        if (inputs[0] != SpeakerArr::kStereo) return kResultFalse;
    } else if (numInputs == 2 && has_sidechain_bus_) {
        if (inputs[0] != SpeakerArr::kStereo ||
            (inputs[1] != SpeakerArr::kStereo && inputs[1] != SpeakerArr::kMono))
            return kResultFalse;
    } else {
        return kResultFalse;
    }
    return SingleComponentEffect::setBusArrangements(inputs, numInputs, outputs, numOutputs);
}

tresult PLUGIN_API EmberProcessor::canProcessSampleSize(int32 sampleSize) {
    if (sampleSize == kSample32) return kResultTrue;
    if (sampleSize != kSample64) return kResultFalse;
    ProcessPlan* current = active_plan_.load(std::memory_order_acquire);
    return current && current->supportsF64() ? kResultTrue : kResultFalse;
}

void EmberProcessor::refreshLatencyAndTail() noexcept {
    ui_state_busy_.store(true, std::memory_order_seq_cst);
    ProcessPlan* current = active_plan_.load(std::memory_order_acquire);
    ui_active_plan_.store(current, std::memory_order_seq_cst);
    if (current) {
        latency_samples_.store(current->computeLatencySamples(false), std::memory_order_release);
        tail_samples_.store(current->computeTailSamples(false), std::memory_order_release);
    } else {
        latency_samples_.store(0, std::memory_order_release);
        tail_samples_.store(0, std::memory_order_release);
    }
    ui_active_plan_.store(nullptr, std::memory_order_release);
    ui_state_busy_.store(false, std::memory_order_release);
}

uint32 PLUGIN_API EmberProcessor::getLatencySamples() {
    return latency_samples_.load(std::memory_order_acquire);
}

uint32 PLUGIN_API EmberProcessor::getTailSamples() {
    return tail_samples_.load(std::memory_order_acquire);
}

void EmberProcessor::bypass(ProcessData& data) const noexcept {
    if (data.numOutputs < 1 || !data.outputs) return;
    const bool hasInput = data.numInputs >= 1 && data.inputs;
    const int32 inputChannels = hasInput ? data.inputs[0].numChannels : 0;
    const int32 channels = std::min<int32>(2, data.outputs[0].numChannels);
    const bool sample64 = data.symbolicSampleSize == kSample64;
    const size_t sampleBytes = sample64 ? sizeof(Sample64) : sizeof(Sample32);
    void** outputBuffers = sample64
        ? reinterpret_cast<void**>(data.outputs[0].channelBuffers64)
        : reinterpret_cast<void**>(data.outputs[0].channelBuffers32);
    void** inputBuffers = nullptr;
    if (hasInput) {
        inputBuffers = sample64
            ? reinterpret_cast<void**>(data.inputs[0].channelBuffers64)
            : reinterpret_cast<void**>(data.inputs[0].channelBuffers32);
    }
    if (!outputBuffers) return;
    for (int32 channel = 0; channel < channels; ++channel) {
        void* output = outputBuffers[channel];
        void* input = inputBuffers && channel < inputChannels ? inputBuffers[channel] : nullptr;
        if (!output || data.numSamples <= 0) continue;
        if (input && input != output)
            std::memcpy(output, input, static_cast<size_t>(data.numSamples) * sampleBytes);
        else if (!input)
            std::memset(output, 0, static_cast<size_t>(data.numSamples) * sampleBytes);
    }
    data.outputs[0].silenceFlags = hasInput ? data.inputs[0].silenceFlags : 3u;
}

tresult PLUGIN_API EmberProcessor::process(ProcessData& data) {
    // Flush denormals (FTZ/DAZ on x64, FZ on ARM64) for the entire block.
    ScopedDenormalDisabler denormalGuard;
    // Pin audio epoch for lock-free watcher-thread reclamation.
    ScopedAudioEpochPin epochPin(global_epoch_, audio_pinned_epoch_);

    // Flatten sample-accurate parameter changes into preallocated storage.
    std::size_t changeCount = 0;
    if (data.inputParameterChanges) {
        const int32 queueCount = data.inputParameterChanges->getParameterCount();
        for (int32 queueIndex = 0; queueIndex < queueCount; ++queueIndex) {
            IParamValueQueue* queue = data.inputParameterChanges->getParameterData(queueIndex);
            if (!queue) continue;
            const ParamID id = queue->getParameterId();
            if (id >= plugin_parameter_count_) continue;

            for (int32 pointIndex = 0;
                 pointIndex < queue->getPointCount() && changeCount < parameter_changes_.size();
                 ++pointIndex) {
                int32 sampleOffset = 0;
                ParamValue normalized = 0.0;
                if (queue->getPoint(pointIndex, sampleOffset, normalized) != kResultTrue)
                    continue;
                const float minimum = parameter_minimums_[id];
                const float maximum = parameter_maximums_[id];
                const float value = minimum + static_cast<float>(
                    std::clamp(normalized, 0.0, 1.0)) * (maximum - minimum);
                if (data.numSamples <= 0) {
                    parameter_values_[id] = value;
                    continue;
                }
                if (sampleOffset < 0 || sampleOffset >= data.numSamples) continue;

                ember::ext_audio::ParameterChange change;
                change.param_id = static_cast<int64_t>(id);
                change.sample_offset = sampleOffset;
                change.value = value;
                std::size_t insert = changeCount;
                while (insert > 0 &&
                       parameter_changes_[insert - 1].sample_offset > change.sample_offset) {
                    parameter_changes_[insert] = parameter_changes_[insert - 1];
                    --insert;
                }
                parameter_changes_[insert] = change;
                ++changeCount;
            }
        }
    }

    std::size_t eventCount = 0;
    if (data.inputEvents) {
        const int32 count = data.inputEvents->getEventCount();
        for (int32 index = 0; index < count && eventCount < input_events_.size(); ++index) {
            Event source {};
            if (data.inputEvents->getEvent(index, source) != kResultTrue ||
                source.sampleOffset < 0 || source.sampleOffset >= data.numSamples)
                continue;
            ember::ext_audio::AudioEvent event;
            event.sample_offset = source.sampleOffset;
            switch (source.type) {
                case Event::kNoteOnEvent:
                    event.type = ember::ext_audio::kNoteOn;
                    event.channel = source.noteOn.channel;
                    event.note = source.noteOn.pitch;
                    event.velocity = static_cast<int64_t>(std::clamp(
                        source.noteOn.velocity, 0.0f, 1.0f) * 127.0f + 0.5f);
                    break;
                case Event::kNoteOffEvent:
                    event.type = ember::ext_audio::kNoteOff;
                    event.channel = source.noteOff.channel;
                    event.note = source.noteOff.pitch;
                    event.velocity = static_cast<int64_t>(std::clamp(
                        source.noteOff.velocity, 0.0f, 1.0f) * 127.0f + 0.5f);
                    break;
                case Event::kNoteExpressionValueEvent:
                    event.type = ember::ext_audio::kNoteExpression;
                    event.channel = 0;
                    event.note = source.noteExpressionValue.noteId;
                    event.velocity = static_cast<int64_t>(std::clamp(
                        source.noteExpressionValue.value, 0.0, 1.0) * 127.0 + 0.5);
                    break;
                case Event::kLegacyMIDICCOutEvent:
                    event.type = ember::ext_audio::kController;
                    event.channel = source.midiCCOut.channel;
                    event.note = source.midiCCOut.controlNumber;
                    event.velocity = source.midiCCOut.value;
                    break;
                default:
                    continue;
            }
            input_events_[eventCount++] = event;
        }
    }

    if (data.numSamples <= 0) return kResultOk;

    // Atomic hot-reload swap at block boundary (zero allocations, wait-free).
    maybeSwapPendingPlan();

    ProcessPlan* current = active_plan_.load(std::memory_order_acquire);
    const bool sample64 = data.symbolicSampleSize == kSample64;
    const bool sample32 = data.symbolicSampleSize == kSample32;
    const int32 maxAllowedInputs = has_sidechain_bus_ ? 2 : 1;
    if (!active_ || !current || (!sample32 && !sample64) ||
        (sample64 && !current->supportsF64()) ||
        data.numOutputs != 1 || !data.outputs || data.outputs[0].numChannels != 2 ||
        (data.numInputs < 0 || data.numInputs > maxAllowedInputs) ||
        (data.numInputs >= 1 && (!data.inputs || data.inputs[0].numChannels != 2))) {
        bypass(data);
        return kResultOk;
    }

    void** outputBuffers = sample64
        ? reinterpret_cast<void**>(data.outputs[0].channelBuffers64)
        : reinterpret_cast<void**>(data.outputs[0].channelBuffers32);
    void** inputBuffers = nullptr;
    if (data.numInputs >= 1) {
        inputBuffers = sample64
            ? reinterpret_cast<void**>(data.inputs[0].channelBuffers64)
            : reinterpret_cast<void**>(data.inputs[0].channelBuffers32);
    }
    if (!outputBuffers) {
        bypass(data);
        return kResultOk;
    }
    for (int32 channel = 0; channel < data.outputs[0].numChannels; ++channel) {
        if (!outputBuffers[channel] || (inputBuffers && !inputBuffers[channel])) {
            bypass(data);
            return kResultOk;
        }
    }

    void** sidechainBuffers = nullptr;
    int32 sidechainChannels = 0;
    if (has_sidechain_bus_ && sidechain_bus_active_.load(std::memory_order_acquire) &&
        data.numInputs >= 2 && data.inputs && data.inputs[1].numChannels > 0) {
        void** scPtrs = sample64
            ? reinterpret_cast<void**>(data.inputs[1].channelBuffers64)
            : reinterpret_cast<void**>(data.inputs[1].channelBuffers32);
        const int32 scCh = std::min<int32>(data.inputs[1].numChannels, 2);
        bool scValid = scPtrs != nullptr;
        for (int32 ch = 0; scValid && ch < scCh; ++ch) {
            if (!scPtrs[ch]) scValid = false;
        }
        if (scValid) {
            sidechainBuffers = scPtrs;
            sidechainChannels = scCh;
        }
    }

    const bool blockStartsSilent = gain_profile_ && parameter_values_[0] == 0.0f;
    bool blockRemainsSilent = blockStartsSilent;
    for (std::size_t index = 0; index < changeCount; ++index) {
        if (parameter_changes_[index].param_id == kGainParamId)
            blockRemainsSilent = blockRemainsSilent && parameter_changes_[index].value == 0.0f;
    }

    ember::ext_audio::AudioContext context;
    context.sample_rate = static_cast<int64_t>(processSetup.sampleRate);
    context.block_size = data.numSamples;
    context.num_input_channels = data.numInputs >= 1 ? data.inputs[0].numChannels : 0;
    context.num_output_channels = data.outputs[0].numChannels;
    context.input_buffer_ptr = reinterpret_cast<int64_t>(inputBuffers);
    context.output_buffer_ptr = reinterpret_cast<int64_t>(outputBuffers);
    context.num_sidechain_channels = sidechainChannels;
    context.sidechain_buffer_ptr = reinterpret_cast<int64_t>(sidechainBuffers);
    context.sample_precision = sample64 ? 64 : 32;
    if (data.processContext) {
        context.transport_playing =
            (data.processContext->state & ProcessContext::kPlaying) != 0 ? 1 : 0;
        if ((data.processContext->state & ProcessContext::kTempoValid) != 0)
            context.transport_bpm = data.processContext->tempo;
        if ((data.processContext->state & ProcessContext::kProjectTimeMusicValid) != 0)
            context.transport_ppq = data.processContext->projectTimeMusic;
    }
    context.parameter_count = static_cast<int64_t>(plugin_parameter_count_);
    context.parameter_values_ptr = reinterpret_cast<int64_t>(parameter_values_.data());
    context.parameter_change_count = static_cast<int64_t>(changeCount);
    context.parameter_changes_ptr = reinterpret_cast<int64_t>(parameter_changes_.data());
    context.event_count = static_cast<int64_t>(eventCount);
    context.events_ptr = reinterpret_cast<int64_t>(input_events_.data());
    context.output_event_capacity = static_cast<int64_t>(output_events_.size());
    context.output_events_ptr = reinterpret_cast<int64_t>(output_events_.data());

    // Multi-block f32 and f64 crossfade render of outgoing plan into preallocated scratch.
    std::size_t fadeThisBlock = 0;
    if (crossfade_old_plan_ && crossfade_pos_ < crossfade_len_) {
        const std::size_t remaining = crossfade_len_ - crossfade_pos_;
        const std::size_t maxRender = std::min<std::size_t>(
            {remaining, static_cast<std::size_t>(data.numSamples), crossfade_max_frames_});
        const bool oldSupports = !sample64 || crossfade_old_plan_->supportsF64();
        const bool hasScratch = sample64
            ? (crossfade_channels_f64_[0] != nullptr)
            : (crossfade_channels_f32_[0] != nullptr);
        if (maxRender > 0 && oldSupports && hasScratch) {
            ember::ext_audio::AudioContext oldCtx = context;
            oldCtx.block_size = static_cast<int64_t>(maxRender);
            oldCtx.output_buffer_ptr = sample64
                ? reinterpret_cast<int64_t>(crossfade_channels_f64_.data())
                : reinterpret_cast<int64_t>(crossfade_channels_f32_.data());
            oldCtx.output_event_capacity = 0;
            oldCtx.output_events_ptr = 0;
            const bool oldOk = sample64
                ? crossfade_old_plan_->processF64(oldCtx, static_cast<int64_t>(maxRender),
                                                  parameter_values_.data(), plugin_parameter_count_)
                : crossfade_old_plan_->processF32(oldCtx, static_cast<int64_t>(maxRender),
                                                  parameter_values_.data(), plugin_parameter_count_);
            if (oldOk) {
                fadeThisBlock = maxRender;
                if (sample64) {
                    sanitizeBufferF64(crossfade_channels_f64_[0], static_cast<int32>(fadeThisBlock));
                    sanitizeBufferF64(crossfade_channels_f64_[1], static_cast<int32>(fadeThisBlock));
                } else {
                    sanitizeBufferF32(crossfade_channels_f32_[0], static_cast<int32>(fadeThisBlock));
                    sanitizeBufferF32(crossfade_channels_f32_[1], static_cast<int32>(fadeThisBlock));
                }
            } else {
                // Outgoing plan trapped: finish crossfade immediately and retire it.
                ProcessPlan* doneOld = crossfade_old_plan_;
                crossfade_old_plan_ = nullptr;
                crossfade_pos_ = crossfade_len_;
                crossfade_pinned_plan_.store(nullptr, std::memory_order_release);
                retireFromAudioThread(doneOld);
            }
        } else {
            ProcessPlan* doneOld = crossfade_old_plan_;
            crossfade_old_plan_ = nullptr;
            crossfade_pos_ = crossfade_len_;
            crossfade_pinned_plan_.store(nullptr, std::memory_order_release);
            retireFromAudioThread(doneOld);
        }
    }

    const bool activeOk = sample64
        ? current->processF64(context, data.numSamples,
                              parameter_values_.data(), plugin_parameter_count_)
        : current->processF32(context, data.numSamples,
                              parameter_values_.data(), plugin_parameter_count_);
    if (!activeOk) {
        bypass(data);
        return kResultOk;
    }

    // Sanitize active output (NaN/Inf -> 0.0, runaway gain clamped to [-16, +16]).
    if (sample64) {
        for (int32 ch = 0; ch < data.outputs[0].numChannels; ++ch) {
            sanitizeBufferF64(data.outputs[0].channelBuffers64[ch], data.numSamples);
        }
    } else {
        for (int32 ch = 0; ch < data.outputs[0].numChannels; ++ch) {
            sanitizeBufferF32(data.outputs[0].channelBuffers32[ch], data.numSamples);
        }
    }

    // Apply multi-block linear crossfade blend across f32 or f64 samples.
    if (fadeThisBlock > 0 && crossfade_old_plan_) {
        if (sample64) {
            for (std::size_t frame = 0; frame < fadeThisBlock; ++frame) {
                const double newWeight = static_cast<double>(crossfade_pos_ + frame + 1) /
                                         static_cast<double>(crossfade_len_);
                const double oldWeight = 1.0 - newWeight;
                for (std::size_t ch = 0; ch < 2; ++ch) {
                    double* out = data.outputs[0].channelBuffers64[ch];
                    out[frame] = crossfade_channels_f64_[ch][frame] * oldWeight +
                                 out[frame] * newWeight;
                }
            }
        } else {
            for (std::size_t frame = 0; frame < fadeThisBlock; ++frame) {
                const float newWeight = static_cast<float>(crossfade_pos_ + frame + 1) /
                                        static_cast<float>(crossfade_len_);
                const float oldWeight = 1.0f - newWeight;
                for (std::size_t ch = 0; ch < 2; ++ch) {
                    float* out = data.outputs[0].channelBuffers32[ch];
                    out[frame] = crossfade_channels_f32_[ch][frame] * oldWeight +
                                 out[frame] * newWeight;
                }
            }
        }
        crossfade_pos_ += fadeThisBlock;
        if (crossfade_pos_ >= crossfade_len_) {
            ProcessPlan* doneOld = crossfade_old_plan_;
            crossfade_old_plan_ = nullptr;
            crossfade_pinned_plan_.store(nullptr, std::memory_order_release);
            retireFromAudioThread(doneOld);
        }
    }

    if (changeCount > 0) {
        for (std::size_t index = 0; index < changeCount; ++index) {
            const auto id = parameter_changes_[index].param_id;
            if (id >= 0 && static_cast<std::size_t>(id) < parameter_values_.size())
                parameter_values_[static_cast<std::size_t>(id)] = parameter_changes_[index].value;
        }
    }

    if (data.outputEvents) {
        for (int64_t index = 0; index < context.output_event_count; ++index) {
            const auto& source = output_events_[static_cast<std::size_t>(index)];
            Event event {};
            event.busIndex = 0;
            event.sampleOffset = static_cast<int32>(source.sample_offset);
            switch (source.type) {
                case ember::ext_audio::kNoteOn:
                    event.type = Event::kNoteOnEvent;
                    event.noteOn.channel = static_cast<int16>(source.channel);
                    event.noteOn.pitch = static_cast<int16>(source.note);
                    event.noteOn.velocity = static_cast<float>(source.velocity) / 127.0f;
                    event.noteOn.noteId = -1;
                    break;
                case ember::ext_audio::kNoteOff:
                    event.type = Event::kNoteOffEvent;
                    event.noteOff.channel = static_cast<int16>(source.channel);
                    event.noteOff.pitch = static_cast<int16>(source.note);
                    event.noteOff.velocity = static_cast<float>(source.velocity) / 127.0f;
                    event.noteOff.noteId = -1;
                    break;
                case ember::ext_audio::kNoteExpression:
                    event.type = Event::kNoteExpressionValueEvent;
                    event.noteExpressionValue.noteId = static_cast<int32>(source.note);
                    event.noteExpressionValue.value = static_cast<double>(source.velocity) / 127.0;
                    break;
                case ember::ext_audio::kController:
                    event.type = Event::kLegacyMIDICCOutEvent;
                    event.midiCCOut.channel = static_cast<int8>(source.channel);
                    event.midiCCOut.controlNumber = static_cast<uint8>(source.note);
                    event.midiCCOut.value = static_cast<int8>(source.velocity);
                    break;
                default:
                    continue;
            }
            data.outputEvents->addEvent(event);
        }
    }

    const uint64 channelMask = data.outputs[0].numChannels >= 64
        ? ~uint64 {0}
        : ((uint64 {1} << data.outputs[0].numChannels) - 1);
    const bool silentInput = data.numInputs == 0 ||
        (data.inputs[0].silenceFlags & channelMask) == channelMask;
    data.outputs[0].silenceFlags = (silentInput || blockRemainsSilent) ? channelMask : 0u;
    return kResultOk;
}

tresult PLUGIN_API EmberProcessor::setState(IBStream* state) {
    if (!state) return kInvalidArgument;
    IBStreamer stream(state, kLittleEndian);
    uint32 magic = 0;
    int32 version = 0;
    if (!stream.readInt32u(magic) || magic != kStateMagic || !stream.readInt32(version))
        return kResultFalse;

    // Pin active plan on UI thread while restoring state.
    ui_state_busy_.store(true, std::memory_order_seq_cst);
    ProcessPlan* current = active_plan_.load(std::memory_order_acquire);
    ui_active_plan_.store(current, std::memory_order_seq_cst);
    struct UiUnpin {
        std::atomic<ProcessPlan*>& p;
        std::atomic<bool>& b;
        ~UiUnpin() {
            p.store(nullptr, std::memory_order_release);
            b.store(false, std::memory_order_release);
        }
    } unpin {ui_active_plan_, ui_state_busy_};

    if (version == kStateVersionV1) {
        float saved = 1.0f;
        int64 scriptSize = 0;
        if (!stream.readFloat(saved) || !stream.readInt64(scriptSize) ||
            scriptSize < 0 || scriptSize > static_cast<int64>(kMaxScriptStateBytes))
            return kResultFalse;
        std::vector<uint8_t> scriptState(static_cast<std::size_t>(scriptSize));
        if (scriptSize > 0 && stream.readRaw(scriptState.data(), scriptSize) != scriptSize)
            return kResultFalse;

        parameter_values_[0] = std::clamp(saved, parameter_minimums_[0], parameter_maximums_[0]);
        const float span = parameter_maximums_[0] - parameter_minimums_[0];
        setParamNormalized(kGainParamId, span > 0.0f
            ? (parameter_values_[0] - parameter_minimums_[0]) / span : 0.0f);
        if (current && !current->nodes.empty() && current->nodes[0].module &&
            current->nodes[0].module->load_state) {
            if (!current->nodes[0].module->callLoadState(
                    current->nodes[0].module->state_context,
                    reinterpret_cast<int64_t>(scriptState.data()), scriptSize))
                return kResultFalse;
        }
        return kResultOk;
    }

    if (version != kStateVersionV2 && version != kStateVersion) return kResultFalse;

    if (version == kStateVersion) {
        int32 savedPreset = -1;
        if (!stream.readInt32(savedPreset)) return kResultFalse;
        active_preset_index_ = (savedPreset >= 0 &&
                                static_cast<std::size_t>(savedPreset) < presets_.size())
                               ? static_cast<int>(savedPreset) : -1;
    }

    uint32 paramCount = 0;
    if (!stream.readInt32u(paramCount) || paramCount > kMaxPipelineParams)
        return kResultFalse;
    for (uint32 i = 0; i < paramCount; ++i) {
        float val = 0.0f;
        if (!stream.readFloat(val)) return kResultFalse;
        if (i < plugin_parameter_count_) {
            parameter_values_[i] = std::clamp(val, parameter_minimums_[i], parameter_maximums_[i]);
            const float span = parameter_maximums_[i] - parameter_minimums_[i];
            setParamNormalized(static_cast<ParamID>(i), span > 0.0f
                ? (parameter_values_[i] - parameter_minimums_[i]) / span : 0.0f);
        }
    }

    uint32 nodeCount = 0;
    if (!stream.readInt32u(nodeCount) || nodeCount > kMaxPipelineNodes)
        return kResultFalse;
    for (uint32 ni = 0; ni < nodeCount; ++ni) {
        uint32 nameLen = 0;
        if (!stream.readInt32u(nameLen) || nameLen > 256) return kResultFalse;
        std::string nodeName(nameLen, '\0');
        if (nameLen > 0 && stream.readRaw(nodeName.data(), nameLen) != static_cast<int64>(nameLen))
            return kResultFalse;
        int64 blobSize = 0;
        if (!stream.readInt64(blobSize) || blobSize < 0 ||
            blobSize > static_cast<int64>(kMaxScriptStateBytes))
            return kResultFalse;
        std::vector<uint8_t> blob(static_cast<std::size_t>(blobSize));
        if (blobSize > 0 && stream.readRaw(blob.data(), blobSize) != blobSize)
            return kResultFalse;

        if (current) {
            PipelineNodePlan* target = current->findNodeByName(nodeName);
            if (!target && ni < current->nodes.size()) target = &current->nodes[ni];
            if (target && target->module && target->module->load_state && blobSize > 0) {
                if (!target->module->callLoadState(
                        target->module->state_context,
                        reinterpret_cast<int64_t>(blob.data()), blobSize))
                    return kResultFalse;
            }
        }
    }
    return kResultOk;
}

tresult PLUGIN_API EmberProcessor::getState(IBStream* state) {
    if (!state) return kInvalidArgument;

    ui_state_busy_.store(true, std::memory_order_seq_cst);
    ProcessPlan* current = active_plan_.load(std::memory_order_acquire);
    ui_active_plan_.store(current, std::memory_order_seq_cst);
    struct UiUnpin {
        std::atomic<ProcessPlan*>& p;
        std::atomic<bool>& b;
        ~UiUnpin() {
            p.store(nullptr, std::memory_order_release);
            b.store(false, std::memory_order_release);
        }
    } unpin {ui_active_plan_, ui_state_busy_};

    IBStreamer stream(state, kLittleEndian);
    const uint32 paramCount = static_cast<uint32>(plugin_parameter_count_);
    if (!stream.writeInt32u(kStateMagic) || !stream.writeInt32(kStateVersion) ||
        !stream.writeInt32(static_cast<int32>(active_preset_index_)) ||
        !stream.writeInt32u(paramCount))
        return kResultFalse;
    for (uint32 i = 0; i < paramCount; ++i) {
        if (!stream.writeFloat(parameter_values_[i])) return kResultFalse;
    }

    const uint32 nodeCount = current ? static_cast<uint32>(current->nodes.size()) : 0u;
    if (!stream.writeInt32u(nodeCount)) return kResultFalse;

    ember::ext_audio::ScopedStateScratch scopedScratch(
        ui_state_scratch_.data(), ui_state_scratch_.size());

    for (uint32 ni = 0; ni < nodeCount; ++ni) {
        auto& node = current->nodes[ni];
        const uint32 nameLen = static_cast<uint32>(node.name.size());
        if (!stream.writeInt32u(nameLen)) return kResultFalse;
        if (nameLen > 0 && stream.writeRaw(node.name.data(), nameLen) != static_cast<int64>(nameLen))
            return kResultFalse;

        const uint8_t* blobPtr = nullptr;
        int64 blobSize = 0;
        if (node.module && node.module->save_state) {
            int64_t descAddr = 0;
            if (!node.module->callSaveState(node.module->state_context, descAddr))
                return kResultFalse;
            const auto* desc = reinterpret_cast<const ember::ext_audio::StateBufferDescriptor*>(descAddr);
            if (desc && desc->data && desc->size > 0 &&
                desc->size <= static_cast<int64_t>(kMaxScriptStateBytes)) {
                blobPtr = reinterpret_cast<const uint8_t*>(desc->data);
                blobSize = desc->size;
            }
        }
        if (!stream.writeInt64(blobSize)) return kResultFalse;
        if (blobSize > 0 && stream.writeRaw(blobPtr, blobSize) != blobSize)
            return kResultFalse;
    }
    return kResultOk;
}

} // namespace EmberVst3
