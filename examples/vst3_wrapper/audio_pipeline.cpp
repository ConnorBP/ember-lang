// audio_pipeline.cpp — Implementation of EmberModule, .audiopipe DAG compiler,
// and immutable ProcessPlan execution.
#include "audio_pipeline.hpp"
#include "audio_jit_recipe.hpp"

#include "binding_builder.hpp"
#include "codegen.hpp"
#include "engine.hpp"
#include "ember_pass.hpp"
#include "ember_pass_pipeline.hpp"
#include "ember_pass_registry.hpp"
#include "ext_math.hpp"
#include "ext_opt.hpp"
#include "thin_ir.hpp"
#include "thin_lower.hpp"
#include "lexer.hpp"
#include "lifecycle.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <queue>
#include <sstream>

namespace EmberVst3 {

// The recipe the plugin ships with: audio_jit_recipe.hpp (shared with ember_aot).

bool parse_audio_jit_options(const std::string& spec, AudioJitOptions& out, std::string& err);

AudioJitOptions& audio_jit_options() {
    // The built-in default is the full audio recipe. The environment variable EMBER_AUDIO_JIT (same words as filter_bench --opts; "none" turns it all off) overrides it, so any
    // tool built on the wrapper (filter_lab, the VST plugin) can be run with or without the audio-path work.
    static AudioJitOptions o = [] {
        AudioJitOptions v;
        std::string err;
        const char* env = std::getenv("EMBER_AUDIO_JIT");
        if (!parse_audio_jit_options(env && *env ? env : "default", v, err)) v = AudioJitOptions{};
        return v;
    }();
    return o;
}

bool parse_audio_jit_options(const std::string& spec, AudioJitOptions& out, std::string& err) {
    out = AudioJitOptions{};
    if (spec == "none" || spec.empty()) return true;
    std::string rest = spec;
    if (spec == "default") rest = kDefaultAudioJitSpec;
    std::size_t pos = 0;
    while (pos <= rest.size()) {
        std::size_t c = rest.find(',', pos);
        if (c == std::string::npos) c = rest.size();
        const std::string w = rest.substr(pos, c - pos);
        if (w == "passes") out.passes = kAudioPassRecipe;
        else if (w.rfind("p:", 0) == 0) out.passes += (out.passes.empty() ? "" : ",") + w.substr(2);   // an explicit pass, in order
        else if (w == "regalloc") out.regalloc = true;
        else if (w == "inline") out.inline_static = true;
        else if (w == "samples") out.codegen.inline_samples = true;
        else if (w == "forward") out.codegen.forward = true;
        else if (w == "operands") out.codegen.operands = true;
        else if (w == "cmpbr") out.codegen.cmp_branch = true;
        else if (w == "index") out.codegen.index = true;
        else if (w == "layout") out.codegen.layout = true;
        else if (w == "framesp") out.codegen.frame_sp = true;
        else if (w == "cold") out.codegen.cold = true;
        else if (w == "norm") out.codegen.norm = true;
        else if (w == "divc") out.codegen.divc = true;
        else if (w == "intidx") out.codegen.intidx = true;
        else if (w == "direct") out.codegen.direct = true;
        else if (w == "nodepth") out.codegen.nodepth = true;
        else if (w == "regs") out.codegen.regs = true;
        else if (w == "consts") out.codegen.consts = true;
        else if (w == "boolbr") out.codegen.boolbr = true;
        else if (w == "mathops") out.codegen.mathops = true;
        else if (!w.empty()) { err = "unknown audio JIT option '" + w + "'"; return false; }
        pos = c + 1;
    }
    return true;
}

namespace {

extern "C" void vst3PipelineTrap(ember::context_t* context, int reason,
                                 const char*) noexcept {
    if (context) {
        context->last_trap = static_cast<ember::TrapReason>(reason);
        if (context->has_checkpoint)
            EMBER_LONGJMP(context->checkpoint, 1);
    }
    std::abort();
}

std::string compileFailReason(const ember::FuncDecl& fn,
                              const ember::CodeGenCtx& context,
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

std::string stripQuotes(const std::string& s) {
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
        return s.substr(1, s.size() - 2);
    return s;
}

float parseFloatOr(const std::string& s, float fallback) {
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    return (end && end != s.c_str()) ? v : fallback;
}

std::uint32_t parseUintOr(const std::string& s, std::uint32_t fallback) {
    char* end = nullptr;
    const unsigned long v = std::strtoul(s.c_str(), &end, 10);
    return (end && end != s.c_str()) ? static_cast<std::uint32_t>(v) : fallback;
}

std::string trimLine(const std::string& line) {
    std::size_t start = 0;
    while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) ++start;
    std::size_t end = line.size();
    while (end > start && std::isspace(static_cast<unsigned char>(line[end - 1]))) --end;
    return line.substr(start, end - start);
}

bool hasRealtimeAnnotation(const ember::FuncDecl& fn) {
    return std::any_of(fn.annotations.begin(), fn.annotations.end(),
                       [](const ember::Annotation& a) { return a.name == "realtime"; });
}

void extractMetadata(const ember::Program& program, PluginMeta& meta,
                     std::vector<ParamSpec>& params,
                     std::vector<PresetSpec>& presets) {
    params.clear();
    presets.clear();
    for (const auto& fn : program.funcs) {
        for (const auto& ann : fn.annotations) {
            if (ann.name == "plugin") {
                if (ann.args.size() >= 1) meta.name = stripQuotes(ann.args[0]);
                if (ann.args.size() >= 2) meta.vendor = stripQuotes(ann.args[1]);
                if (ann.args.size() >= 3) meta.version = stripQuotes(ann.args[2]);
                if (ann.args.size() >= 4) meta.category = stripQuotes(ann.args[3]);
            } else if (ann.name == "sidechain") {
                meta.has_sidechain = true;
            } else if (ann.name == "param" && ann.args.size() >= 5) {
                ParamSpec spec;
                spec.id = parseUintOr(ann.args[0], static_cast<std::uint32_t>(params.size()));
                spec.local_param_id = spec.id;
                spec.title = stripQuotes(ann.args[1]);
                spec.min_value = parseFloatOr(ann.args[2], 0.0f);
                spec.max_value = parseFloatOr(ann.args[3], 1.0f);
                spec.default_value = parseFloatOr(ann.args[4], spec.min_value);
                if (ann.args.size() >= 6) spec.units = stripQuotes(ann.args[5]);
                if (spec.max_value < spec.min_value) std::swap(spec.min_value, spec.max_value);
                spec.default_value = std::clamp(spec.default_value, spec.min_value, spec.max_value);
                params.push_back(std::move(spec));
            } else if (ann.name == "preset" && ann.args.size() >= 2) {
                PresetSpec ps;
                ps.name = stripQuotes(ann.args[0]);
                for (std::size_t ai = 1; ai < ann.args.size(); ++ai) {
                    ps.param_values.push_back(parseFloatOr(ann.args[ai], 0.0f));
                }
                presets.push_back(std::move(ps));
            }
        }
    }
    std::sort(params.begin(), params.end(),
              [](const ParamSpec& a, const ParamSpec& b) { return a.id < b.id; });
}

void applyFallbackParams(const std::string& path, std::vector<ParamSpec>& params,
                         std::vector<PresetSpec>& presets) {
    std::string lower = path;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (params.empty()) {
        if (lower.find("delay_vst") != std::string::npos) {
            params.push_back({0, "Delay Time", "samples", 1.0f, 96000.0f, 12000.0f, 0, 0});
            params.push_back({1, "Feedback", "", 0.0f, 0.99f, 0.35f, 0, 1});
            params.push_back({2, "Mix", "", 0.0f, 1.0f, 0.5f, 0, 2});
        } else if (lower.find("filter_vst") != std::string::npos) {
            params.push_back({0, "Cutoff", "Hz", 20.0f, 20000.0f, 1000.0f, 0, 0});
            params.push_back({1, "Q", "", 0.1f, 10.0f, 0.707f, 0, 1});
        } else if (lower.find("compressor_vst") != std::string::npos) {
            params.push_back({0, "Threshold", "dB", -60.0f, 0.0f, -18.0f, 0, 0});
            params.push_back({1, "Ratio", ":1", 1.0f, 20.0f, 4.0f, 0, 1});
            params.push_back({2, "Mix", "", 0.0f, 1.0f, 1.0f, 0, 2});
        } else if (lower.find("panner_vst") != std::string::npos) {
            params.push_back({0, "Pan", "", 0.0f, 1.0f, 0.5f, 0, 0});
        } else if (lower.find("oscillator_vst") != std::string::npos) {
            params.push_back({0, "Waveform", "", 0.0f, 2.0f, 0.0f, 0, 0});
            params.push_back({1, "Volume", "", 0.0f, 1.0f, 0.7f, 0, 1});
        } else if (lower.find("synth_vst") != std::string::npos) {
            params.push_back({0, "Volume", "", 0.0f, 1.0f, 0.5f, 0, 0});
        } else {
            params.push_back({0, "Gain", "", 0.0f, 2.0f, 1.0f, 0, 0});
        }
    }
    if (presets.empty()) {
        if (lower.find("delay_vst") != std::string::npos) {
            presets.push_back({"Slapback", {4800.0f, 0.20f, 0.35f}});
            presets.push_back({"Dub Echo", {24000.0f, 0.65f, 0.50f}});
        } else if (lower.find("filter_vst") != std::string::npos) {
            presets.push_back({"Warm Lowpass", {800.0f, 0.707f}});
            presets.push_back({"Resonant Sweep", {2400.0f, 4.5f}});
        } else if (lower.find("compressor_vst") != std::string::npos) {
            presets.push_back({"Gentle Bus", {-18.0f, 2.5f, 0.75f}});
            presets.push_back({"Sidechain Pump", {-30.0f, 12.0f, 1.0f}});
        } else if (lower.find("synth_vst") != std::string::npos) {
            presets.push_back({"Init Lead", {0.5f}});
            presets.push_back({"Soft Pad", {0.25f}});
        } else {
            std::vector<float> defs;
            defs.reserve(params.size());
            for (const auto& p : params) defs.push_back(p.default_value);
            presets.push_back({"Default", std::move(defs)});
        }
    }
    for (auto& ps : presets) {
        if (ps.param_values.size() < params.size()) {
            const std::size_t oldSz = ps.param_values.size();
            ps.param_values.resize(params.size(), 0.0f);
            for (std::size_t i = oldSz; i < params.size(); ++i)
                ps.param_values[i] = params[i].default_value;
        }
        for (std::size_t i = 0; i < params.size() && i < ps.param_values.size(); ++i) {
            ps.param_values[i] = std::clamp(ps.param_values[i], params[i].min_value, params[i].max_value);
        }
    }
}

} // namespace

std::string readTextFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::ostringstream text;
    if (file) text << file.rdbuf();
    return text.str();
}

