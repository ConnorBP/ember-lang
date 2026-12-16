#pragma once

// Combined VST3 component/processor/controller delegating DSP to an immutable
// Ember ProcessPlan (single script or multi-node AudioPipeline) with lock-free
// epoch-based background hot reload, multi-block f32/f64 crossfade, state
// migration, and audio-thread safety guards.
#include "vst3_abi.hpp"
#include "audio_pipeline.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace EmberVst3 {

inline constexpr Steinberg::Vst::ParamID kGainParamId = 0;
inline constexpr Steinberg::Vst::ParamID kParameter1Id = 1;
inline constexpr Steinberg::Vst::ParamID kParameter2Id = 2;
extern const Steinberg::FUID kProcessorUID;

// Wait-free SPSC ring used by the audio thread to hand retired ProcessPlans to
// the background watcher thread for safe deferred reclamation.
template <std::size_t Capacity>
class RetiredPlanRing {
public:
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of two");

    bool push(ProcessPlan* plan) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1) & (Capacity - 1);
        if (next == tail_.load(std::memory_order_acquire)) return false;
        slots_[head] = plan;
        head_.store(next, std::memory_order_release);
        return true;
    }

    ProcessPlan* pop() noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) return nullptr;
        ProcessPlan* plan = slots_[tail];
        tail_.store((tail + 1) & (Capacity - 1), std::memory_order_release);
        return plan;
    }

private:
    std::array<ProcessPlan*, Capacity> slots_ {};
    std::atomic<std::size_t> head_ {0};
    std::atomic<std::size_t> tail_ {0};
};

class EmberProcessor final : public Steinberg::Vst::SingleComponentEffect {
public:
    EmberProcessor();
    ~EmberProcessor() override;

    static Steinberg::FUnknown* createInstance(void*);

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API terminate() override;
    Steinberg::tresult PLUGIN_API activateBus(
        Steinberg::Vst::MediaType type, Steinberg::Vst::BusDirection dir,
        Steinberg::int32 index, Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API setProcessing(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& setup) override;
    Steinberg::tresult PLUGIN_API setBusArrangements(
        Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numInputs,
        Steinberg::Vst::SpeakerArrangement* outputs, Steinberg::int32 numOutputs) override;
    Steinberg::tresult PLUGIN_API canProcessSampleSize(Steinberg::int32 sampleSize) override;
    Steinberg::uint32 PLUGIN_API getLatencySamples() override;
    Steinberg::uint32 PLUGIN_API getTailSamples() override;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) override;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;

    // Diagnostics & deterministic test hooks (safe to call from control/test threads).
    void triggerWatchNow() noexcept;
    std::uint64_t reloadSuccessCount() const noexcept {
        return reload_success_count_.load(std::memory_order_acquire);
    }
    std::uint64_t reloadFailureCount() const noexcept {
        return reload_failure_count_.load(std::memory_order_acquire);
    }
    std::uint64_t reloadSwapCount() const noexcept {
        return reload_swap_count_.load(std::memory_order_acquire);
    }
    std::uint64_t retiredDestroyedCount() const noexcept {
        return retired_destroyed_count_.load(std::memory_order_acquire);
    }
    bool isCrossfadeActive() const noexcept {
        return crossfade_pinned_plan_.load(std::memory_order_acquire) != nullptr;
    }

    // Factory preset management (control/UI thread).
    std::size_t presetCount() const noexcept { return presets_.size(); }
    std::string presetName(std::size_t index) const {
        return index < presets_.size() ? presets_[index].name : std::string();
    }
    int activePresetIndex() const noexcept { return active_preset_index_; }
    bool applyPreset(std::size_t index);

private:
    bool loadInitialPlan();
    void configureParametersFromPlan(const ProcessPlan& plan);
    void startHotReload();
    void stopHotReload() noexcept;
    void watchScript();
    std::string snapshotWatchedFiles(const std::vector<std::string>& files) const;
    void retireFromAudioThread(ProcessPlan* plan) noexcept;
    void maybeSwapPendingPlan() noexcept;
    void reclaimRetiredPlans(bool forceAll);
    void refreshLatencyAndTail() noexcept;
    void bypass(Steinberg::Vst::ProcessData& data) const noexcept;
    void allocateCrossfadeScratch(std::size_t maxFrames);

