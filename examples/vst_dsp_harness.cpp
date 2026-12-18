// Headless DSP validation for the Ember VST3 wrapper.
// Tests:
//   1. Legacy Phase 2 headless gain_plugin.ember & delay_plugin.ember scripts
//   2. All 5 reference VST3 plugins (gain, panner, biquad filter, circular delay,
//      MIDI synth) vs C++ reference implementations
//   3. 3-node typed AudioPipeline (channel_strip.audiopipe: gain -> filter -> delay)
//      vs C++ reference chain + cycle rejection validation
//   4. Block-partition invariance across {1, 16, 64, 128, 256, 512, 1024}
//   5. Full compile + @realtime sema + signature verification of all 13 *_vst.ember plugins
#include "audio_pipeline.hpp"

#include "binding_builder.hpp"
#include "codegen.hpp"
#include "dispatch_table.hpp"
#include "engine.hpp"
#include "ext_audio.hpp"
#include "ext_math.hpp"
#include "globals.hpp"
#include "jit_memory.hpp"
#include "lexer.hpp"
#include "lifecycle.hpp"
#include "parser.hpp"
#include "diag_util.hpp"
#include "sema.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

int64_t n_delay_buffer();
int64_t n_delay_size();

struct LegacyModule {
    ember::Program program;
    std::unordered_map<std::string, int> slots;
    std::unordered_map<std::string, ember::NativeSig> natives;
    ember::StructLayoutTable layouts;
    ember::GlobalsBlock globals;
    std::vector<uint8_t> global_storage;
    std::unique_ptr<ember::DispatchTable> dispatch;
    std::vector<uint8_t> fn_allowlist;
    std::vector<ember::CompiledFn> functions;

    ~LegacyModule() {
        for (auto& fn : functions) {
            if (fn.exec) ember::free_executable(fn.exec);
        }
    }

    void* entry(const std::string& name) const {
        const auto it = slots.find(name);
        return it == slots.end() ? nullptr : dispatch->get(it->second);
    }
};

std::string read_file(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    std::stringstream text;
    if (file) text << file.rdbuf();
    return text.str();
}

std::unique_ptr<LegacyModule> compile_legacy_dsp(const char* path) {
    const std::string source = read_file(path);
    if (source.empty()) {
        std::fprintf(stderr, "DSP harness: cannot read %s\n", path);
        return nullptr;
    }

    ember::SourceMap smap;  // no imports: identity map
    smap.files.push_back(path);
    auto lexed = ember::tokenize(source, path);
    if (!lexed.ok) {
        std::fprintf(stderr, "DSP harness: lex failed for %s: %s\n", path,
                     ember::format_diag(smap, lexed.err_line, lexed.err_col, lexed.error).c_str());
        return nullptr;
    }
    auto parsed = ember::parse(std::move(lexed.toks));
    if (!parsed.ok) {
        std::fprintf(stderr, "DSP harness: parse failed for %s: %s\n", path,
                     ember::parse_diag_text(smap, parsed).c_str());
        return nullptr;
    }

    auto module = std::make_unique<LegacyModule>();
    module->program = std::move(parsed.program);
    module->slots = ember::assign_script_slots(module->program);

    ember::ext_audio::register_natives(module->natives);
    ember::BindingBuilder state_bindings;
    state_bindings.add("delay_buffer", ember::type_i64(), {},
                       reinterpret_cast<void*>(&n_delay_buffer));
    state_bindings.add("delay_size", ember::type_i64(), {},
                       reinterpret_cast<void*>(&n_delay_size));
    auto state_table = state_bindings.build();
    for (auto& item : state_table.natives)
        module->natives[item.first] = std::move(item.second);
    module->layouts = ember::build_struct_layouts(module->program);
    module->program.string_xor_key = 0;
    auto checked = ember::sema(module->program, module->natives, module->slots,
                               ember::PERM_FFI, nullptr, &module->layouts);
    if (!checked.ok) {
        std::fprintf(stderr, "DSP harness: sema failed for %s (%zu errors):\n",
                     path, checked.errors.size());
        for (const auto& error : checked.errors)
            std::fprintf(stderr, "  %s\n", ember::format_diag(smap, error.line, error.col, error.msg).c_str());
        return nullptr;
    }

    ember::HostGlobalsLayout layout;
    std::string error;
    if (!ember::compute_host_globals_layout(module->program, module->layouts, layout, &error)) {
        std::fprintf(stderr, "DSP harness: %s: %s\n", path, error.c_str());
        return nullptr;
    }
    module->global_storage.assign(size_t(layout.total_size), 0);
    module->globals.base = reinterpret_cast<int64_t>(module->global_storage.data());
    if (!ember::register_host_globals(module->program, layout, module->globals, &error)) {
        std::fprintf(stderr, "DSP harness: %s: %s\n", path, error.c_str());
        return nullptr;
    }
    {
        ember::GlobalInitCtx init{module->global_storage, module->globals.index,
                                  module->globals.types};
        init.offsets = &module->globals.offsets;
        init.sizes = &module->globals.sizes;
        init.backing_offsets = &layout.backing_offsets;
        init.structs = &module->layouts;
        ember::eval_global_initializers(module->program, init);
    }
    ember::g_globals_for_codegen = nullptr;
    module->dispatch = std::make_unique<ember::DispatchTable>(module->program.funcs.size());

    ember::CodeGenCtx context;
    context.globals_base = module->globals.base;
    context.globals_index = &module->globals.index;
    context.globals_types = &module->globals.types;
    context.globals_offsets = &module->globals.offsets;
    context.dispatch_base = reinterpret_cast<int64_t>(module->dispatch->base());
    context.natives = &module->natives;
    context.script_slots = &module->slots;
    context.structs = &module->layouts;
    module->fn_allowlist = ember::build_fn_allowlist(module->slots,
                                                     static_cast<int>(module->slots.size()));
    context.fn_allowlist_base = reinterpret_cast<int64_t>(module->fn_allowlist.data());
    context.fn_slot_count = static_cast<int64_t>(module->slots.size());

    for (auto& fn : module->program.funcs) {
        ember::CompiledFn compiled = ember::compile_func(fn, context);
        if (!ember::finalize(compiled)) {
            std::fprintf(stderr, "DSP harness: executable allocation failed for %s\n",
                         fn.name.c_str());
            return nullptr;
        }
        module->dispatch->set(fn.slot, compiled.entry);
        module->functions.push_back(std::move(compiled));
    }
    return module;
}