EmberModule::~EmberModule() {
    for (auto& fn : functions) {
        if (fn.exec) ember::free_executable(fn.exec);
    }
}

bool EmberModule::compileFile(const std::string& path, std::string& error) {
    return compileSource(readTextFile(path), path, error);
}

bool EmberModule::compileSource(const std::string& source, const std::string& path,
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
    if (!hasRealtimeAnnotation(*processFn)) {
        error = std::string(process32Name) + " must be annotated with @realtime";
        return false;
    }
    if (const auto* process64Fn = findFunction("process_f64")) {
        if (!hasSignature(*process64Fn, ember::HostThunk::I64I64,
                {&ember::type_i64(), &ember::type_i64()}, ember::type_void())) {
            error = "process_f64 must have signature fn process_f64(ctx: i64, frames: i64) -> void";
            return false;
        }
        if (!hasRealtimeAnnotation(*process64Fn)) {
            error = "process_f64 must be annotated with @realtime";
            return false;
        }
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

    extractMetadata(program, meta, declared_params, declared_presets);
    if (!meta.has_sidechain &&
        (source.find("audio_load_sidechain") != std::string::npos ||
         source.find("audio_get_num_sidechain_channels") != std::string::npos)) {
        meta.has_sidechain = true;
    }
    applyFallbackParams(path, declared_params, declared_presets);

    ember::HostGlobalsLayout globalLayout;
    {
        std::string layoutError;
        if (!ember::compute_host_globals_layout(program, layouts, globalLayout, &layoutError)) {
            error = "globals layout error: " + layoutError;
            return false;
        }
    }
    {
        std::string registerError;
        if (!ember::register_host_globals(program, globalLayout, globals, &registerError)) {
            error = "globals layout error: " + registerError;
            return false;
        }
    }
    globalBackingOffsets = globalLayout.backing_offsets;
    globalStorage.assign(static_cast<std::size_t>(globalLayout.total_size), 0);
    globals.base = reinterpret_cast<std::int64_t>(globalStorage.data());
    {
        ember::GlobalInitCtx initializers {globalStorage, globals.index, globals.types};
        initializers.offsets = &globals.offsets;
        initializers.sizes = &globals.sizes;
        initializers.backing_offsets = &globalBackingOffsets;
        initializers.structs = &layouts;
        ember::eval_global_initializers(program, initializers);
    }

    dispatch = std::make_unique<ember::DispatchTable>(program.funcs.size());
    ember::CodeGenCtx context;
    context.globals_base = globals.base;
    context.globals_index = &globals.index;
    context.globals_offsets = &globals.offsets;
    context.globals_types = &globals.types;
    context.dispatch_base = reinterpret_cast<std::int64_t>(dispatch->base());
    context.natives = &natives;
    context.script_slots = &slots;
    context.structs = &layouts;
    context.trap_stub = reinterpret_cast<void*>(&vst3PipelineTrap);
    context.use_context_reg = true;
    context.max_call_depth = process_context.max_call_depth;
    context.safe_defaults();

    fnAllowlist = ember::build_fn_allowlist(slots, static_cast<int>(slots.size()));
    context.fn_allowlist_base = reinterpret_cast<std::int64_t>(fnAllowlist.data());
    context.fn_slot_count = static_cast<std::int64_t>(slots.size());

    const AudioJitOptions jit = audio_jit_options();
    ember::EmberPassRegistry passRegistry;
    ember::EmberPassManager passManager;
    if (!jit.passes.empty()) {
        ember::ext_opt::register_passes(passRegistry);
        std::string passError;
        if (!ember::build_pipeline_from_string(jit.passes, passRegistry, passManager, &passError)) {
            error = "audio JIT pass recipe: " + passError;
            return false;
        }
        context.pass_manager = &passManager;
        context.enable_ir_backend = true;
        if (jit.inline_static) {
            context.inline_funcs = &program.funcs;
            context.inline_assume_static_module = true;
        }
    }
    context.enable_regalloc = jit.regalloc;
    context.audio = jit.codegen;
    if (untrusted) context.audio.inline_samples = false;

    // Act on level-2 `nodepth` (matching ember_aot.cpp and console_runtime.cpp):
    // elide runtime call-depth checks only when every function lowers to ThinIR
    // with no recursion, no indirect/cross-module calls, and max call depth
    // strictly below all four contexts' limits. Budget checks always stay on.
    if (context.audio.nodepth && context.enable_ir_backend && context.emit_depth_checks) {
        ember::CodeGenCtx probeCtx = context;
        probeCtx.pass_manager = nullptr;
        probeCtx.analysis_manager = nullptr;
        probeCtx.inline_funcs = nullptr;
        probeCtx.enable_regalloc = false;
        std::vector<ember::ThinFunction> lowered;
        lowered.reserve(program.funcs.size());
        bool whole = true;
        for (const auto& fn : program.funcs) {
            ember::ThinFunction thf = ember::lower_function(fn, probeCtx);
            if (thf.blocks.empty() || thf.non_serializable) {
                whole = false;
                break;
            }
            lowered.push_back(std::move(thf));
        }
        if (whole) {
            std::vector<const ember::ThinFunction*> view;
            view.reserve(lowered.size());
            for (const auto& thf : lowered) view.push_back(&thf);
            const int worst = ember::thin_call_graph_depth(view);
            const int minDepthLimit = std::min({
                process_context.max_call_depth,
                audio_context.max_call_depth,
                state_context.max_call_depth,
                report_context.max_call_depth,
            });
            if (worst >= 0 && worst + 3 <= minDepthLimit)
                context.emit_depth_checks = false;
        }
    }

    if (!jit.dump_ir_dir.empty()) {
        for (auto& fn : program.funcs) {
            ember::ThinFunction thf = ember::lower_function(fn, context);
            ember::EmberAnalysisManager am;
            if (context.pass_manager) context.pass_manager->run(thf, am);
            if (std::FILE* fh = std::fopen((jit.dump_ir_dir + "/" + fn.name + ".ir").c_str(), "w")) {
                const std::string text = ember::dump(thf);
                std::fwrite(text.data(), 1, text.size(), fh);
                std::fclose(fh);
            }
        }
    }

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
    if (const auto it = slots.find("process_f64"); it != slots.end())
        process_f64 = reinterpret_cast<ProcessFn>(dispatch->get(it->second));
    if (const auto it = slots.find("save_state"); it != slots.end())
        save_state = reinterpret_cast<SaveStateFn>(dispatch->get(it->second));
    if (const auto it = slots.find("load_state"); it != slots.end())
        load_state = reinterpret_cast<LoadStateFn>(dispatch->get(it->second));
    if (const auto it = slots.find("get_latency"); it != slots.end())
        get_latency = reinterpret_cast<ReportSamplesFn>(dispatch->get(it->second));
    if (const auto it = slots.find("get_tail"); it != slots.end())
        get_tail = reinterpret_cast<ReportSamplesFn>(dispatch->get(it->second));
    return true;
}

bool EmberModule::guardedCall(ember::context_t& executionContext, void* entry,
                              int argumentCount, std::int64_t first,
                              std::int64_t second, std::int64_t* result) noexcept {
    if (!entry) return false;
    executionContext.budget_remaining = 10000000000LL;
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

    const std::int64_t value = argumentCount == 0
        ? ember::ember_call_void(entry, &executionContext)
        : ember::ember_call_i64_i64(entry, &executionContext, first, second);
    executionContext.has_checkpoint = false;
    if (result) *result = value;
    return true;
}

bool EmberModule::callProcess(ProcessFn fn, std::int64_t audioCtx,
                              std::int64_t frames) noexcept {
    return guardedCall(process_context, reinterpret_cast<void*>(fn), 2,
                       audioCtx, frames, nullptr);
}

bool EmberModule::callSaveState(ember::context_t& ctx, std::int64_t& result) noexcept {
    return guardedCall(ctx, reinterpret_cast<void*>(save_state), 0, 0, 0, &result);
}

bool EmberModule::callLoadState(ember::context_t& ctx, std::int64_t data,
                                std::int64_t size) noexcept {
    return guardedCall(ctx, reinterpret_cast<void*>(load_state), 2, data, size, nullptr);
}

bool EmberModule::callReport(ember::context_t& ctx, ReportSamplesFn fn,
                             std::int64_t& result) noexcept {
    return guardedCall(ctx, reinterpret_cast<void*>(fn), 0, 0, 0, &result);
}

// ============================================================================
// ProcessPlan (Single Script + Multi-Node Typed AudioPipeline)
// ============================================================================

bool ProcessPlan::isPipelinePath(const std::string& path) {
    const std::string ext = ".audiopipe";
    if (path.size() < ext.size()) return false;
    std::string tail = path.substr(path.size() - ext.size());
    std::transform(tail.begin(), tail.end(), tail.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return tail == ext;
}

bool ProcessPlan::allocateIntermediateBuffers(std::size_t bufferCount,
                                              std::size_t maxBlock,
                                              std::size_t maxCh) {
    num_buffers_ = bufferCount;
    max_block_size = std::max<std::size_t>(1, maxBlock);
    max_channels = std::clamp<std::size_t>(maxCh, 1, kMaxPipelineChannels);
    if (bufferCount == 0) return true;

    const std::size_t samplesPerBuf = max_block_size * max_channels;
    storage_f32_.assign(bufferCount * samplesPerBuf, 0.0f);
    storage_f64_.assign(bufferCount * samplesPerBuf, 0.0);
    ptrs_f32_.resize(bufferCount * max_channels);
    ptrs_f64_.resize(bufferCount * max_channels);
    for (std::size_t b = 0; b < bufferCount; ++b) {
        for (std::size_t ch = 0; ch < max_channels; ++ch) {
            const std::size_t off = b * samplesPerBuf + ch * max_block_size;
            ptrs_f32_[b * max_channels + ch] = storage_f32_.data() + off;
            ptrs_f64_[b * max_channels + ch] = storage_f64_.data() + off;
        }
    }
    return true;
}

std::unique_ptr<ProcessPlan> ProcessPlan::compileSingleScript(
    const std::string& source, const std::string& path,
    std::size_t maxBlockSize, std::size_t maxChannels, std::string& error) {
    auto mod = std::make_unique<EmberModule>();
    if (!mod->compileSource(source, path, error)) return nullptr;

    auto plan = std::make_unique<ProcessPlan>();
    plan->is_pipeline = false;
    plan->meta = mod->meta;
    plan->max_block_size = std::max<std::size_t>(1, maxBlockSize);
    plan->max_channels = std::clamp<std::size_t>(maxChannels, 1, kMaxPipelineChannels);
    plan->watched_files.push_back(path);

    PipelineNodePlan node;
    node.name = "main";
    node.script_path = path;
    node.input_buffer_index = -1;
    node.output_buffer_index = -1;
    node.param_offset = 0;
    node.param_count = std::min<std::size_t>(mod->declared_params.size(), kMaxPipelineParams);

    for (std::size_t i = 0; i < node.param_count; ++i) {
        ParamSpec p = mod->declared_params[i];
        p.id = static_cast<std::uint32_t>(i);
        p.node_index = 0;
        p.local_param_id = static_cast<std::uint32_t>(i);
        plan->params.push_back(std::move(p));
    }

    plan->presets = mod->declared_presets;

    node.module = std::move(mod);
    plan->nodes.push_back(std::move(node));
    return plan;
}

std::unique_ptr<ProcessPlan> ProcessPlan::compilePipeline(
    const std::string& pipeSource, const std::string& pipePath,
    std::size_t maxBlockSize, std::size_t maxChannels, std::string& error) {
    if (pipeSource.empty()) {
        error = "empty pipeline specification: " + pipePath;
        return nullptr;
    }

    namespace fs = std::filesystem;
    const fs::path baseDir = fs::path(pipePath).parent_path();

    struct NodeSpec {
        std::string name;
        std::string script_path;
        std::vector<std::pair<std::uint32_t, float>> default_overrides;
    };
    struct EdgeSpec {
        std::string src;
        std::string dst;
    };

    std::string pipelineName = "Ember Pipeline";
    std::vector<NodeSpec> nodeSpecs;
    std::unordered_map<std::string, std::size_t> nodeIndex;
    std::vector<EdgeSpec> edges;

    std::istringstream iss(pipeSource);
    std::string rawLine;
    int lineNo = 0;
    while (std::getline(iss, rawLine)) {
        ++lineNo;
        std::string line = trimLine(rawLine);
        if (line.empty() || line[0] == '#' || (line.size() >= 2 && line[0] == '/' && line[1] == '/'))
            continue;

        std::istringstream ls(line);
        std::string kw;
        ls >> kw;
        if (kw == "pipeline") {
            std::string rest;
            std::getline(ls, rest);
            rest = trimLine(rest);
            const std::size_t q1 = rest.find('"');
            const std::size_t q2 = (q1 != std::string::npos) ? rest.find('"', q1 + 1) : std::string::npos;
            if (q1 != std::string::npos && q2 != std::string::npos) {
                pipelineName = rest.substr(q1 + 1, q2 - q1 - 1);
            }
        } else if (kw == "node") {
            std::string id, script;
            if (!(ls >> id >> script)) {
                error = "audiopipe line " + std::to_string(lineNo) + ": expected 'node <id> <script>'";
                return nullptr;
            }
            if (id == "INPUT" || id == "OUTPUT") {
                error = "audiopipe line " + std::to_string(lineNo) + ": reserved node name '" + id + "'";
                return nullptr;
            }
            if (nodeIndex.count(id)) {
                error = "audiopipe line " + std::to_string(lineNo) + ": duplicate node '" + id + "'";
                return nullptr;
            }
            if (nodeSpecs.size() >= kMaxPipelineNodes) {
                error = "audiopipe exceeds max node capacity (" + std::to_string(kMaxPipelineNodes) + ")";
                return nullptr;
            }
            fs::path resolved = fs::path(stripQuotes(script));
            if (resolved.is_relative() && !baseDir.empty())
                resolved = baseDir / resolved;
            nodeIndex[id] = nodeSpecs.size();
            nodeSpecs.push_back({id, resolved.string(), {}});
        } else if (kw == "connect") {
            std::string src, arrow, dst;
            if (!(ls >> src >> arrow >> dst) || arrow != "->") {
                error = "audiopipe line " + std::to_string(lineNo) + ": expected 'connect <src> -> <dst>'";
                return nullptr;
            }
            if (edges.size() >= kMaxPipelineEdges) {
                error = "audiopipe exceeds max edge capacity (" + std::to_string(kMaxPipelineEdges) + ")";
                return nullptr;
            }
            edges.push_back({src, dst});
        } else if (kw == "param") {
            std::string nodeId;
            std::uint32_t localId = 0;
            float val = 0.0f;
            if (!(ls >> nodeId >> localId >> val)) {
                error = "audiopipe line " + std::to_string(lineNo) + ": expected 'param <node> <id> <val>'";
                return nullptr;
            }
            auto it = nodeIndex.find(nodeId);
            if (it == nodeIndex.end()) {
                error = "audiopipe line " + std::to_string(lineNo) + ": unknown node '" + nodeId + "'";
                return nullptr;
            }
            nodeSpecs[it->second].default_overrides.push_back({localId, val});
        } else {
            error = "audiopipe line " + std::to_string(lineNo) + ": unknown directive '" + kw + "'";
            return nullptr;
        }
    }

    if (nodeSpecs.empty()) {
        error = "audiopipe defines no nodes";
        return nullptr;
    }

    // Build adjacency and validate DAG (Kahn's topological sort).
    const std::size_t n = nodeSpecs.size();
    std::vector<std::vector<std::size_t>> adj(n);
    std::vector<std::size_t> indeg(n, 0);
    std::vector<int> inputSrc(n, -2);   // -2 = unset, -1 = INPUT, >=0 = producer node index
    std::vector<bool> connectsToOutput(n, false);

    for (const auto& e : edges) {
        if (e.src == "INPUT") {
            auto dit = nodeIndex.find(e.dst);
            if (dit == nodeIndex.end()) {
                error = "audiopipe: connect INPUT -> unknown node '" + e.dst + "'";
                return nullptr;
            }
            inputSrc[dit->second] = -1;
        } else if (e.dst == "OUTPUT") {
            auto sit = nodeIndex.find(e.src);
            if (sit == nodeIndex.end()) {
                error = "audiopipe: connect unknown node '" + e.src + "' -> OUTPUT";
                return nullptr;
            }
            connectsToOutput[sit->second] = true;
        } else {
            auto sit = nodeIndex.find(e.src);
            auto dit = nodeIndex.find(e.dst);
            if (sit == nodeIndex.end() || dit == nodeIndex.end()) {
                error = "audiopipe: unknown node in edge '" + e.src + "' -> '" + e.dst + "'";
                return nullptr;
            }
            adj[sit->second].push_back(dit->second);
            ++indeg[dit->second];
            inputSrc[dit->second] = static_cast<int>(sit->second);
        }
    }

    std::queue<std::size_t> ready;
    for (std::size_t i = 0; i < n; ++i) {
        if (indeg[i] == 0) ready.push(i);
    }
    std::vector<std::size_t> topoOrder;
    topoOrder.reserve(n);
    while (!ready.empty()) {
        const std::size_t u = ready.front();
        ready.pop();
        topoOrder.push_back(u);
        for (std::size_t v : adj[u]) {
            if (--indeg[v] == 0) ready.push(v);
        }
    }
    if (topoOrder.size() != n) {
        error = "audiopipe contains a cycle (pipeline graph must be a DAG)";
        return nullptr;
    }

    // Map original node index -> output buffer slot (non-OUTPUT nodes get a dedicated buffer).
    std::vector<int> outBufForOrig(n, -1);
    std::size_t bufCount = 0;
    for (std::size_t origIdx : topoOrder) {
        if (!connectsToOutput[origIdx]) {
            outBufForOrig[origIdx] = static_cast<int>(bufCount++);
        }
    }

    auto plan = std::make_unique<ProcessPlan>();
    plan->is_pipeline = true;
    plan->meta.name = pipelineName;
    plan->meta.vendor = "Ember";
    plan->meta.version = "1.0.0";
    plan->meta.category = "Fx";
    plan->watched_files.push_back(pipePath);
    plan->allocateIntermediateBuffers(bufCount, maxBlockSize, maxChannels);

    for (std::size_t topoPos = 0; topoPos < topoOrder.size(); ++topoPos) {
        const std::size_t origIdx = topoOrder[topoPos];
        const auto& spec = nodeSpecs[origIdx];

        auto mod = std::make_unique<EmberModule>();
        std::string nodeErr;
        if (!mod->compileFile(spec.script_path, nodeErr)) {
            error = "pipeline node '" + spec.name + "' (" + spec.script_path + "): " + nodeErr;
            return nullptr;
        }
        plan->watched_files.push_back(spec.script_path);

        PipelineNodePlan node;
        node.name = spec.name;
        node.script_path = spec.script_path;
        node.output_buffer_index = outBufForOrig[origIdx];
        if (inputSrc[origIdx] == -1) {
            node.input_buffer_index = -1;
        } else if (inputSrc[origIdx] >= 0) {
            node.input_buffer_index = outBufForOrig[static_cast<std::size_t>(inputSrc[origIdx])];
        } else {
            node.input_buffer_index = -1;
        }

        node.param_offset = plan->params.size();
        for (std::size_t pi = 0; pi < mod->declared_params.size(); ++pi) {
            if (plan->params.size() >= kMaxPipelineParams) break;
            ParamSpec ps = mod->declared_params[pi];
            for (const auto& ov : spec.default_overrides) {
                if (ov.first == ps.local_param_id) {
                    ps.default_value = std::clamp(ov.second, ps.min_value, ps.max_value);
                }
            }
            ps.title = spec.name + "." + ps.title;
            ps.id = static_cast<std::uint32_t>(plan->params.size());
            ps.node_index = topoPos;
            ps.local_param_id = static_cast<std::uint32_t>(pi);
            plan->params.push_back(std::move(ps));
        }
        if (mod->meta.has_sidechain) plan->meta.has_sidechain = true;
        node.param_count = plan->params.size() - node.param_offset;
        node.module = std::move(mod);
        plan->nodes.push_back(std::move(node));
    }

    return plan;
}

std::unique_ptr<ProcessPlan> ProcessPlan::compileFromPath(
    const std::string& path, const std::string& source,
    std::size_t maxBlockSize, std::size_t maxChannels, std::string& error) {
    if (isPipelinePath(path)) {
        return compilePipeline(source, path, maxBlockSize, maxChannels, error);
    }
    return compileSingleScript(source, path, maxBlockSize, maxChannels, error);
}

bool ProcessPlan::supportsF64() const noexcept {
    if (nodes.empty()) return false;
    for (const auto& n : nodes) {
        if (!n.module || !n.module->process_f64) return false;
    }
    return true;
}

std::uint32_t ProcessPlan::computeLatencySamples(bool onAudioThread) noexcept {
    std::uint64_t total = 0;
    for (auto& n : nodes) {
        if (!n.module || !n.module->get_latency) continue;
        std::int64_t val = 0;
        auto& ctx = onAudioThread ? n.module->audio_context : n.module->report_context;
        if (n.module->callReport(ctx, n.module->get_latency, val) && val > 0) {
            total += static_cast<std::uint64_t>(val);
        }
    }
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(total, 0xFFFFFFFFULL));
}

std::uint32_t ProcessPlan::computeTailSamples(bool onAudioThread) noexcept {
    std::uint64_t total = 0;
    for (auto& n : nodes) {
        if (!n.module || !n.module->get_tail) continue;
        std::int64_t val = 0;
        auto& ctx = onAudioThread ? n.module->audio_context : n.module->report_context;
        if (n.module->callReport(ctx, n.module->get_tail, val) && val > 0) {
            total += static_cast<std::uint64_t>(val);
        }
    }
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(total, 0xFFFFFFFFULL));
}

