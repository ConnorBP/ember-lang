#include "vst3_ember_processor.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstevents.h"
#include "pluginterfaces/vst/ivstnoteexpression.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/vst/vstparameters.h"

#include "codegen.hpp"
#include "context.hpp"
#include "dispatch_table.hpp"
#include "engine.hpp"
#include "binding_builder.hpp"
#include "globals.hpp"
#include "ext_audio.hpp"
#include "ext_math.hpp"
#include "jit_memory.hpp"
#include "lexer.hpp"
#include "lifecycle.hpp"   // host_signature_ok (K5), assign_script_slots, globals layout (K6)
#include "parser.hpp"
#include "safety.hpp"     // set_memory_limit_kb (F101)
#include "sema.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace EmberVst3 {

using namespace Steinberg;
using namespace Steinberg::Vst;

const FUID kProcessorUID(0xE34B51D2, 0xA44148B8, 0x93D690AD, 0x036CEBD1);

namespace {

using ProcessFn = void (*)(int64_t, int64_t);
using SaveStateFn = int64_t (*)();
using LoadStateFn = void (*)(int64_t, int64_t);
using ReportSamplesFn = int64_t (*)();

// save_state() returns a pointer to this two-word descriptor. The bytes remain
// script-owned and only need to stay valid until the wrapper copies them.
struct ScriptStateBuffer {
    int64_t data {0};
    int64_t size {0};
};

constexpr uint32_t kStateMagic = 0x36564245; // "EBV6" little-endian
constexpr int32_t kStateVersion = 1;
constexpr auto kWatchInterval = std::chrono::milliseconds(250);
constexpr std::size_t kDefaultCrossfadeSamples = 64;
constexpr std::size_t kMaxCrossfadeSamples = 4096;

std::string readTextFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    if (file) text << file.rdbuf();
    return text.str();
}

std::string scriptPath() {
    if (const char* configured = std::getenv("EMBER_VST3_SCRIPT")) {
        if (*configured) return configured;
    }
#ifdef EMBER_VST3_DEFAULT_SCRIPT
    return EMBER_VST3_DEFAULT_SCRIPT;
#else
    return "gain_vst.ember";
#endif
}

std::size_t crossfadeSamples() {
    const char* configured = std::getenv("EMBER_VST3_CROSSFADE_SAMPLES");
    if (!configured || !*configured) return kDefaultCrossfadeSamples;
    char* end = nullptr;
    const unsigned long long value = std::strtoull(configured, &end, 10);
    if (end == configured || *end != '\0') return kDefaultCrossfadeSamples;
    return static_cast<std::size_t>(std::min<unsigned long long>(
        value, kMaxCrossfadeSamples));
}

// F91: EMBER_LONGJMP / EMBER_SETJMP (context.hpp) select __builtin_longjmp
// on MinGW. The plain CRT longjmp performs an SEH unwind through the JIT
// frames + asm call thunks, which have no unwind info, so any script trap on
// the audio thread could take down the DAW instead of falling back to bypass.
extern "C" void vst3EmberTrap(ember::context_t* context, int reason,
                                const char*) noexcept {
    if (context) {
        context->last_trap = static_cast<ember::TrapReason>(reason);
        if (context->has_checkpoint)
            EMBER_LONGJMP(context->checkpoint, 1);
    }
    // Never return into JIT code: the trapped operation (out-of-bounds
    // access, division) would execute. Every JIT entry goes through
    // guardedCall, so this is unreachable unless a checkpoint was lost.
    std::abort();
}

// Why compile_func + finalize produced no executable. The legacy compile_func
// wrapper drops the structured failure reason, so on the ERROR path only it is
// recomputed through the checked boundary (compile never allocates exec
// memory; finalize does, so the extra compile leaks nothing).
std::string compileFailReason(const ember::FuncDecl& fn, const ember::CodeGenCtx& context,
                              const ember::CompiledFn& compiled) {
    if (!compiled.bytes.empty()) return "executable allocation failed";
    try {
        ember::CompileResult result = ember::compile_func_checked(fn, context);
        if (!result.reason.empty()) return "compile failed: " + result.reason;
    } catch (const std::exception& e) {
        return std::string("compile failed: ") + e.what();
    }
    return "compile produced no code";
}

enum class ScriptProfile { Gain, Delay, Filter, Oscillator };

ScriptProfile scriptProfile(const std::string& path) {
    std::string name = path;
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (name.find("delay_vst") != std::string::npos) return ScriptProfile::Delay;
    if (name.find("filter_vst") != std::string::npos) return ScriptProfile::Filter;
    if (name.find("oscillator_vst") != std::string::npos ||
        name.find("synth_vst") != std::string::npos)
        return ScriptProfile::Oscillator;
    return ScriptProfile::Gain;
}

} // namespace

