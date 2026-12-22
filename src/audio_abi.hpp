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
}