using GainProcess = void (*)(int64_t, int64_t);
using DelayProcess = int64_t (*)(int64_t, int64_t, int64_t, int64_t);

int64_t ptr_i64(float* ptr) { return reinterpret_cast<int64_t>(ptr); }

constexpr int64_t kFrames = 1024;
constexpr int64_t kChannels = 2;
constexpr int64_t kDelaySamples = 137;
constexpr int64_t kSampleRate = 48000;
const std::vector<int64_t> kBlockSizes = {1, 16, 64, 128, 256, 512, 1024};

int64_t g_delay_samples = kDelaySamples;
float* g_delay_buffer = nullptr;

int64_t n_delay_buffer() { return reinterpret_cast<int64_t>(g_delay_buffer); }
int64_t n_delay_size() { return g_delay_samples; }

std::vector<float> make_input(int64_t channels = kChannels) {
    std::vector<float> input(static_cast<size_t>(kFrames * channels), 0.0f);
    constexpr double pi = 3.1415926535897932384626433832795;
    for (int64_t channel = 0; channel < channels; ++channel) {
        for (int64_t frame = 0; frame < kFrames; ++frame) {
            const double phase = 2.0 * pi * (220.0 + 110.0 * double(channel)) *
                                 double(frame) / double(kSampleRate);
            const double scale = 0.8 / double(channel + 1);
            input[size_t(channel * kFrames + frame)] = float(std::sin(phase) * scale);
        }
    }
    return input;
}

bool bit_equal(const std::vector<float>& lhs, const std::vector<float>& rhs) {
    return lhs.size() == rhs.size() &&
           std::memcmp(lhs.data(), rhs.data(), lhs.size() * sizeof(float)) == 0;
}

float max_abs_diff(const std::vector<float>& lhs, const std::vector<float>& rhs) {
    if (lhs.size() != rhs.size()) return 1e9f;
    float worst = 0.0f;
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (!std::isfinite(lhs[i]) || !std::isfinite(rhs[i])) return 1e9f;
        worst = std::max(worst, std::fabs(lhs[i] - rhs[i]));
    }
    return worst;
}

// ============================================================================
// C++ Reference DSP implementations
// ============================================================================