// All allocations, parsing, semantic checks and executable-page creation happen
// in initialize(), never on the audio thread. The dispatch table and JIT pages
// remain immutable while the component is active.
class EmberModule {
public:
    ~EmberModule() {
        for (auto& fn : functions) {
            if (fn.exec) ember::free_executable(fn.exec);
        }
    }

    bool compile(const std::string& path, std::string& error) {
        return compileSource(readTextFile(path), path, error);
    }

    bool compileSource(const std::string& source, const std::string& path,
                       std::string& error) {
        if (source.empty()) {
            error = "cannot read or empty script: " + path;
            return false;
        }

        auto lexed = ember::tokenize(source, path.c_str());
        if (!lexed.ok) {
            error = "lex error: " + lexed.error;
            return false;
        }
        auto parsed = ember::parse(std::move(lexed.toks));
        if (!parsed.ok) {
            error = "parse error: " + parsed.error;
            return false;
        }
        program = std::move(parsed.program);

        // F89: qualified slot keys (a namespaced `Ns::process_f32` no longer
        // shares the top-level key), matching ember_cli.
        slots = ember::assign_script_slots(program);
        const auto process32Slot = slots.find("process_f32") != slots.end()
            ? slots.find("process_f32") : slots.find("process");
        if (process32Slot == slots.end()) {
            error = "script does not define process_f32";
            return false;
        }

        ember::ext_audio::register_natives(natives);
        ember::ext_math::register_natives(natives);
        layouts = ember::build_struct_layouts(program);
        program.string_xor_key = 0;
        auto checked = ember::sema(program, natives, slots, ember::PERM_FFI, nullptr, &layouts);
        if (!checked.ok) {
            std::ostringstream message;
            message << "semantic validation failed";
            for (const auto& item : checked.errors)
                message << "\n  " << item.line << ':' << item.col << ": " << item.msg;
            error = message.str();
            return false;
        }

        // K5: every callback is called through a FIXED thunk —
        // process_f32/process_f64/load_state through ember_call_i64_i64
        // (HostThunk::I64I64), save_state/get_latency/get_tail through
        // ember_call_void (HostThunk::Void) — so its declared signature is
        // checked with the shared host_signature_ok (src/lifecycle.hpp; it
        // also refuses compiler-generated lambda/coroutine bodies) PLUS the
        // exact i64/void types this wrapper relies on. Checked AFTER sema, on
        // resolved declarations, like every other host.
        //
        // Callbacks are TOP-LEVEL functions only: the declaration validated
        // here is the same one whose slot the dispatch lookup below uses
        // (validation used to check the first `process_f32` by bare name while
        // dispatch used the last, so a namespaced one bypassed the check).
        auto findFunction = [this](const char* name) -> const ember::FuncDecl* {
            const auto it = std::find_if(program.funcs.begin(), program.funcs.end(),
                [name](const ember::FuncDecl& fn) { return fn.ns.empty() && fn.name == name; });
            return it == program.funcs.end() ? nullptr : &*it;
        };
        auto hasSignature = [](const ember::FuncDecl& fn, ember::HostThunk thunk,
                               std::initializer_list<const ember::Type*> params,
                               const ember::Type& result) {
            if (!ember::host_signature_ok(fn, thunk)) return false;
            if (!fn.ret || fn.params.size() != params.size() || !fn.ret->same(result))
                return false;
            std::size_t index = 0;
            for (const ember::Type* type : params) {
                const auto& declared = fn.params[index++].ty;
                if (!declared || !declared->same(*type)) return false;
            }
            return true;
        };
        const char* process32Name = slots.find("process_f32") != slots.end()
            ? "process_f32" : "process";
        const auto* processFn = findFunction(process32Name);
        if (!processFn || !hasSignature(*processFn, ember::HostThunk::I64I64,
                {&ember::type_i64(), &ember::type_i64()}, ember::type_void())) {
            error = std::string(process32Name) +
                " must have signature fn " + process32Name +
                "(ctx: i64, frames: i64) -> void";
            return false;
        }
        if (const auto* process64Fn = findFunction("process_f64");
            process64Fn && !hasSignature(*process64Fn, ember::HostThunk::I64I64,
                {&ember::type_i64(), &ember::type_i64()}, ember::type_void())) {
            error = "process_f64 must have signature fn process_f64(ctx: i64, frames: i64) -> void";
            return false;
        }
        if (const auto* saveFn = findFunction("save_state");
            saveFn && !hasSignature(*saveFn, ember::HostThunk::Void, {}, ember::type_i64())) {
            error = "save_state must have signature fn save_state() -> i64";
            return false;
        }
        if (const auto* loadFn = findFunction("load_state");
            loadFn && !hasSignature(*loadFn, ember::HostThunk::I64I64,
                {&ember::type_i64(), &ember::type_i64()}, ember::type_void())) {
            error = "load_state must have signature fn load_state(ptr: i64, len: i64) -> void";
            return false;
        }
        for (const char* callback : {"get_latency", "get_tail"}) {
            if (const auto* fn = findFunction(callback);
                fn && !hasSignature(*fn, ember::HostThunk::Void, {}, ember::type_i64())) {
                error = std::string(callback) +
                    " must have signature fn " + callback + "() -> i64";
                return false;
            }
        }

        // K6: the shared, overflow-checked typed layout (this used a uint32
        // accumulation that wrapped for >=4 GiB of declared globals).
        ember::HostGlobalsLayout globalLayout;
        {
            std::string layoutError;
            if (!ember::compute_host_globals_layout(program, layouts, globalLayout, &layoutError)) {
                error = "globals layout error: " + layoutError;
                return false;
            }
        }
        // Bare + `Ns::` keys, never overwriting (shared with ember_cli, K6):
        // namespaced globals used to get no qualified key here at all.
        {
            std::string registerError;
            if (!ember::register_host_globals(program, globalLayout, globals, &registerError)) {
                error = "globals layout error: " + registerError;
                return false;
            }
        }
        globalBackingOffsets = globalLayout.backing_offsets;
        globalStorage.assign(static_cast<std::size_t>(globalLayout.total_size), 0);
        globals.base = reinterpret_cast<int64_t>(globalStorage.data());
        ember::GlobalInitCtx initializers {globalStorage, globals.index, globals.types};
        initializers.offsets = &globals.offsets;
        initializers.sizes = &globals.sizes;
        initializers.backing_offsets = &globalBackingOffsets;
        initializers.structs = &layouts;
        ember::eval_global_initializers(program, initializers);

        dispatch = std::make_unique<ember::DispatchTable>(program.funcs.size());
        ember::CodeGenCtx context;
        context.globals_base = globals.base;
        context.globals_index = &globals.index;
        context.globals_offsets = &globals.offsets;
        context.globals_types = &globals.types;
        context.dispatch_base = reinterpret_cast<int64_t>(dispatch->base());
        context.natives = &natives;
        context.script_slots = &slots;
        context.structs = &layouts;
        context.trap_stub = reinterpret_cast<void*>(&vst3EmberTrap);
        context.use_context_reg = true;
        context.max_call_depth = process_context.max_call_depth;
        context.safe_defaults();
        // F178: bind the registered-fn allowlist so an indirect/lambda call
        // through a forged handle traps (BadCallTarget) instead of branching
        // to dispatch_base + 8*h. Kept alive as a member as long as the code.
        fnAllowlist = ember::build_fn_allowlist(slots, static_cast<int>(slots.size()));
        context.fn_allowlist_base = reinterpret_cast<int64_t>(fnAllowlist.data());
        context.fn_slot_count = static_cast<int64_t>(slots.size());

        functions.reserve(program.funcs.size());
        for (auto& fn : program.funcs) {
            ember::CompiledFn compiled = ember::compile_func(fn, context);
            if (!ember::finalize(compiled)) {
                error = compileFailReason(fn, context, compiled) + " for " + fn.name;
                return false;
            }
            dispatch->set(fn.slot, compiled.entry);
            functions.push_back(std::move(compiled));
        }
        process_f32 = reinterpret_cast<ProcessFn>(dispatch->get(process32Slot->second));
        if (!process_f32) {
            error = "compiled process_f32 entry is null";
            return false;
        }
        const auto process64 = slots.find("process_f64");
        if (process64 != slots.end())
            process_f64 = reinterpret_cast<ProcessFn>(dispatch->get(process64->second));

        const auto save = slots.find("save_state");
        if (save != slots.end())
            save_state = reinterpret_cast<SaveStateFn>(dispatch->get(save->second));
        const auto load = slots.find("load_state");
        if (load != slots.end())
            load_state = reinterpret_cast<LoadStateFn>(dispatch->get(load->second));
        const auto latency = slots.find("get_latency");
        if (latency != slots.end())
            get_latency = reinterpret_cast<ReportSamplesFn>(dispatch->get(latency->second));
        const auto tail = slots.find("get_tail");
        if (tail != slots.end())
            get_tail = reinterpret_cast<ReportSamplesFn>(dispatch->get(tail->second));
        return true;
    }