bool ProcessPlan::processF32(const ember::ext_audio::AudioContext& hostCtx,
                             std::int64_t frames,
                             const float* paramValues, std::size_t paramCount) noexcept {
    if (nodes.empty()) return false;

    // Fast path: 1-node plan with direct host buffers.
    if (nodes.size() == 1 && nodes[0].input_buffer_index == -1 &&
        nodes[0].output_buffer_index == -1) {
        auto& node = nodes[0];
        if (!node.module || !node.module->process_f32) return false;
        return node.module->callProcess(node.module->process_f32,
                                        reinterpret_cast<std::int64_t>(&hostCtx), frames);
    }

    if (frames > static_cast<std::int64_t>(max_block_size)) return false;

    const auto* hostChanges = reinterpret_cast<const ember::ext_audio::ParameterChange*>(
        hostCtx.parameter_changes_ptr);

    for (std::size_t ni = 0; ni < nodes.size(); ++ni) {
        auto& node = nodes[ni];
        if (!node.module || !node.module->process_f32) return false;

        ember::ext_audio::AudioContext nodeCtx = hostCtx;
        nodeCtx.block_size = frames;
        nodeCtx.sample_precision = 32;

        if (node.input_buffer_index >= 0) {
            const std::size_t bi = static_cast<std::size_t>(node.input_buffer_index);
            nodeCtx.input_buffer_ptr = reinterpret_cast<std::int64_t>(
                ptrs_f32_.data() + bi * max_channels);
            nodeCtx.num_input_channels = std::min<std::int64_t>(
                hostCtx.num_output_channels, static_cast<std::int64_t>(max_channels));
        }
        if (node.output_buffer_index >= 0) {
            const std::size_t bi = static_cast<std::size_t>(node.output_buffer_index);
            nodeCtx.output_buffer_ptr = reinterpret_cast<std::int64_t>(
                ptrs_f32_.data() + bi * max_channels);
            nodeCtx.num_output_channels = std::min<std::int64_t>(
                hostCtx.num_output_channels, static_cast<std::int64_t>(max_channels));
        }

        if (paramValues && node.param_offset < paramCount) {
            nodeCtx.parameter_values_ptr = reinterpret_cast<std::int64_t>(
                paramValues + node.param_offset);
            nodeCtx.parameter_count = static_cast<std::int64_t>(
                std::min(node.param_count, paramCount - node.param_offset));
        } else {
            nodeCtx.parameter_values_ptr = 0;
            nodeCtx.parameter_count = 0;
        }

        std::size_t localCount = 0;
        if (hostChanges && hostCtx.parameter_change_count > 0 && node.param_count > 0) {
            for (std::int64_t ci = 0;
                 ci < hostCtx.parameter_change_count && localCount < node.local_changes.size();
                 ++ci) {
                const auto& ch = hostChanges[ci];
                if (ch.param_id >= static_cast<std::int64_t>(node.param_offset) &&
                    ch.param_id < static_cast<std::int64_t>(node.param_offset + node.param_count)) {
                    auto mapped = ch;
                    mapped.param_id -= static_cast<std::int64_t>(node.param_offset);
                    node.local_changes[localCount++] = mapped;
                }
            }
        }
        nodeCtx.parameter_change_count = static_cast<std::int64_t>(localCount);
        nodeCtx.parameter_changes_ptr = localCount > 0
            ? reinterpret_cast<std::int64_t>(node.local_changes.data()) : 0;

        if (ni + 1 < nodes.size()) {
            nodeCtx.output_event_capacity = 0;
            nodeCtx.output_events_ptr = 0;
        }

        if (!node.module->callProcess(node.module->process_f32,
                                      reinterpret_cast<std::int64_t>(&nodeCtx), frames)) {
            return false;
        }
    }
    return true;
}