    static constexpr std::size_t kMaxParameterChanges = 4096;
    static constexpr std::size_t kMaxEvents = 4096;
    static constexpr std::size_t kStateScratchBytes = 1024 * 1024;

    // Lock-free atomic plan publication and epoch-based reclamation.
    std::atomic<ProcessPlan*> active_plan_ {nullptr};
    std::atomic<ProcessPlan*> pending_plan_ {nullptr};
    std::atomic<ProcessPlan*> crossfade_pinned_plan_ {nullptr};
    std::atomic<ProcessPlan*> ui_active_plan_ {nullptr};
    std::atomic<bool> ui_state_busy_ {false};
    std::atomic<std::uint64_t> global_epoch_ {1};
    std::atomic<std::uint64_t> audio_pinned_epoch_ {0};

    RetiredPlanRing<256> retired_ring_;
    std::vector<ProcessPlan*> graveyard_; // owned strictly by watcher / terminate()

    // Audio-thread-exclusive multi-block crossfade state.
    ProcessPlan* crossfade_old_plan_ {nullptr};
    std::size_t crossfade_pos_ {0};
    std::size_t crossfade_len_ {0};
    std::size_t crossfade_samples_ {64};
    std::size_t crossfade_max_frames_ {0};
    std::vector<float> crossfade_storage_f32_;
    std::vector<double> crossfade_storage_f64_;
    std::array<float*, 2> crossfade_channels_f32_ {{nullptr, nullptr}};
    std::array<double*, 2> crossfade_channels_f64_ {{nullptr, nullptr}};

    // Preallocated scratch buffers for zero-alloc save_state() migration.
    std::vector<std::uint8_t> audio_state_scratch_;
    std::vector<std::uint8_t> ui_state_scratch_;

    // Background watcher thread state.
    std::thread watcher_;
    std::atomic<bool> stop_watcher_ {false};
    std::atomic<std::uint64_t> watch_poke_ {0};
    std::mutex watcher_mutex_;
    std::condition_variable watcher_cv_;
    std::string script_path_;
    std::vector<std::string> watched_files_;
    std::string watched_snapshot_;
    std::size_t watch_interval_ms_ {50};
    std::size_t max_block_size_ {8192};

    std::atomic<std::uint64_t> reload_success_count_ {0};
    std::atomic<std::uint64_t> reload_failure_count_ {0};
    std::atomic<std::uint64_t> reload_swap_count_ {0};
    std::atomic<std::uint64_t> retired_destroyed_count_ {0};

    // Preallocated parameter & event queues (zero allocation in process()).
    std::array<float, kMaxPipelineParams> parameter_values_ {};
    std::array<float, kMaxPipelineParams> parameter_minimums_ {};
    std::array<float, kMaxPipelineParams> parameter_maximums_ {};
    std::size_t plugin_parameter_count_ {1};
    bool gain_profile_ {true};
    std::array<ember::ext_audio::ParameterChange, kMaxParameterChanges> parameter_changes_ {};
    std::array<ember::ext_audio::AudioEvent, kMaxEvents> input_events_ {};
    std::array<ember::ext_audio::AudioEvent, kMaxEvents> output_events_ {};
    std::atomic<Steinberg::uint32> latency_samples_ {0};
    std::atomic<Steinberg::uint32> tail_samples_ {0};
    bool has_sidechain_bus_ {false};
    std::atomic<bool> sidechain_bus_active_ {false};
    std::vector<PresetSpec> presets_;
    int active_preset_index_ {-1};
    bool active_ {false};
};

} // namespace EmberVst3
