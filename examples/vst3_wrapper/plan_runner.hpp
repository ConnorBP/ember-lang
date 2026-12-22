// Shared block runner for headless DSP work (vst_dsp_harness and the filter lab).
//
// Streams a channel-major buffer through a compiled ProcessPlan in blocks of any size, at any
// sample rate and channel count, splitting sample-accurate parameter changes and MIDI events
// per block. Each block's last change is applied to the parameter array after the block, which
// is the rule the VST wrapper's host-side code follows. Header-only.
#pragma once

#include "audio_pipeline.hpp"
#include "ext_audio.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace EmberVst3 {

struct RunConfig {
    std::int64_t rate {48000};
    std::int64_t channels {2};
    std::int64_t block {512};
    // Optional sidechain input, channel-major with `sidechainChannels` channels of `frames` samples
    // (same sample type as the main input). Empty means no sidechain.
    std::int64_t sidechainChannels {0};
};

// Runs `frames` frames of `input` (channel-major: input[ch * frames + i]) through `plan`.
// `params` is taken by value and the final parameter array is written to `finalParams` if given.
// T is float (processF32) or double (processF64). Returns false on a trap or processing failure;
// `error` then names the trap. On failure `output` holds what was produced before the failure.
template <typename T>
bool run_blocks(ProcessPlan& plan, const std::vector<T>& input, std::int64_t frames,
                const RunConfig& cfg, std::vector<float> params,
                const std::vector<ember::ext_audio::ParameterChange>& changes,
                const std::vector<ember::ext_audio::AudioEvent>& events,
                std::vector<T>& output, std::string* error = nullptr,
                std::vector<float>* finalParams = nullptr,
                const std::vector<T>* sidechain = nullptr) {
    static_assert(std::is_same<T, float>::value || std::is_same<T, double>::value, "float or double");
    const std::int64_t channels = cfg.channels;
    output.assign(std::size_t(frames * channels), T(0));
    std::vector<T*> inPtrs(std::size_t(channels), nullptr);
    std::vector<T*> outPtrs(std::size_t(channels), nullptr);
    std::vector<T*> scPtrs(std::size_t(std::max<std::int64_t>(cfg.sidechainChannels, 0)), nullptr);
    std::size_t nextChange = 0;
    std::size_t nextEvent = 0;
    const std::int64_t block = std::max<std::int64_t>(cfg.block, 1);

    for (std::int64_t offset = 0; offset < frames; offset += block) {
        const std::int64_t n = std::min(block, frames - offset);
        for (std::int64_t ch = 0; ch < channels; ++ch) {
            inPtrs[std::size_t(ch)] = const_cast<T*>(input.data()) + ch * frames + offset;
            outPtrs[std::size_t(ch)] = output.data() + ch * frames + offset;
        }
        if (sidechain && cfg.sidechainChannels > 0) {
            for (std::int64_t ch = 0; ch < cfg.sidechainChannels; ++ch)
                scPtrs[std::size_t(ch)] = const_cast<T*>(sidechain->data()) + ch * frames + offset;
        }

        std::vector<ember::ext_audio::ParameterChange> blockChanges;
        while (nextChange < changes.size() && changes[nextChange].sample_offset < offset + n) {
            auto c = changes[nextChange++];
            if (c.sample_offset >= offset) {
                c.sample_offset -= offset;
                blockChanges.push_back(c);
            }
        }
        std::vector<ember::ext_audio::AudioEvent> blockEvents;
        while (nextEvent < events.size() && events[nextEvent].sample_offset < offset + n) {
            auto e = events[nextEvent++];
            if (e.sample_offset >= offset) {
                e.sample_offset -= offset;
                blockEvents.push_back(e);
            }
        }

        ember::ext_audio::AudioContext ctx;
        ctx.sample_rate = cfg.rate;
        ctx.block_size = n;
        ctx.num_input_channels = channels;
        ctx.num_output_channels = channels;
        ctx.input_buffer_ptr = reinterpret_cast<std::int64_t>(inPtrs.data());
        ctx.output_buffer_ptr = reinterpret_cast<std::int64_t>(outPtrs.data());
        ctx.sample_precision = std::is_same<T, double>::value ? 64 : 32;
        ctx.parameter_count = static_cast<std::int64_t>(params.size());
        ctx.parameter_values_ptr = reinterpret_cast<std::int64_t>(params.data());
        ctx.parameter_change_count = static_cast<std::int64_t>(blockChanges.size());
        ctx.parameter_changes_ptr = blockChanges.empty() ? 0 : reinterpret_cast<std::int64_t>(blockChanges.data());
        ctx.event_count = static_cast<std::int64_t>(blockEvents.size());
        ctx.events_ptr = blockEvents.empty() ? 0 : reinterpret_cast<std::int64_t>(blockEvents.data());
        if (sidechain && cfg.sidechainChannels > 0) {
            ctx.num_sidechain_channels = cfg.sidechainChannels;
            ctx.sidechain_buffer_ptr = reinterpret_cast<std::int64_t>(scPtrs.data());
        }

        bool ok;
        if constexpr (std::is_same<T, double>::value)
            ok = plan.processF64(ctx, n, params.data(), params.size());
        else
            ok = plan.processF32(ctx, n, params.data(), params.size());
        if (!ok) {
            if (error) {
                *error = "ProcessPlan::process failed";
                for (const auto& nd : plan.nodes) {
                    if (nd.module && nd.module->process_context.last_trap != ember::TrapReason::None) {
                        *error = std::string("node '") + nd.name + "' trapped: " +
                                 ember::trap_reason_str(nd.module->process_context.last_trap);
                    }
                }
            }
            return false;
        }
        for (const auto& c : blockChanges) {
            if (c.param_id >= 0 && std::size_t(c.param_id) < params.size())
                params[std::size_t(c.param_id)] = c.value;
        }
    }
    if (finalParams) *finalParams = params;
    return true;
}

} // namespace EmberVst3