    bool callProcess(ProcessFn function, int64_t audioContext,
                     int64_t frames) noexcept {
        return guardedCall(process_context, reinterpret_cast<void*>(function), 2,
                           audioContext, frames, nullptr);
    }

    // State/report callbacks take the context explicitly (F146): the UI
    // thread (getState/setState) uses state_context, the control thread
    // (refreshLatencyAndTail) report_context, and the audio thread's hot-reload
    // migration audio_context — a context_t is never shared across threads
    // (context.hpp), so two threads can no longer clobber one checkpoint /
    // budget / call_depth, longjmp onto each other's stacks, or clear
    // has_checkpoint under each other.
    bool callSaveState(ember::context_t& executionContext, int64_t& result) noexcept {
        return guardedCall(executionContext, reinterpret_cast<void*>(save_state),
                           0, 0, 0, &result);
    }

    bool callLoadState(ember::context_t& executionContext, int64_t data, int64_t size) noexcept {
        return guardedCall(executionContext, reinterpret_cast<void*>(load_state),
                           2, data, size, nullptr);
    }

    bool callReport(ember::context_t& executionContext, ReportSamplesFn function,
                    int64_t& result) noexcept {
        return guardedCall(executionContext, reinterpret_cast<void*>(function),
                           0, 0, 0, &result);
    }

