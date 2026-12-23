// audio_pipeline.hpp — Typed AudioPipeline + Immutable ProcessPlan for Ember VST3.
//
// Compiles either a single @realtime Ember DSP script or a multi-node
// .audiopipe DAG (e.g. gain -> filter -> delay) into one immutable ProcessPlan
// with flat topological execution order and preallocated block buffers.
// All parsing, compilation, and buffer allocation occur strictly on the
// control/background thread; ProcessPlan::processF32/F64 perform zero
// allocations and acquire zero locks on the audio thread.
#pragma once

#include "codegen.hpp"
#include "context.hpp"
#include "dispatch_table.hpp"
#include "ext_audio.hpp"
#include "globals.hpp"
#include "jit_memory.hpp"
#include "parser.hpp"
#include "sema.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace EmberVst3 {

// How the wrapper's JIT compiles a script. The defaults are what the plugin ships with; filter_bench sets them from
// `--opts` to measure each speed-up alone. "none" is the compiler as it was before the audio-path work (no IR passes, no
// register allocation, no audio-specific code generation).
struct AudioJitOptions {
    std::string passes;                 // IR pass recipe ("" = none); needs the pass manager, register allocation is separate
    bool regalloc {false};              // CodeGenCtx::enable_regalloc
    bool inline_static {false};         // the `inline` pass may inline any module function (one compile = one module)
    ember::CodeGenCtx::AudioCodegen codegen;   // CodeGenCtx::audio: samples, forward, operands, cmpbr, index, layout, framesp
    std::string dump_ir_dir;            // debugging: write the ThinIR of every function (after the passes) to <dir>/<fn>.ir
};
// The process-wide options used by EmberModule::compileSource. Set before compiling; not thread-safe to change while compiling.
AudioJitOptions& audio_jit_options();
// "none" | "default" | a comma list of: passes, regalloc, inline, samples, forward, operands, cmpbr, index, layout, framesp (and p:<pass>). Returns false and fills `err` on a bad word.
bool parse_audio_jit_options(const std::string& spec, AudioJitOptions& out, std::string& err);

inline constexpr std::size_t kMaxPipelineNodes = 16;
inline constexpr std::size_t kMaxPipelineEdges = 32;
inline constexpr std::size_t kMaxPipelineChannels = 8;
inline constexpr std::size_t kMaxPipelineParams = 64;
inline constexpr std::size_t kMaxLocalParamChanges = 1024;
inline constexpr std::size_t kMaxScriptStateBytes = 2 * 1024 * 1024;

using ProcessFn = void (*)(std::int64_t, std::int64_t);
using SaveStateFn = std::int64_t (*)();
using LoadStateFn = void (*)(std::int64_t, std::int64_t);
using ReportSamplesFn = std::int64_t (*)();

struct ParamSpec {
    std::uint32_t id {0};
    std::string title;
    std::string units;
    float min_value {0.0f};
    float max_value {1.0f};
    float default_value {0.0f};
    std::size_t node_index {0};
    std::uint32_t local_param_id {0};
};

struct PresetSpec {
    std::string name;
    std::vector<float> param_values;
};

struct PluginMeta {
    std::string name {"Ember DSP"};
    std::string vendor {"Ember"};
    std::string version {"1.0.0"};
    std::string category {"Fx"};
    bool has_sidechain {false};
};

// One compiled, immutable Ember JIT DSP module with per-thread execution
// contexts and trap-guarded entry points.
class EmberModule {
public:
    EmberModule() = default;
    ~EmberModule();

    EmberModule(const EmberModule&) = delete;
    EmberModule& operator=(const EmberModule&) = delete;

    bool compileFile(const std::string& path, std::string& error);
    bool compileSource(const std::string& source, const std::string& path, std::string& error);

    bool callProcess(ProcessFn fn, std::int64_t audioCtx, std::int64_t frames) noexcept;
    bool callSaveState(ember::context_t& ctx, std::int64_t& result) noexcept;
    bool callLoadState(ember::context_t& ctx, std::int64_t data, std::int64_t size) noexcept;
    bool callReport(ember::context_t& ctx, ReportSamplesFn fn, std::int64_t& result) noexcept;

    // Set before compiling a script that somebody else may have written. The JIT then keeps the sample natives as calls, because only
    // the calls honour ext_audio::ScopedContextGuard; the inline code reads through whatever pointer the script hands it.
    bool untrusted {false};