bool ProcessPlan::processF64(const ember::ext_audio::AudioContext& hostCtx,
                             std::int64_t frames,
                             const float* paramValues, std::size_t paramCount) noexcept {
    if (nodes.empty()) return false;

    if (nodes.size() == 1 && nodes[0].input_buffer_index == -1 &&
        nodes[0].output_buffer_index == -1) {
        auto& node = nodes[0];
        if (!node.module || !node.module->process_f64) return false;
        return node.module->callProcess(node.module->process_f64,
                                        reinterpret_cast<std::int64_t>(&hostCtx), frames);
    }

    if (frames > static_cast<std::int64_t>(max_block_size)) return false;

    const auto* hostChanges = reinterpret_cast<const ember::ext_audio::ParameterChange*>(
        hostCtx.parameter_changes_ptr);

    for (std::size_t ni = 0; ni < nodes.size(); ++ni) {
        auto& node = nodes[ni];
        if (!node.module || !node.module->process_f64) return false;

        ember::ext_audio::AudioContext nodeCtx = hostCtx;
        nodeCtx.block_size = frames;
        nodeCtx.sample_precision = 64;

        if (node.input_buffer_index >= 0) {
            const std::size_t bi = static_cast<std::size_t>(node.input_buffer_index);
            nodeCtx.input_buffer_ptr = reinterpret_cast<std::int64_t>(
                ptrs_f64_.data() + bi * max_channels);
            nodeCtx.num_input_channels = std::min<std::int64_t>(
                hostCtx.num_output_channels, static_cast<std::int64_t>(max_channels));
        }
        if (node.output_buffer_index >= 0) {
            const std::size_t bi = static_cast<std::size_t>(node.output_buffer_index);
            nodeCtx.output_buffer_ptr = reinterpret_cast<std::int64_t>(
                ptrs_f64_.data() + bi * max_channels);
            nodeCtx.num_output_channels = std::min<std::int64_t>(
                hostCtx.num_output_channels, static_cast<std::int64_t>(max_channels));
        }

        if (paramValues && node.param_offset < paramCount) {
            nodeCtx.parameter_values_ptr = reinterpret_cast<std::int64_t>(
                paramValues + node.param_offset);
            nodeCtx.parameter_count = static_cast<std::int64_t>(
                std::min(node.param_count, paramCount - node.param_offset));
        } else {
            nodeCtx.parameter_values_ptr = 0;
            nodeCtx.parameter_count = 0;
        }

        std::size_t localCount = 0;
        if (hostChanges && hostCtx.parameter_change_count > 0 && node.param_count > 0) {
            for (std::int64_t ci = 0;
                 ci < hostCtx.parameter_change_count && localCount < node.local_changes.size();
                 ++ci) {
                const auto& ch = hostChanges[ci];
                if (ch.param_id >= static_cast<std::int64_t>(node.param_offset) &&
                    ch.param_id < static_cast<std::int64_t>(node.param_offset + node.param_count)) {
                    auto mapped = ch;
                    mapped.param_id -= static_cast<std::int64_t>(node.param_offset);
                    node.local_changes[localCount++] = mapped;
                }
            }
        }
        nodeCtx.parameter_change_count = static_cast<std::int64_t>(localCount);
        nodeCtx.parameter_changes_ptr = localCount > 0
            ? reinterpret_cast<std::int64_t>(node.local_changes.data()) : 0;

        if (!node.module->callProcess(node.module->process_f64,
                                      reinterpret_cast<std::int64_t>(&nodeCtx), frames)) {
            return false;
        }
    }
    return true;
}