    void relinquishProcessPage() noexcept {
        for (auto& fn : functions) {
            if (fn.entry == reinterpret_cast<void*>(process_f32)) {
                fn.exec = nullptr;
                fn.entry = nullptr;
                break;
            }
        }
        // The f64 callback has a distinct executable page and is invoked by
        // audio-thread guards without going through process_dispatch_. Retire
        // it with the module object instead of allowing an unguarded delete.
    }

private:
    bool guardedCall(ember::context_t& executionContext, void* entry,
                     int argumentCount, int64_t first, int64_t second,
                     int64_t* result) noexcept {
        if (!entry) return false;
        executionContext.budget_remaining = 100000000;
        executionContext.call_depth = 0;
        executionContext.catch_depth = 0;
        executionContext.last_trap = ember::TrapReason::None;
        executionContext.has_checkpoint = true;
        if (EMBER_SETJMP(executionContext.checkpoint)) {
            executionContext.has_checkpoint = false;
            executionContext.call_depth = 0;
            executionContext.catch_depth = 0;
            return false;
        }

        int64_t value = argumentCount == 0
            ? ember::ember_call_void(entry, &executionContext)
            : ember::ember_call_i64_i64(entry, &executionContext, first, second);
        executionContext.has_checkpoint = false;
        if (result) *result = value;
        return true;
    }

public:
    ember::Program program;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, ember::NativeSig> natives;
    ember::StructLayoutTable layouts;
    ember::GlobalsBlock globals;
    std::vector<uint8_t> globalStorage;
    std::unordered_map<std::string, uint32_t> globalBackingOffsets;
    // F178: registered-fn allowlist baked (by address) into the call-target
    // guards; must outlive every compiled function.
    std::vector<uint8_t> fnAllowlist;
    std::unique_ptr<ember::DispatchTable> dispatch;
    std::vector<ember::CompiledFn> functions;
    // One context per calling thread (JIT code reads the active per-call
    // context through r14/x19, so any context works): process_context and
    // audio_context are audio-thread only (DSP / hot-reload migration),
    // state_context is the UI thread's (getState/setState), report_context the
    // control thread's (setupProcessing -> refreshLatencyAndTail).
    ember::context_t process_context;
    ember::context_t audio_context;
    ember::context_t state_context;
    ember::context_t report_context;
    // Serializes script state I/O on this module: the UI thread locks it
    // around save/load_state; the audio thread only try_locks it (never
    // blocks) and defers a hot-reload migration to the next block if busy.
    std::mutex state_mutex;
    ProcessFn process_f32 {nullptr};
    ProcessFn process_f64 {nullptr};
    SaveStateFn save_state {nullptr};
    LoadStateFn load_state {nullptr};
    ReportSamplesFn get_latency {nullptr};
    ReportSamplesFn get_tail {nullptr};
};

EmberProcessor::EmberProcessor()
    : crossfade_samples_(crossfadeSamples()) {}

EmberProcessor::~EmberProcessor() {
    stopHotReload();
}

FUnknown* EmberProcessor::createInstance(void*) {
    return static_cast<IAudioProcessor*>(new EmberProcessor);
}