    ember::Program program;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, ember::NativeSig> natives;
    ember::StructLayoutTable layouts;
    ember::GlobalsBlock globals;
    std::vector<std::uint8_t> globalStorage;
    std::unordered_map<std::string, std::uint32_t> globalBackingOffsets;
    std::vector<std::uint8_t> fnAllowlist;
    std::unique_ptr<ember::DispatchTable> dispatch;
    std::vector<ember::CompiledFn> functions;

    // Dedicated per-thread contexts so UI/control/audio threads never race.
    ember::context_t process_context;
    ember::context_t audio_context;
    ember::context_t state_context;
    ember::context_t report_context;

    ProcessFn process_f32 {nullptr};
    ProcessFn process_f64 {nullptr};
    SaveStateFn save_state {nullptr};
    LoadStateFn load_state {nullptr};
    ReportSamplesFn get_latency {nullptr};
    ReportSamplesFn get_tail {nullptr};

    PluginMeta meta;
    std::vector<ParamSpec> declared_params;
    std::vector<PresetSpec> declared_presets;

private:
    bool guardedCall(ember::context_t& ctx, void* entry, int argCount,
                     std::int64_t first, std::int64_t second,
                     std::int64_t* result) noexcept;
};

struct PipelineNodePlan {
    std::string name;
    std::string script_path;
    std::unique_ptr<EmberModule> module;
    int input_buffer_index {-1};   // -1 = plugin input
    int output_buffer_index {-1};  // -1 = plugin output
    std::size_t param_offset {0};
    std::size_t param_count {0};
    std::array<ember::ext_audio::ParameterChange, kMaxLocalParamChanges> local_changes {};
};

// Immutable compiled execution plan (1-node single script or N-node DAG).
// Published atomically to the audio thread; retired plans are destroyed strictly
// on the background/control thread after the audio epoch advances past retired_epoch.
class ProcessPlan {
public:
    static std::unique_ptr<ProcessPlan> compileSingleScript(
        const std::string& source, const std::string& path,
        std::size_t maxBlockSize, std::size_t maxChannels, std::string& error);

    static std::unique_ptr<ProcessPlan> compilePipeline(
        const std::string& pipeSource, const std::string& pipePath,
        std::size_t maxBlockSize, std::size_t maxChannels, std::string& error);

    static std::unique_ptr<ProcessPlan> compileFromPath(
        const std::string& path, const std::string& source,
        std::size_t maxBlockSize, std::size_t maxChannels, std::string& error);

    static bool isPipelinePath(const std::string& path);

    bool processF32(const ember::ext_audio::AudioContext& hostCtx,
                    std::int64_t frames,
                    const float* paramValues, std::size_t paramCount) noexcept;

    bool processF64(const ember::ext_audio::AudioContext& hostCtx,
                    std::int64_t frames,
                    const float* paramValues, std::size_t paramCount) noexcept;

    bool supportsF64() const noexcept;
    std::uint32_t computeLatencySamples(bool onAudioThread) noexcept;
    std::uint32_t computeTailSamples(bool onAudioThread) noexcept;

    // Migrate script state from `oldPlan` to this plan on the audio thread
    // using `scratch` (allocation-free). Returns false if any load_state traps.
    bool migrateStateFrom(ProcessPlan& oldPlan, void* scratch, std::size_t scratchCap) noexcept;

    const PipelineNodePlan* findNodeByName(const std::string& name) const noexcept;
    PipelineNodePlan* findNodeByName(const std::string& name) noexcept;

    PluginMeta meta;
    bool is_pipeline {false};
    std::vector<PipelineNodePlan> nodes;
    std::vector<ParamSpec> params;
    std::vector<PresetSpec> presets;
    std::size_t max_block_size {8192};
    std::size_t max_channels {2};
    std::vector<std::string> watched_files;

    // Epoch stamped when retired from audio thread.
    std::uint64_t retired_epoch {0};

private:
    bool allocateIntermediateBuffers(std::size_t bufferCount,
                                     std::size_t maxBlock, std::size_t maxChannels);

    std::size_t num_buffers_ {0};
    std::vector<float> storage_f32_;
    std::vector<double> storage_f64_;
    std::vector<float*> ptrs_f32_;
    std::vector<double*> ptrs_f64_;
};

std::string readTextFile(const std::string& path);

} // namespace EmberVst3