std::vector<float> ref_gain(
    const std::vector<float>& input, int64_t channels, float initialGain,
    const std::vector<ember::ext_audio::ParameterChange>& changes = {}) {
    std::vector<float> output(input.size());
    float gain = initialGain;
    size_t ci = 0;
    for (int64_t frame = 0; frame < kFrames; ++frame) {
        while (ci < changes.size() && changes[ci].sample_offset <= frame) {
            if (changes[ci].param_id == 0) gain = changes[ci].value;
            ++ci;
        }
        for (int64_t ch = 0; ch < channels; ++ch) {
            const size_t idx = size_t(ch * kFrames + frame);
            output[idx] = input[idx] * gain;
        }
    }
    return output;
}

std::vector<float> ref_panner(const std::vector<float>& input, float pan) {
    std::vector<float> output(input.size(), 0.0f);
    const float p = std::clamp(pan, 0.0f, 1.0f);
    const float angle = p * 1.5707963267948966f;
    const float lg = std::cos(angle);
    const float rg = std::sin(angle);
    for (int64_t i = 0; i < kFrames; ++i) {
        const float mono = (input[size_t(i)] + input[size_t(kFrames + i)]) * 0.5f;
        output[size_t(i)] = mono * lg;
        output[size_t(kFrames + i)] = mono * rg;
    }
    return output;
}

std::vector<float> ref_biquad_filter(const std::vector<float>& input,
                                     float cutoff, float q) {
    std::vector<float> output(input.size(), 0.0f);
    std::array<float, 8> z1 {}, z2 {};
    const float maxCutoff = float(kSampleRate) * 0.45f;
    const float c = std::clamp(cutoff, 20.0f, maxCutoff);
    const float qv = std::clamp(q, 0.1f, 10.0f);
    const float w0 = 6.283185307179586f * c / float(kSampleRate);
    const float cw = std::cos(w0);
    const float sw = std::sin(w0);
    const float alpha = sw / (2.0f * qv);
    const float inv_a0 = 1.0f / (1.0f + alpha);
    const float nb0 = ((1.0f - cw) * 0.5f) * inv_a0;
    const float nb1 = (1.0f - cw) * inv_a0;
    const float nb2 = nb0;
    const float na1 = (-2.0f * cw) * inv_a0;
    const float na2 = (1.0f - alpha) * inv_a0;

    for (int64_t i = 0; i < kFrames; ++i) {
        for (int64_t ch = 0; ch < kChannels; ++ch) {
            const float x = input[size_t(ch * kFrames + i)];
            const float y = nb0 * x + z1[size_t(ch)];
            z1[size_t(ch)] = nb1 * x - na1 * y + z2[size_t(ch)];
            z2[size_t(ch)] = nb2 * x - na2 * y;
            output[size_t(ch * kFrames + i)] = y;
        }
    }
    return output;
}

std::vector<float> ref_circular_delay(const std::vector<float>& input,
                                      int64_t delaySamples, float fb, float mix) {
    std::vector<float> output(input.size(), 0.0f);
    std::vector<float> dl(96000, 0.0f), dr(96000, 0.0f);
    int64_t pos = 0;
    const float dry = 1.0f - mix;
    for (int64_t i = 0; i < kFrames; ++i) {
        int64_t rpos = pos - delaySamples;
        if (rpos < 0) rpos += 96000;
        const float inL = input[size_t(i)];
        const float delL = dl[size_t(rpos)];
        dl[size_t(pos)] = inL + delL * fb;
        output[size_t(i)] = inL * dry + delL * mix;

        const float inR = input[size_t(kFrames + i)];
        const float delR = dr[size_t(rpos)];
        dr[size_t(pos)] = inR + delR * fb;
        output[size_t(kFrames + i)] = inR * dry + delR * mix;

        pos = (pos + 1) % 96000;
    }
    return output;
}