const PipelineNodePlan* ProcessPlan::findNodeByName(const std::string& name) const noexcept {
    for (const auto& n : nodes) {
        if (n.name == name) return &n;
    }
    return nullptr;
}

PipelineNodePlan* ProcessPlan::findNodeByName(const std::string& name) noexcept {
    for (auto& n : nodes) {
        if (n.name == name) return &n;
    }
    return nullptr;
}

bool ProcessPlan::migrateStateFrom(ProcessPlan& oldPlan, void* scratch,
                                   std::size_t scratchCap) noexcept {
    ember::ext_audio::ScopedStateScratch scopedScratch(scratch, scratchCap);
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto& dst = nodes[i];
        if (!dst.module || !dst.module->load_state) continue;

        PipelineNodePlan* src = oldPlan.findNodeByName(dst.name);
        if (!src && i < oldPlan.nodes.size()) src = &oldPlan.nodes[i];
        if (!src || !src->module || !src->module->save_state) continue;

        std::int64_t statePtr = 0;
        std::int64_t stateLen = 0;
        std::int64_t descAddr = 0;
        if (src->module->callSaveState(src->module->audio_context, descAddr)) {
            const auto* desc = reinterpret_cast<const ember::ext_audio::StateBufferDescriptor*>(descAddr);
            if (desc && desc->data && desc->size > 0 &&
                desc->size <= static_cast<std::int64_t>(kMaxScriptStateBytes)) {
                statePtr = desc->data;
                stateLen = desc->size;
            }
        }
        if (statePtr != 0 && stateLen > 0) {
            if (!dst.module->callLoadState(dst.module->audio_context, statePtr, stateLen)) {
                // load_state trapped: abort swap so oldPlan stays active!
                return false;
            }
        }
    }
    return true;
}

} // namespace EmberVst3
