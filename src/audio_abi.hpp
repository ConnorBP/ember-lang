// audio_abi.hpp - the byte layout of ember::ext_audio::AudioContext, which the JIT emitters read when they inline
// audio_load_sample / audio_store_sample (CodeGenCtx::audio.inline_samples). extensions/audio/ext_audio.cpp static_asserts
// every constant against the real struct, so a change to the struct cannot slip past the emitters.
#pragma once
#include <cstdint>

namespace ember::audio_abi {
inline constexpr int32_t kBlockSize = 8;          // int64 block_size
inline constexpr int32_t kNumInputChannels = 16;  // int64
inline constexpr int32_t kNumOutputChannels = 24; // int64
inline constexpr int32_t kInputBufferPtr = 32;    // float* const* / double* const* (channel pointer table)
inline constexpr int32_t kOutputBufferPtr = 40;
inline constexpr int32_t kSamplePrecision = 48;   // int64: 32 or 64
// The rest of the layout, read by the WebAssembly emitter (thin_emit_wasm.cpp) when it writes the audio natives as module code.
inline constexpr int32_t kSampleRate = 0;
inline constexpr int32_t kTransportPlaying = 56;
inline constexpr int32_t kTransportBpm = 64;       // double
inline constexpr int32_t kTransportPpq = 72;       // double
inline constexpr int32_t kParameterCount = 80;
inline constexpr int32_t kParameterValuesPtr = 88; // float*
inline constexpr int32_t kParameterChangeCount = 96;
inline constexpr int32_t kParameterChangesPtr = 104;
inline constexpr int32_t kEventCount = 112;
inline constexpr int32_t kEventsPtr = 120;
inline constexpr int32_t kOutputEventCount = 128;
inline constexpr int32_t kOutputEventCapacity = 136;
inline constexpr int32_t kOutputEventsPtr = 144;
inline constexpr int32_t kNumSidechainChannels = 152;
inline constexpr int32_t kSidechainBufferPtr = 160;
inline constexpr int32_t kContextSize = 168;
// ParameterChange {int64 param_id; int64 sample_offset; float value} and AudioEvent {5 x int64}.
inline constexpr int32_t kChangeSize = 24, kChangeId = 0, kChangeOffset = 8, kChangeValue = 16;
inline constexpr int32_t kEventSize = 40, kEventType = 0, kEventChannel = 8, kEventNote = 16, kEventVelocity = 24, kEventOffset = 32;
}