tresult PLUGIN_API EmberProcessor::initialize(FUnknown* context) {
    const tresult result = SingleComponentEffect::initialize(context);
    if (result != kResultOk) return result;

    // F101: ember's RSS failsafe (safety::check_memory_limit, reached from
    // finalize / hot reload / GC growth) abort()s the WHOLE process when RSS
    // grows past its limit. Inside a DAW the host's own memory (sample
    // libraries, other plugins) can legitimately grow by gigabytes while this
    // plugin is loaded, and killing the DAW is never an acceptable failure
    // mode for a plugin, so the process-wide failsafe is disabled here; script
    // memory is bounded by the per-call budget and the fixed globals block.
    ember::safety::set_memory_limit_kb(0);

    addAudioInput(STR16("Stereo In"), SpeakerArr::kStereo);
    addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
    addEventInput(STR16("Event In"));
    addEventOutput(STR16("Event Out"));
    processContextRequirements.needTransportState().needTempo().needProjectTimeMusic();
    script_path_ = scriptPath();
    const ScriptProfile profile = scriptProfile(script_path_);
    gain_profile_ = profile == ScriptProfile::Gain;
    switch (profile) {
        case ScriptProfile::Delay:
            plugin_parameter_count_ = 3;
            parameter_values_ = {{12000.0f, 0.35f, 0.5f}};
            parameter_minimums_ = {{1.0f, 0.0f, 0.0f}};
            parameter_maximums_ = {{96000.0f, 0.99f, 1.0f}};
            parameters.addParameter(new RangeParameter(
                STR16("Delay Time"), kGainParamId, STR16("samples"),
                1.0, 96000.0, 12000.0, 0, ParameterInfo::kCanAutomate));
            parameters.addParameter(new RangeParameter(
                STR16("Feedback"), kParameter1Id, nullptr,
                0.0, 0.99, 0.35, 0, ParameterInfo::kCanAutomate));
            parameters.addParameter(new RangeParameter(
                STR16("Mix"), kParameter2Id, nullptr,
                0.0, 1.0, 0.5, 0, ParameterInfo::kCanAutomate));
            break;
        case ScriptProfile::Filter:
            plugin_parameter_count_ = 2;
            parameter_values_ = {{1000.0f, 0.2f, 0.0f}};
            parameter_minimums_ = {{20.0f, 0.0f, 0.0f}};
            parameter_maximums_ = {{20000.0f, 1.0f, 1.0f}};
            parameters.addParameter(new RangeParameter(
                STR16("Cutoff"), kGainParamId, STR16("Hz"),
                20.0, 20000.0, 1000.0, 0, ParameterInfo::kCanAutomate));
            parameters.addParameter(new RangeParameter(
                STR16("Resonance"), kParameter1Id, nullptr,
                0.0, 1.0, 0.2, 0, ParameterInfo::kCanAutomate));
            break;
        case ScriptProfile::Oscillator:
            plugin_parameter_count_ = 2;
            parameter_values_ = {{0.0f, 0.7f, 0.0f}};
            parameter_minimums_ = {{0.0f, 0.0f, 0.0f}};
            parameter_maximums_ = {{2.0f, 1.0f, 1.0f}};
            parameters.addParameter(new RangeParameter(
                STR16("Waveform"), kGainParamId, nullptr,
                0.0, 2.0, 0.0, 2, ParameterInfo::kCanAutomate));
            parameters.addParameter(new RangeParameter(
                STR16("Volume"), kParameter1Id, nullptr,
                0.0, 1.0, 0.7, 0, ParameterInfo::kCanAutomate));
            break;
        case ScriptProfile::Gain:
            parameters.addParameter(new RangeParameter(
                STR16("Gain"), kGainParamId, nullptr, 0.0, 2.0, 1.0, 0,
                ParameterInfo::kCanAutomate));
            break;
    }

    if (!loadEmberScript()) {
        SingleComponentEffect::terminate();
        return kResultFalse;
    }
    refreshLatencyAndTail();
    startHotReload();
    return kResultOk;
}