std::vector<float> ref_synth(const std::vector<ember::ext_audio::AudioEvent>& events,
                             float masterVol) {
    std::vector<float> output(size_t(kFrames * kChannels), 0.0f);
    double phase = 0.0, freq = 440.0, env = 0.0, velGain = 1.0, ccVol = 1.0;
    int64_t stage = 0, activeNote = -1;
    size_t ei = 0;
    for (int64_t f = 0; f < kFrames; ++f) {
        while (ei < events.size() && events[ei].sample_offset <= f) {
            const auto& e = events[ei++];
            if (e.type == 0 && e.velocity > 0) {
                activeNote = e.note;
                velGain = double(e.velocity) / 127.0;
                freq = 440.0 * std::pow(2.0, (double(e.note) - 69.0) / 12.0);
                stage = 1;
            } else if ((e.type == 1 && e.note == activeNote) ||
                       (e.type == 0 && e.velocity == 0 && e.note == activeNote)) {
                stage = 4;
            } else if (e.type == 3) {
                if (e.note == 7) ccVol = double(e.velocity) / 127.0;
                else if (e.note == 123) stage = 4;
            }
        }
        if (stage == 1) {
            env += 1.0 / (double(kSampleRate) * 0.010);
            if (env >= 1.0) { env = 1.0; stage = 2; }
        } else if (stage == 2) {
            env -= 0.3 / (double(kSampleRate) * 0.080);
            if (env <= 0.7) { env = 0.7; stage = 3; }
        } else if (stage == 4) {
            env -= 1.0 / (double(kSampleRate) * 0.250);
            if (env <= 0.0) { env = 0.0; stage = 0; activeNote = -1; }
        }
        const float sample = static_cast<float>(
            std::sin(phase) * env * velGain * ccVol * double(masterVol) * 0.40);
        for (int64_t ch = 0; ch < kChannels; ++ch)
            output[size_t(ch * kFrames + f)] = sample;
        phase += 6.283185307179586 * freq / double(kSampleRate);
        if (phase >= 6.283185307179586) phase -= 6.283185307179586;
    }
    return output;
}

// Run a compiled ProcessPlan across kFrames in chunks of blockSize.
std::vector<float> run_plan(
    EmberVst3::ProcessPlan& plan,
    const std::vector<float>& input,
    std::vector<float> params,
    int64_t blockSize,
    const std::vector<ember::ext_audio::ParameterChange>& changes = {},
    const std::vector<ember::ext_audio::AudioEvent>& events = {}) {
    std::vector<float> output(size_t(kFrames * kChannels), 0.0f);
    std::array<float*, 2> inPtrs {}, outPtrs {};
    size_t nextChange = 0;
    size_t nextEvent = 0;

    for (int64_t offset = 0; offset < kFrames; offset += blockSize) {
        const int64_t frames = std::min(blockSize, kFrames - offset);
        for (int64_t ch = 0; ch < kChannels; ++ch) {
            inPtrs[size_t(ch)] = const_cast<float*>(input.data()) + ch * kFrames + offset;
            outPtrs[size_t(ch)] = output.data() + ch * kFrames + offset;
        }

        std::vector<ember::ext_audio::ParameterChange> blockChanges;
        while (nextChange < changes.size() && changes[nextChange].sample_offset < offset + frames) {
            auto c = changes[nextChange++];
            if (c.sample_offset >= offset) {
                c.sample_offset -= offset;
                blockChanges.push_back(c);
            }
        }
        std::vector<ember::ext_audio::AudioEvent> blockEvents;
        while (nextEvent < events.size() && events[nextEvent].sample_offset < offset + frames) {
            auto e = events[nextEvent++];
            if (e.sample_offset >= offset) {
                e.sample_offset -= offset;
                blockEvents.push_back(e);
            }
        }

        ember::ext_audio::AudioContext ctx;
        ctx.sample_rate = kSampleRate;
        ctx.block_size = frames;
        ctx.num_input_channels = kChannels;
        ctx.num_output_channels = kChannels;
        ctx.input_buffer_ptr = reinterpret_cast<int64_t>(inPtrs.data());
        ctx.output_buffer_ptr = reinterpret_cast<int64_t>(outPtrs.data());
        ctx.sample_precision = 32;
        ctx.parameter_count = static_cast<int64_t>(params.size());
        ctx.parameter_values_ptr = reinterpret_cast<int64_t>(params.data());
        ctx.parameter_change_count = static_cast<int64_t>(blockChanges.size());
        ctx.parameter_changes_ptr = blockChanges.empty() ? 0 : reinterpret_cast<int64_t>(blockChanges.data());
        ctx.event_count = static_cast<int64_t>(blockEvents.size());
        ctx.events_ptr = blockEvents.empty() ? 0 : reinterpret_cast<int64_t>(blockEvents.data());

        if (!plan.processF32(ctx, frames, params.data(), params.size())) {
            for (const auto& n : plan.nodes) {
                if (n.module && n.module->process_context.last_trap != ember::TrapReason::None) {
                    std::fprintf(stderr, "DSP harness: node '%s' trapped: %s (budget=%lld)\n",
                                 n.name.c_str(),
                                 ember::trap_reason_str(n.module->process_context.last_trap),
                                 static_cast<long long>(n.module->process_context.budget_remaining));
                }
            }
            std::fprintf(stderr, "DSP harness: ProcessPlan::processF32 failed!\n");
            return {};
        }
        for (const auto& c : blockChanges) {
            if (c.param_id >= 0 && size_t(c.param_id) < params.size())
                params[size_t(c.param_id)] = c.value;
        }
    }
    return output;
}