bool EmberProcessor::loadEmberScript() {
    auto candidate = std::make_unique<EmberModule>();
    std::string error;
    if (script_path_.empty()) script_path_ = scriptPath();
    watched_source_ = readTextFile(script_path_);
    if (!candidate->compileSource(watched_source_, script_path_, error)) {
        std::fprintf(stderr, "[Ember VST3] %s: %s\n", script_path_.c_str(), error.c_str());
        return false;
    }
    std::atomic_store_explicit(&current_,
                               std::shared_ptr<EmberModule>(std::move(candidate)),
                               std::memory_order_release);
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

void EmberProcessor::watchScript() {
    for (;;) {
        {
            std::unique_lock<std::mutex> lock(watcher_mutex_);
            if (watcher_cv_.wait_for(lock, kWatchInterval, [this] {
                    return stop_watcher_.load(std::memory_order_acquire);
                }))
                break;
        }

        reclaimRetiredModule();
        // Keep one immutable candidate and one retired plan at most. This
        // bounds memory while the DAW is stopped or an unusually long block is
        // in flight; the latest file contents are picked up on the next poll.
        if (std::atomic_load_explicit(&pending_, std::memory_order_acquire) ||
            std::atomic_load_explicit(&retired_, std::memory_order_acquire))
            continue;

        const std::string source = readTextFile(script_path_);
        if (source == watched_source_) continue;
        // Remember failed content as well. A broken intermediate save emits one
        // diagnostic, remains un-published, and is retried only after another edit.
        watched_source_ = source;

        auto candidate = std::make_unique<EmberModule>();
        std::string error;
        if (!candidate->compileSource(source, script_path_, error)) {
            std::fprintf(stderr,
                         "[Ember VST3] hot reload failed for %s: %s; keeping last known-good module\n",
                         script_path_.c_str(), error.c_str());
            reclaimRetiredModule();
            continue;
        }

        std::atomic_store_explicit(&pending_,
                                   std::shared_ptr<EmberModule>(std::move(candidate)),
                                   std::memory_order_release);
        std::fprintf(stderr,
                     "[Ember VST3] compiled update for %s; awaiting block boundary\n",
                     script_path_.c_str());
    }
    reclaimRetiredModule();
}

std::shared_ptr<EmberModule> EmberProcessor::activatePendingModule() noexcept {
    // Peek first: the watcher only publishes into an EMPTY pending_ and only
    // this (audio) thread takes it, so the candidate cannot change before the
    // exchange below. If the UI thread is inside the old module's state I/O,
    // defer the swap to the next block (try_lock never blocks the audio
    // thread) — migrating then would run old->save_state concurrently with it.
    if (!std::atomic_load_explicit(&pending_, std::memory_order_acquire)) return {};
    auto old = std::atomic_load_explicit(&current_, std::memory_order_acquire);
    std::unique_lock<std::mutex> oldStateLock;
    if (old) {
        oldStateLock = std::unique_lock<std::mutex>(old->state_mutex, std::try_to_lock);
        if (!oldStateLock.owns_lock()) return {};
    }
    auto candidate = std::atomic_exchange_explicit(
        &pending_, std::shared_ptr<EmberModule>{}, std::memory_order_acq_rel);
    if (!candidate) return {};

    int64_t statePointer = 0;
    int64_t stateLength = 0;
    if (old && old->save_state) {
        int64_t savedAddress = 0;
        // F146: the audio thread's own context (never state_context, which
        // the UI thread's getState/setState use concurrently).
        if (old->callSaveState(old->audio_context, savedAddress)) {
            const auto* state = reinterpret_cast<const ScriptStateBuffer*>(savedAddress);
            if (state && state->data && state->size > 0 &&
                state->size <= static_cast<int64_t>(kMaxStateBytes)) {
                statePointer = state->data;
                stateLength = state->size;
            }
        }
    }
    // The candidate is not yet published, so no other thread can reach it.
    if (candidate->load_state)
        candidate->callLoadState(candidate->audio_context, statePointer, stateLength);

    std::atomic_store_explicit(&current_, candidate, std::memory_order_release);
    const auto boundedReport = [candidate](ReportSamplesFn callback) -> uint32 {
        int64_t value = 0;
        if (!callback || !candidate->callReport(candidate->audio_context, callback, value)) return 0;
        return value <= 0 ? 0u : static_cast<uint32>(std::min<int64_t>(value, kMaxInt32u));
    };
    latency_samples_.store(boundedReport(candidate->get_latency), std::memory_order_release);
    tail_samples_.store(boundedReport(candidate->get_tail), std::memory_order_release);
    if (old)
        std::atomic_store_explicit(&retired_, old, std::memory_order_release);
    return old;
}

void EmberProcessor::reclaimRetiredModule() {
    // F146: never let the AUDIO thread drop the last reference (that would run
    // ~EmberModule — free_executable + container frees — inside process()).
    // A retired module is unreachable from current_/pending_, so its owner
    // count can only fall; release it here (on the watcher thread) only when
    // retired_ plus this local snapshot are the sole owners. Otherwise
    // process()/state I/O still holds it: retry on the next poll.
    auto retired = std::atomic_load_explicit(&retired_, std::memory_order_acquire);
    if (!retired) return;
    if (retired.use_count() > 2) return;
    std::atomic_store_explicit(&retired_, std::shared_ptr<EmberModule>{},
                               std::memory_order_release);
    // `retired` (the last owner) is destroyed here, on the calling thread.
}

tresult PLUGIN_API EmberProcessor::terminate() {
    active_ = false;
    stopHotReload();

    std::atomic_store_explicit(&pending_, std::shared_ptr<EmberModule>{},
                               std::memory_order_release);
    std::atomic_store_explicit(&retired_, std::shared_ptr<EmberModule>{},
                               std::memory_order_release);
    std::atomic_store_explicit(&current_, std::shared_ptr<EmberModule>{},
                               std::memory_order_release);
    module_.reset();
    return SingleComponentEffect::terminate();
}

tresult PLUGIN_API EmberProcessor::setActive(TBool state) {
    // This gain plug-in needs no scratch memory. The active transition is the
    // allocation boundary for future DSP state; process() itself never grows it.
    active_ = state != 0;
    return SingleComponentEffect::setActive(state);
}

tresult PLUGIN_API EmberProcessor::setProcessing(TBool) {
    return kResultOk;
}

tresult PLUGIN_API EmberProcessor::setupProcessing(ProcessSetup& setup) {
    const tresult result = SingleComponentEffect::setupProcessing(setup);
    if (result != kResultOk) return result;

    // setupProcessing is a host control-thread call. Allocate the optional
    // old-output scratch here; process() only indexes this fixed buffer.
    const std::size_t frames = static_cast<std::size_t>(std::max<int32>(
        0, std::min<int32>(setup.maxSamplesPerBlock,
                           static_cast<int32>(crossfade_samples_))));
    try {
        crossfade_storage_.assign(frames * 2, 0.0f);
    } catch (...) {
        crossfade_storage_.clear();
    }
    if (frames > 0 && crossfade_storage_.size() == frames * 2) {
        crossfade_channels_[0] = crossfade_storage_.data();
        crossfade_channels_[1] = crossfade_storage_.data() + frames;
    } else {
        crossfade_channels_ = {{nullptr, nullptr}};
    }
    refreshLatencyAndTail();
    return kResultOk;
}

tresult PLUGIN_API EmberProcessor::setBusArrangements(
    SpeakerArrangement* inputs, int32 numInputs,
    SpeakerArrangement* outputs, int32 numOutputs) {
    if (!inputs || !outputs || numInputs != 1 || numOutputs != 1 ||
        inputs[0] != SpeakerArr::kStereo || outputs[0] != SpeakerArr::kStereo)
        return kResultFalse;
    return SingleComponentEffect::setBusArrangements(inputs, numInputs, outputs, numOutputs);
}

tresult PLUGIN_API EmberProcessor::canProcessSampleSize(int32 sampleSize) {
    if (sampleSize == kSample32) return kResultTrue;
    if (sampleSize != kSample64) return kResultFalse;
    auto current = std::atomic_load_explicit(&current_, std::memory_order_acquire);
    return current && current->process_f64 ? kResultTrue : kResultFalse;
}

void EmberProcessor::refreshLatencyAndTail() noexcept {
    auto current = std::atomic_load_explicit(&current_, std::memory_order_acquire);
    const auto boundedReport = [current](ReportSamplesFn callback) -> uint32 {
        int64_t value = 0;
        if (!current || !callback ||
            !current->callReport(current->report_context, callback, value)) return 0;
        return value <= 0 ? 0u : static_cast<uint32>(std::min<int64_t>(value, kMaxInt32u));
    };
    latency_samples_.store(boundedReport(current ? current->get_latency : nullptr),
                           std::memory_order_release);
    tail_samples_.store(boundedReport(current ? current->get_tail : nullptr),
                        std::memory_order_release);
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
    // Flatten all valid VST parameter points into fixed-capacity host storage.
    // Insertion keeps the queue globally ordered by sample offset, which lets
    // Ember consume every parameter's events in one allocation-free pass.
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
                // VST3 permits a zero-sample parameter-flush call. Preserve
                // its final value even though there is no sample event to emit.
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
    auto blockModule = std::atomic_load_explicit(&current_, std::memory_order_acquire);
    const bool sample64 = data.symbolicSampleSize == kSample64;
    const bool sample32 = data.symbolicSampleSize == kSample32;
    if (!active_ || !blockModule || (!sample32 && !sample64) ||
        (sample64 && !blockModule->process_f64) ||
        data.numOutputs != 1 || !data.outputs || data.outputs[0].numChannels != 2 ||
        (data.numInputs != 0 && data.numInputs != 1) ||
        (data.numInputs == 1 && (!data.inputs || data.inputs[0].numChannels != 2))) {
        bypass(data);
        return kResultOk;
    }

    void** outputBuffers = sample64
        ? reinterpret_cast<void**>(data.outputs[0].channelBuffers64)
        : reinterpret_cast<void**>(data.outputs[0].channelBuffers32);
    void** inputBuffers = nullptr;
    if (data.numInputs == 1) {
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

    const bool blockStartsSilent = gain_profile_ && parameter_values_[0] == 0.0f;
    bool blockRemainsSilent = blockStartsSilent;
    for (std::size_t index = 0; index < changeCount; ++index) {
        if (parameter_changes_[index].param_id == kGainParamId)
            blockRemainsSilent = blockRemainsSilent &&
                parameter_changes_[index].value == 0.0f;
    }

    ember::ext_audio::AudioContext context;
    context.sample_rate = static_cast<int64_t>(processSetup.sampleRate);
    context.block_size = data.numSamples;
    context.num_input_channels = data.numInputs == 1 ? data.inputs[0].numChannels : 0;
    context.num_output_channels = data.outputs[0].numChannels;
    context.input_buffer_ptr = reinterpret_cast<int64_t>(inputBuffers);
    context.output_buffer_ptr = reinterpret_cast<int64_t>(outputBuffers);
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

    // Owning snapshots pin both plans through publication, state migration,
    // the optional crossfade render, and the DSP call.
    {
        auto old = activatePendingModule();
        auto current = std::atomic_load_explicit(&current_, std::memory_order_acquire);

        std::size_t fadeFrames = !sample64 && old && old->process_f32 &&
            crossfade_channels_[0]
            ? std::min<std::size_t>({crossfade_samples_,
                                     static_cast<std::size_t>(data.numSamples),
                                     crossfade_storage_.size() / 2})
            : 0;
        if (fadeFrames > 0) {
            ember::ext_audio::AudioContext oldContext = context;
            oldContext.block_size = static_cast<int64_t>(fadeFrames);
            oldContext.output_buffer_ptr = reinterpret_cast<int64_t>(crossfade_channels_.data());
            oldContext.output_event_capacity = 0;
            oldContext.output_events_ptr = 0;
            if (!old->callProcess(old->process_f32,
                                  reinterpret_cast<int64_t>(&oldContext),
                                  static_cast<int64_t>(fadeFrames)))
                fadeFrames = 0;
        }

        ProcessFn selectedProcess = sample64
            ? (current ? current->process_f64 : nullptr)
            : (current ? current->process_f32 : nullptr);
        if (!current || !selectedProcess) {
            bypass(data);
            return kResultOk;
        }
        if (!current->callProcess(selectedProcess,
                                  reinterpret_cast<int64_t>(&context), data.numSamples)) {
            bypass(data);
            return kResultOk;
        }

        // Linear old->new blend over the first N f32 samples. Both processors
        // see identical inputs and automation; only the new module remains active.
        for (std::size_t frame = 0; frame < fadeFrames; ++frame) {
            const float newWeight = static_cast<float>(frame + 1) /
                                    static_cast<float>(fadeFrames);
            const float oldWeight = 1.0f - newWeight;
            for (std::size_t channel = 0; channel < crossfade_channels_.size(); ++channel) {
                float* output = data.outputs[0].channelBuffers32[channel];
                output[frame] = crossfade_channels_[channel][frame] * oldWeight +
                                output[frame] * newWeight;
            }
        }
    }
    if (changeCount > 0) {
        for (std::size_t index = 0; index < changeCount; ++index) {
            const auto id = parameter_changes_[index].param_id;
            if (id >= 0 && static_cast<std::size_t>(id) < parameter_values_.size())
                parameter_values_[static_cast<std::size_t>(id)] =
                    parameter_changes_[index].value;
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
    // Conservatively clear silence when Ember ran: an instrument may generate
    // signal from events even when there is no input or the input is silent.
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
    float saved = 1.0f;
    int64 scriptSize = 0;
    if (!stream.readInt32u(magic) || magic != kStateMagic ||
        !stream.readInt32(version) || version != kStateVersion ||
        !stream.readFloat(saved) || !stream.readInt64(scriptSize) ||
        scriptSize < 0 || scriptSize > static_cast<int64>(kMaxStateBytes))
        return kResultFalse;

    std::vector<uint8_t> scriptState(static_cast<std::size_t>(scriptSize));
    if (scriptSize > 0 && stream.readRaw(scriptState.data(), scriptSize) != scriptSize)
        return kResultFalse;

    parameter_values_[0] = std::clamp(
        saved, parameter_minimums_[0], parameter_maximums_[0]);
    const float span = parameter_maximums_[0] - parameter_minimums_[0];
    setParamNormalized(kGainParamId, span > 0.0f
        ? (parameter_values_[0] - parameter_minimums_[0]) / span : 0.0f);
    auto current = std::atomic_load_explicit(&current_, std::memory_order_acquire);
    if (current && current->load_state) {
        // UI thread: own context + the module's state lock (the audio thread
        // defers a hot-reload migration while this is held).
        std::lock_guard<std::mutex> stateLock(current->state_mutex);
        if (!current->callLoadState(current->state_context,
                                    reinterpret_cast<int64_t>(scriptState.data()), scriptSize))
            return kResultFalse;
    }
    return kResultOk;
}

tresult PLUGIN_API EmberProcessor::getState(IBStream* state) {
    if (!state) return kInvalidArgument;

    const uint8_t* scriptBytes = nullptr;
    int64 scriptSize = 0;
    auto current = std::atomic_load_explicit(&current_, std::memory_order_acquire);
    // Held until the bytes are streamed: the script-owned buffer must not be
    // rewritten by an audio-thread migration save_state meanwhile.
    std::unique_lock<std::mutex> stateLock;
    if (current && current->save_state) {
        stateLock = std::unique_lock<std::mutex>(current->state_mutex);
        int64_t savedAddress = 0;
        if (!current->callSaveState(current->state_context, savedAddress)) return kResultFalse;
        const auto* saved = reinterpret_cast<const ScriptStateBuffer*>(savedAddress);
        if (saved && saved->data && saved->size > 0 &&
            saved->size <= static_cast<int64_t>(kMaxStateBytes)) {
            scriptBytes = reinterpret_cast<const uint8_t*>(saved->data);
            scriptSize = saved->size;
        }
    }

    IBStreamer stream(state, kLittleEndian);
    if (!stream.writeInt32u(kStateMagic) || !stream.writeInt32(kStateVersion) ||
        !stream.writeFloat(parameter_values_[0]) || !stream.writeInt64(scriptSize))
        return kResultFalse;
    if (scriptSize > 0 && stream.writeRaw(scriptBytes, scriptSize) != scriptSize)
        return kResultFalse;
    return kResultOk;
}

} // namespace EmberVst3