// Legacy harness helpers
std::vector<float> run_legacy_gain(
    GainProcess process, const std::vector<float>& input, int64_t channels, int64_t blockSize,
    const std::vector<ember::ext_audio::ParameterChange>& changes = {}) {
    std::vector<float> output(input.size(), 0.0f);
    std::vector<float*> inPtrs(static_cast<size_t>(channels));
    std::vector<float*> outPtrs(static_cast<size_t>(channels));
    float parameterValues[] = {0.5f};
    size_t nextChange = 0;

    for (int64_t offset = 0; offset < kFrames; offset += blockSize) {
        const int64_t frames = std::min(blockSize, kFrames - offset);
        for (int64_t ch = 0; ch < channels; ++ch) {
            inPtrs[size_t(ch)] = const_cast<float*>(input.data()) + ch * kFrames + offset;
            outPtrs[size_t(ch)] = output.data() + ch * kFrames + offset;
        }
        std::vector<ember::ext_audio::ParameterChange> blockChanges;
        while (nextChange < changes.size() && changes[nextChange].sample_offset < offset + frames) {
            auto c = changes[nextChange++];
            if (c.sample_offset >= offset) {
                c.sample_offset -= offset;
                blockChanges.push_back(c);
            }
        }
        ember::ext_audio::AudioContext ctx;
        ctx.sample_rate = kSampleRate;
        ctx.block_size = frames;
        ctx.num_input_channels = channels;
        ctx.num_output_channels = channels;
        ctx.input_buffer_ptr = reinterpret_cast<int64_t>(inPtrs.data());
        ctx.output_buffer_ptr = reinterpret_cast<int64_t>(outPtrs.data());
        ctx.parameter_count = 1;
        ctx.parameter_values_ptr = reinterpret_cast<int64_t>(parameterValues);
        ctx.parameter_change_count = static_cast<int64_t>(blockChanges.size());
        ctx.parameter_changes_ptr = reinterpret_cast<int64_t>(blockChanges.data());
        process(reinterpret_cast<int64_t>(&ctx), frames);
        if (!blockChanges.empty()) parameterValues[0] = blockChanges.back().value;
    }
    return output;
}

std::vector<float> ref_legacy_delay(const std::vector<float>& input) {
    std::vector<float> output(input.size(), 0.0f);
    for (int64_t ch = 0; ch < kChannels; ++ch) {
        std::vector<float> delay(size_t(kDelaySamples), 0.0f);
        int64_t pos = 0;
        const int64_t base = ch * kFrames;
        for (int64_t i = 0; i < kFrames; ++i) {
            const float sample = input[size_t(base + i)];
            const float delayed = delay[size_t(pos)];
            delay[size_t(pos)] = sample;
            output[size_t(base + i)] = sample + delayed * 0.5f;
            pos = (pos + 1) % kDelaySamples;
        }
    }
    return output;
}

std::vector<float> run_legacy_delay(DelayProcess process, const std::vector<float>& input,
                                    int64_t blockSize) {
    std::vector<float> output(input.size(), 0.0f);
    for (int64_t ch = 0; ch < kChannels; ++ch) {
        std::vector<float> delay(size_t(kDelaySamples), 0.0f);
        int64_t pos = 0;
        const int64_t base = ch * kFrames;
        for (int64_t offset = 0; offset < kFrames; offset += blockSize) {
            const int64_t frames = std::min(blockSize, kFrames - offset);
            g_delay_buffer = delay.data();
            pos = process(ptr_i64(const_cast<float*>(input.data()) + base + offset),
                          ptr_i64(output.data() + base + offset), frames, pos);
        }
    }
    return output;
}

} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 3) {
        std::fprintf(stderr, "usage: vst_dsp_harness <gain_plugin.ember> <delay_plugin.ember> [vst3_wrapper_dir]\n");
        return 2;
    }

    int failures = 0;
    const std::vector<float> input = make_input();

    // ---- 1. Legacy Phase 2 headless gain/delay scripts ----
    {
        auto gainMod = compile_legacy_dsp(argv[1]);
        auto delayMod = compile_legacy_dsp(argv[2]);
        if (!gainMod || !delayMod) return 1;
        auto gain = reinterpret_cast<GainProcess>(gainMod->entry("process"));
        auto delay = reinterpret_cast<DelayProcess>(delayMod->entry("process_host"));
        if (!gain || !delay || !delayMod->entry("process")) {
            std::fprintf(stderr, "DSP harness: legacy entry point missing\n");
            return 1;
        }
        const auto gainRef = ref_gain(input, kChannels, 0.5f);
        const auto delayRef = ref_legacy_delay(input);
        for (int64_t block : kBlockSizes) {
            const auto gOut = run_legacy_gain(gain, input, kChannels, block);
            const auto dOut = run_legacy_delay(delay, input, block);
            const bool gOk = bit_equal(gOut, gainRef);
            const bool dOk = max_abs_diff(dOut, delayRef) <= 1.0e-6f;
            if (!gOk || !dOk) ++failures;
        }
        std::printf("[%s] legacy gain/delay scripts across 7 block sizes\n",
                    failures == 0 ? "PASS" : "FAIL");
    }

    if (argc < 4) {
        std::printf("\nheadless DSP harness: %s\n", failures == 0 ? "PASS" : "FAIL");
        return failures == 0 ? 0 : 1;
    }

    namespace fs = std::filesystem;
    const fs::path vstDir = fs::path(argv[3]);

    // ---- 2. All 5 Reference VST3 Plugins + Block-Partition Invariance ----
    auto testSinglePlugin = [&](const char* label, const std::string& filename,
                                const std::vector<float>& params,
                                const std::vector<float>& expected,
                                float tol, bool requireBitExact,
                                const std::vector<ember::ext_audio::ParameterChange>& changes = {},
                                const std::vector<ember::ext_audio::AudioEvent>& events = {}) {
        const std::string path = (vstDir / filename).string();
        const std::string src = read_file(path);
        std::vector<float> canonical;
        bool allOk = true;
        float worstErr = 0.0f;
        for (int64_t block : kBlockSizes) {
            std::string err;
            auto plan = EmberVst3::ProcessPlan::compileSingleScript(src, path, 1024, 2, err);
            if (!plan) {
                std::fprintf(stderr, "[FAIL] %s: compile failed: %s\n", label, err.c_str());
                ++failures;
                return;
            }
            const auto actual = run_plan(*plan, input, params, block, changes, events);
            if (canonical.empty()) canonical = actual;
            const float errRef = max_abs_diff(actual, expected);
            const float errCanon = max_abs_diff(actual, canonical);
            worstErr = std::max({worstErr, errRef, errCanon});
            const bool ok = requireBitExact
                ? (bit_equal(actual, expected) && bit_equal(actual, canonical))
                : (errRef <= tol && errCanon <= tol);
            if (!ok) {
                std::fprintf(stderr, "  [FAIL] %s block=%lld errRef=%.8g errCanon=%.8g\n",
                             label, static_cast<long long>(block), errRef, errCanon);
                allOk = false;
            }
        }
        std::printf("[%s] reference %-18s (7 block sizes, max_diff=%.3g)\n",
                    allOk ? "PASS" : "FAIL", label, worstErr);
        if (!allOk) ++failures;
    };

    // 2a. gain_vst.ember (bit exact + sample-accurate automation)
    {
        const std::vector<ember::ext_audio::ParameterChange> autoChanges = {
            {0, 0, 0.25f}, {0, 127, 1.0f}, {0, 512, 1.5f}, {0, 901, 0.4f}};
        const auto expected = ref_gain(input, kChannels, 1.0f, autoChanges);
        testSinglePlugin("gain_vst", "gain_vst.ember", {1.0f}, expected, 0.0f, true, autoChanges);
    }

    // 2b. panner_vst.ember (equal-power pan = 0.3, tol 1e-5)
    {
        const auto expected = ref_panner(input, 0.3f);
        testSinglePlugin("panner_vst", "panner_vst.ember", {0.3f}, expected, 1.0e-5f, false);
    }

    // 2c. filter_vst.ember (biquad TDF-II lowpass cutoff=1800Hz, Q=0.8, tol 1e-5)
    {
        const auto expected = ref_biquad_filter(input, 1800.0f, 0.8f);
        testSinglePlugin("filter_vst", "filter_vst.ember", {1800.0f, 0.8f}, expected, 1.0e-5f, false);
    }

    // 2d. delay_vst.ember (circular delay 64 samples, fb=0.35, mix=0.5; allow 1e-6 for ARM64 Clang FMA contraction in C++ ref, while block invariance stays exact)
    {
        const auto expected = ref_circular_delay(input, 64, 0.35f, 0.5f);
        testSinglePlugin("delay_vst", "delay_vst.ember", {64.0f, 0.35f, 0.5f}, expected, 1.0e-6f, false);
    }

    // 2e. synth_vst.ember (MIDI NoteOn A4 @ 10, CC7 @ 200, NoteOff @ 600, tol 1e-5)
    {
        const std::vector<ember::ext_audio::AudioEvent> midi = {
            {ember::ext_audio::kNoteOn, 0, 69, 100, 10},
            {ember::ext_audio::kController, 0, 7, 96, 200},
            {ember::ext_audio::kNoteOff, 0, 69, 0, 600},
        };
        const auto expected = ref_synth(midi, 0.8f);
        testSinglePlugin("synth_vst", "synth_vst.ember", {0.8f}, expected, 1.0e-5f, false, {}, midi);
    }

    // ---- 3. 3-Node Typed AudioPipeline (channel_strip.audiopipe: gain -> filter -> delay) ----
    {
        const std::string pipePath = (vstDir / "channel_strip.audiopipe").string();
        const std::string pipeSrc = read_file(pipePath);

        const auto afterGain = ref_gain(input, kChannels, 0.85f);
        const auto afterFilter = ref_biquad_filter(afterGain, 2400.0f, 0.707f);
        const auto expectedPipe = ref_circular_delay(afterFilter, 64, 0.25f, 0.35f);

        std::vector<float> canonical;
        bool pipeOk = true;
        float worstErr = 0.0f;
        for (int64_t block : kBlockSizes) {
            std::string err;
            auto plan = EmberVst3::ProcessPlan::compilePipeline(pipeSrc, pipePath, 1024, 2, err);
            if (!plan) {
                std::fprintf(stderr, "[FAIL] channel_strip.audiopipe compile: %s\n", err.c_str());
                pipeOk = false;
                break;
            }
            if (plan->nodes.size() != 3 || plan->params.size() != 6) {
                std::fprintf(stderr, "[FAIL] channel_strip.audiopipe expected 3 nodes/6 params\n");
                pipeOk = false;
                break;
            }
            std::vector<float> pipeParams;
            for (const auto& p : plan->params) pipeParams.push_back(p.default_value);
            const auto actual = run_plan(*plan, input, pipeParams, block);
            if (canonical.empty()) canonical = actual;
            const float errRef = max_abs_diff(actual, expectedPipe);
            const float errCanon = max_abs_diff(actual, canonical);
            worstErr = std::max({worstErr, errRef, errCanon});
            if (errRef > 1.0e-5f || errCanon > 1.0e-5f) {
                std::fprintf(stderr, "  [FAIL] pipeline block=%lld errRef=%.8g errCanon=%.8g\n",
                             static_cast<long long>(block), errRef, errCanon);
                pipeOk = false;
            }
        }
        std::printf("[%s] 3-node AudioPipeline (gain->filter->delay, 7 block sizes, max_diff=%.3g)\n",
                    pipeOk ? "PASS" : "FAIL", worstErr);
        if (!pipeOk) ++failures;

        // Verify cycle detection rejects cyclic .audiopipe graphs!
        std::string cycErr;
        const std::string cyclicPipe =
            "pipeline \"Cycle\" version 1\n"
            "node a gain_vst.ember\n"
            "node b filter_vst.ember\n"
            "connect INPUT -> a\n"
            "connect a -> b\n"
            "connect b -> a\n"
            "connect b -> OUTPUT\n";
        auto badPlan = EmberVst3::ProcessPlan::compilePipeline(cyclicPipe, pipePath, 1024, 2, cycErr);
        const bool cycRejected = (!badPlan && cycErr.find("cycle") != std::string::npos);
        std::printf("[%s] AudioPipeline DAG cycle rejection\n", cycRejected ? "PASS" : "FAIL");
        if (!cycRejected) ++failures;
    }

    // ---- 4. Compile-check ALL 13 *_vst.ember plugins ----
    {
        const std::vector<std::string> allPlugins = {
            "gain_vst.ember", "panner_vst.ember", "filter_vst.ember", "delay_vst.ember",
            "synth_vst.ember", "oscillator_vst.ember", "compressor_vst.ember",
            "limiter_vst.ember", "distortion_vst.ember", "bitcrusher_vst.ember",
            "tremolo_vst.ember", "reverb_vst.ember", "chorus_vst.ember"
        };
        int compiledCount = 0;
        bool allCompiled = true;
        for (const auto& name : allPlugins) {
            const std::string p = (vstDir / name).string();
            EmberVst3::EmberModule mod;
            std::string err;
            if (!mod.compileFile(p, err)) {
                std::fprintf(stderr, "[FAIL] compile-check %s: %s\n", name.c_str(), err.c_str());
                allCompiled = false;
            } else {
                ++compiledCount;
            }
        }
        std::printf("[%s] compile-check all %d/%zu *_vst.ember plugins\n",
                    allCompiled ? "PASS" : "FAIL", compiledCount, allPlugins.size());
        if (!allCompiled) ++failures;
    }

    // ---- 5. Sidechain key ducking + Factory presets headless verification ----
    {
        std::string scErr;
        const std::string compPath = (vstDir / "compressor_vst.ember").string();
        auto plan = EmberVst3::ProcessPlan::compileSingleScript(
            EmberVst3::readTextFile(compPath), compPath, 256, 2, scErr);
        bool ok = plan && plan->meta.has_sidechain && plan->supportsF64() &&
                  plan->presets.size() >= 3 && plan->presets[2].name == "Sidechain Pump";
        if (ok) {
            std::vector<float> inL(256, 0.25f), inR(256, 0.25f);
            std::vector<float> scQuiet(256, 0.0f), scLoud(256, 1.0f);
            std::vector<float> outQuietL(256, 0.0f), outQuietR(256, 0.0f);
            std::vector<float> outLoudL(256, 0.0f), outLoudR(256, 0.0f);
            float* inP[2] = {inL.data(), inR.data()};
            float* scQP[2] = {scQuiet.data(), scQuiet.data()};
            float* scLP[2] = {scLoud.data(), scLoud.data()};
            float* oQP[2] = {outQuietL.data(), outQuietR.data()};
            float* oLP[2] = {outLoudL.data(), outLoudR.data()};
            const auto& pump = plan->presets[2].param_values;

            ember::ext_audio::AudioContext ctx{};
            ctx.sample_rate = 48000;
            ctx.block_size = 256;
            ctx.num_input_channels = 2;
            ctx.num_output_channels = 2;
            ctx.sample_precision = 32;
            ctx.input_buffer_ptr = reinterpret_cast<int64_t>(inP);
            ctx.output_buffer_ptr = reinterpret_cast<int64_t>(oQP);
            ctx.num_sidechain_channels = 2;
            ctx.sidechain_buffer_ptr = reinterpret_cast<int64_t>(scQP);
            ctx.parameter_count = static_cast<int64_t>(pump.size());
            ctx.parameter_values_ptr = reinterpret_cast<int64_t>(pump.data());
            ok = ok && plan->processF32(ctx, 256, pump.data(), pump.size());
            const float quietEnd = outQuietL[255];

            ctx.output_buffer_ptr = reinterpret_cast<int64_t>(oLP);
            ctx.sidechain_buffer_ptr = reinterpret_cast<int64_t>(scLP);
            for (int b = 0; b < 4 && ok; ++b)
                ok = plan->processF32(ctx, 256, pump.data(), pump.size());
            const float loudEnd = outLoudL[255];
            ok = ok && std::fabs(quietEnd - 0.25f) < 1e-4f && loudEnd > 0.0f && loudEnd < 0.08f;
        }
        std::printf("[%s] Sidechain ducking + factory presets (compressor_vst.ember)\n",
                    ok ? "PASS" : "FAIL");
        if (!ok) ++failures;
    }

    std::printf("\nheadless DSP harness: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}
