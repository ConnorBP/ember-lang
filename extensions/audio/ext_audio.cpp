// ext_audio.cpp - allocation-free access to host-owned DSP buffers.
#include "ext_audio.hpp"
#include "ast.hpp"
#include "audio_abi.hpp"
#include "binding_builder.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ember::ext_audio {
namespace {

// The JIT emitters read these offsets (src/audio_abi.hpp) when they inline the sample load/store natives.
static_assert(offsetof(AudioContext, block_size) == audio_abi::kBlockSize, "audio_abi: block_size");
static_assert(offsetof(AudioContext, num_input_channels) == audio_abi::kNumInputChannels, "audio_abi: num_input_channels");
static_assert(offsetof(AudioContext, num_output_channels) == audio_abi::kNumOutputChannels, "audio_abi: num_output_channels");
static_assert(offsetof(AudioContext, input_buffer_ptr) == audio_abi::kInputBufferPtr, "audio_abi: input_buffer_ptr");
static_assert(offsetof(AudioContext, output_buffer_ptr) == audio_abi::kOutputBufferPtr, "audio_abi: output_buffer_ptr");
static_assert(offsetof(AudioContext, sample_precision) == audio_abi::kSamplePrecision, "audio_abi: sample_precision");
static_assert(offsetof(AudioContext, sample_rate) == audio_abi::kSampleRate, "audio_abi: sample_rate");
static_assert(offsetof(AudioContext, transport_playing) == audio_abi::kTransportPlaying, "audio_abi: transport_playing");
static_assert(offsetof(AudioContext, transport_bpm) == audio_abi::kTransportBpm, "audio_abi: transport_bpm");
static_assert(offsetof(AudioContext, transport_ppq) == audio_abi::kTransportPpq, "audio_abi: transport_ppq");
static_assert(offsetof(AudioContext, parameter_count) == audio_abi::kParameterCount, "audio_abi: parameter_count");
static_assert(offsetof(AudioContext, parameter_values_ptr) == audio_abi::kParameterValuesPtr, "audio_abi: parameter_values_ptr");
static_assert(offsetof(AudioContext, parameter_change_count) == audio_abi::kParameterChangeCount, "audio_abi: parameter_change_count");
static_assert(offsetof(AudioContext, parameter_changes_ptr) == audio_abi::kParameterChangesPtr, "audio_abi: parameter_changes_ptr");
static_assert(offsetof(AudioContext, event_count) == audio_abi::kEventCount, "audio_abi: event_count");
static_assert(offsetof(AudioContext, events_ptr) == audio_abi::kEventsPtr, "audio_abi: events_ptr");
static_assert(offsetof(AudioContext, output_event_count) == audio_abi::kOutputEventCount, "audio_abi: output_event_count");
static_assert(offsetof(AudioContext, output_event_capacity) == audio_abi::kOutputEventCapacity, "audio_abi: output_event_capacity");
static_assert(offsetof(AudioContext, output_events_ptr) == audio_abi::kOutputEventsPtr, "audio_abi: output_events_ptr");
static_assert(offsetof(AudioContext, num_sidechain_channels) == audio_abi::kNumSidechainChannels, "audio_abi: num_sidechain_channels");
static_assert(offsetof(AudioContext, sidechain_buffer_ptr) == audio_abi::kSidechainBufferPtr, "audio_abi: sidechain_buffer_ptr");
static_assert(sizeof(AudioContext) == audio_abi::kContextSize, "audio_abi: AudioContext size");
static_assert(sizeof(ParameterChange) == audio_abi::kChangeSize && offsetof(ParameterChange, sample_offset) == audio_abi::kChangeOffset &&
              offsetof(ParameterChange, value) == audio_abi::kChangeValue, "audio_abi: ParameterChange");
static_assert(sizeof(AudioEvent) == audio_abi::kEventSize && offsetof(AudioEvent, channel) == audio_abi::kEventChannel &&
              offsetof(AudioEvent, note) == audio_abi::kEventNote && offsetof(AudioEvent, velocity) == audio_abi::kEventVelocity &&
              offsetof(AudioEvent, sample_offset) == audio_abi::kEventOffset, "audio_abi: AudioEvent");

thread_local void* g_state_scratch_ptr = nullptr;
thread_local std::size_t g_state_scratch_cap = 0;
thread_local StateBufferDescriptor g_state_desc {0, 0};
alignas(8) thread_local std::uint8_t g_fallback_state_scratch[8192];

thread_local const AudioContext* g_guard_ctx = nullptr;
thread_local bool g_guard_on = false;

const AudioContext* audio_context(int64_t ptr) {
    const auto* c = reinterpret_cast<const AudioContext*>(ptr);
    if (g_guard_on && c != g_guard_ctx) return nullptr;
    return c;
}

AudioContext* audio_context_mut(int64_t ptr) {
    auto* c = reinterpret_cast<AudioContext*>(ptr);
    if (g_guard_on && c != g_guard_ctx) return nullptr;
    return c;
}

// The only memory the raw natives may touch under a guard: the state scratch buffer. Returns the element address or null.
template <class T> T* raw_slot(int64_t ptr, int64_t index) {
    if (!g_guard_on) return reinterpret_cast<T*>(ptr) + index;
    const std::uint8_t* base = g_state_scratch_ptr ? static_cast<const std::uint8_t*>(g_state_scratch_ptr) : g_fallback_state_scratch;
    const std::size_t cap = g_state_scratch_ptr ? g_state_scratch_cap : sizeof(g_fallback_state_scratch);
    if (reinterpret_cast<std::uintptr_t>(base) != static_cast<std::uintptr_t>(ptr)) return nullptr;
    if (index < 0 || static_cast<std::uint64_t>(index) >= cap / sizeof(T)) return nullptr;
    return reinterpret_cast<T*>(ptr) + index;   // ptr is the buffer (checked above), which is aligned for every T
}

int64_t n_audio_get_sample_rate(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? ctx->sample_rate : 0;
}

int64_t n_audio_get_block_size(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? ctx->block_size : 0;
}

int64_t n_audio_get_num_input_channels(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? ctx->num_input_channels : 0;
}

int64_t n_audio_get_num_output_channels(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? ctx->num_output_channels : 0;
}

float n_audio_load_sample(int64_t ptr, int64_t channel, int64_t index) {
    const auto* ctx = audio_context(ptr);
    if (!ctx || ctx->sample_precision != 32 ||
        channel < 0 || channel >= ctx->num_input_channels ||
        index < 0 || index >= ctx->block_size || !ctx->input_buffer_ptr)
        return 0.0f;
    auto* const* channels = reinterpret_cast<float* const*>(ctx->input_buffer_ptr);
    return channels[channel] ? channels[channel][index] : 0.0f;
}

void n_audio_store_sample(int64_t ptr, int64_t channel, int64_t index, float value) {
    auto* ctx = audio_context_mut(ptr);
    if (!ctx || ctx->sample_precision != 32 ||
        channel < 0 || channel >= ctx->num_output_channels ||
        index < 0 || index >= ctx->block_size || !ctx->output_buffer_ptr)
        return;
    auto** channels = reinterpret_cast<float**>(ctx->output_buffer_ptr);
    if (channels[channel]) channels[channel][index] = value;
}

double n_audio_load_sample_f64(int64_t ptr, int64_t channel, int64_t index) {
    const auto* ctx = audio_context(ptr);
    if (!ctx || ctx->sample_precision != 64 ||
        channel < 0 || channel >= ctx->num_input_channels ||
        index < 0 || index >= ctx->block_size || !ctx->input_buffer_ptr)
        return 0.0;
    auto* const* channels = reinterpret_cast<double* const*>(ctx->input_buffer_ptr);
    return channels[channel] ? channels[channel][index] : 0.0;
}

void n_audio_store_sample_f64(int64_t ptr, int64_t channel, int64_t index, double value) {
    auto* ctx = audio_context_mut(ptr);
    if (!ctx || ctx->sample_precision != 64 ||
        channel < 0 || channel >= ctx->num_output_channels ||
        index < 0 || index >= ctx->block_size || !ctx->output_buffer_ptr)
        return;
    auto** channels = reinterpret_cast<double**>(ctx->output_buffer_ptr);
    if (channels[channel]) channels[channel][index] = value;
}

int64_t n_audio_get_num_sidechain_channels(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? ctx->num_sidechain_channels : 0;
}

float n_audio_load_sidechain(int64_t ptr, int64_t channel, int64_t index) {
    const auto* ctx = audio_context(ptr);
    if (!ctx || ctx->sample_precision != 32 ||
        channel < 0 || channel >= ctx->num_sidechain_channels ||
        index < 0 || index >= ctx->block_size || !ctx->sidechain_buffer_ptr)
        return 0.0f;
    auto* const* channels = reinterpret_cast<float* const*>(ctx->sidechain_buffer_ptr);
    return channels[channel] ? channels[channel][index] : 0.0f;
}

double n_audio_load_sidechain_f64(int64_t ptr, int64_t channel, int64_t index) {
    const auto* ctx = audio_context(ptr);
    if (!ctx || ctx->sample_precision != 64 ||
        channel < 0 || channel >= ctx->num_sidechain_channels ||
        index < 0 || index >= ctx->block_size || !ctx->sidechain_buffer_ptr)
        return 0.0;
    auto* const* channels = reinterpret_cast<double* const*>(ctx->sidechain_buffer_ptr);
    return channels[channel] ? channels[channel][index] : 0.0;
}

float n_audio_get_parameter(int64_t ptr, int64_t param_id) {
    const auto* ctx = audio_context(ptr);
    if (!ctx || param_id < 0 || param_id >= ctx->parameter_count ||
        !ctx->parameter_values_ptr)
        return 0.0f;
    return reinterpret_cast<const float*>(ctx->parameter_values_ptr)[param_id];
}

int64_t n_audio_is_playing(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? (ctx->transport_playing != 0) : 0;
}

double n_audio_get_bpm(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? ctx->transport_bpm : 0.0;
}

double n_audio_get_ppq(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? ctx->transport_ppq : 0.0;
}

int64_t n_audio_get_param_change_count(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? ctx->parameter_change_count : 0;
}

const ParameterChange* parameter_change(int64_t ptr, int64_t index) {
    const auto* ctx = audio_context(ptr);
    if (!ctx || index < 0 || index >= ctx->parameter_change_count ||
        !ctx->parameter_changes_ptr)
        return nullptr;
    return reinterpret_cast<const ParameterChange*>(ctx->parameter_changes_ptr) + index;
}

int64_t n_audio_get_param_change_id(int64_t ptr, int64_t index) {
    const auto* change = parameter_change(ptr, index);
    return change ? change->param_id : 0;
}

int64_t n_audio_get_param_change_offset(int64_t ptr, int64_t index) {
    const auto* change = parameter_change(ptr, index);
    return change ? change->sample_offset : 0;
}

float n_audio_get_param_change_value(int64_t ptr, int64_t index) {
    const auto* change = parameter_change(ptr, index);
    return change ? change->value : 0.0f;
}

const AudioEvent* audio_event(int64_t ptr, int64_t index) {
    const auto* ctx = audio_context(ptr);
    if (!ctx || index < 0 || index >= ctx->event_count || !ctx->events_ptr)
        return nullptr;
    return reinterpret_cast<const AudioEvent*>(ctx->events_ptr) + index;
}

int64_t n_audio_get_event_count(int64_t ptr) {
    const auto* ctx = audio_context(ptr);
    return ctx ? ctx->event_count : 0;
}

int64_t n_audio_get_event_type(int64_t ptr, int64_t index) {
    const auto* event = audio_event(ptr, index);
    return event ? event->type : 0;
}

int64_t n_audio_get_event_channel(int64_t ptr, int64_t index) {
    const auto* event = audio_event(ptr, index);
    return event ? event->channel : 0;
}

int64_t n_audio_get_event_note(int64_t ptr, int64_t index) {
    const auto* event = audio_event(ptr, index);
    return event ? event->note : 0;
}

int64_t n_audio_get_event_velocity(int64_t ptr, int64_t index) {
    const auto* event = audio_event(ptr, index);
    return event ? event->velocity : 0;
}

int64_t n_audio_get_event_offset(int64_t ptr, int64_t index) {
    const auto* event = audio_event(ptr, index);
    return event ? event->sample_offset : 0;
}

void n_audio_add_event(int64_t ptr, int64_t type, int64_t channel,
                       int64_t note, int64_t velocity, int64_t offset) {
    auto* ctx = audio_context_mut(ptr);
    if (!ctx || !ctx->output_events_ptr || ctx->output_event_count < 0 ||
        ctx->output_event_count >= ctx->output_event_capacity ||
        (type < kNoteOn || type > kController) ||
        channel < 0 || channel > 15 || note < 0 || note > 127 ||
        velocity < 0 || velocity > 127 || offset < 0 || offset >= ctx->block_size)
        return;
    auto* events = reinterpret_cast<AudioEvent*>(ctx->output_events_ptr);
    events[ctx->output_event_count++] = {type, channel, note, velocity, offset};
}

float n_load_f32(int64_t ptr, int64_t index) {
    auto* p = raw_slot<float>(ptr, index); return p ? *p : 0.0f;
}

void n_store_f32(int64_t ptr, int64_t index, float value) {
    if (auto* p = raw_slot<float>(ptr, index)) *p = value;
}

double n_load_f64(int64_t ptr, int64_t index) {
    auto* p = raw_slot<double>(ptr, index); return p ? *p : 0.0;
}

void n_store_f64(int64_t ptr, int64_t index, double value) {
    if (auto* p = raw_slot<double>(ptr, index)) *p = value;
}

int32_t n_load_i32(int64_t ptr, int64_t index) {
    auto* p = raw_slot<int32_t>(ptr, index); return p ? *p : 0;
}

void n_store_i32(int64_t ptr, int64_t index, int32_t value) {
    if (auto* p = raw_slot<int32_t>(ptr, index)) *p = value;
}

int64_t n_load_i64(int64_t ptr, int64_t index) {
    int64_t val = 0;
    const auto* p = raw_slot<int64_t>(ptr, index);
    if (p) std::memcpy(&val, p, sizeof(val));
    return val;
}

void n_store_i64(int64_t ptr, int64_t index, int64_t value) {
    if (auto* p = raw_slot<int64_t>(ptr, index)) std::memcpy(p, &value, sizeof(value));
}

int64_t n_audio_state_buffer(int64_t byte_len) {
    void* buf = g_state_scratch_ptr ? g_state_scratch_ptr : static_cast<void*>(g_fallback_state_scratch);
    const std::size_t cap = g_state_scratch_ptr ? g_state_scratch_cap : sizeof(g_fallback_state_scratch);
    if (byte_len <= 0 || static_cast<std::size_t>(byte_len) > cap) {
        g_state_desc = {0, 0};
        return 0;
    }
    g_state_desc.data = reinterpret_cast<int64_t>(buf);
    g_state_desc.size = byte_len;
    return g_state_desc.data;
}

int64_t n_audio_state_commit() {
    if (!g_state_desc.data || g_state_desc.size <= 0) return 0;
    return reinterpret_cast<int64_t>(&g_state_desc);
}

} // namespace

ScopedStateScratch::ScopedStateScratch(void* buffer, std::size_t capacity) noexcept
    : prev_buffer_(g_state_scratch_ptr), prev_capacity_(g_state_scratch_cap) {
    g_state_scratch_ptr = buffer;
    g_state_scratch_cap = capacity;
    g_state_desc = {0, 0};
}

ScopedStateScratch::~ScopedStateScratch() noexcept {
    g_state_scratch_ptr = prev_buffer_;
    g_state_scratch_cap = prev_capacity_;
    g_state_desc = {0, 0};
}

ScopedContextGuard::ScopedContextGuard(const AudioContext* ctx) noexcept : prev_(g_guard_ctx), prevOn_(g_guard_on) {
    g_guard_ctx = ctx;
    g_guard_on = true;
}

ScopedContextGuard::~ScopedContextGuard() noexcept {
    g_guard_ctx = prev_;
    g_guard_on = prevOn_;
}

void register_natives(std::unordered_map<std::string, NativeSig>& natives) {
    BindingBuilder builder;
    const Type i32 = make_prim(Prim::I32);
    const Type i64 = type_i64();
    const Type f32 = type_f32();
    const Type f64 = type_f64();

    builder.add("audio_get_sample_rate", i64, {i64},
                reinterpret_cast<void*>(&n_audio_get_sample_rate), PERM_FFI);
    builder.add("audio_get_block_size", i64, {i64},
                reinterpret_cast<void*>(&n_audio_get_block_size), PERM_FFI);
    builder.add("audio_get_num_input_channels", i64, {i64},
                reinterpret_cast<void*>(&n_audio_get_num_input_channels), PERM_FFI);
    builder.add("audio_get_num_output_channels", i64, {i64},
                reinterpret_cast<void*>(&n_audio_get_num_output_channels), PERM_FFI);
    builder.add("audio_load_sample", f32, {i64, i64, i64},
                reinterpret_cast<void*>(&n_audio_load_sample), PERM_FFI);
    builder.add("audio_store_sample", type_void(), {i64, i64, i64, f32},
                reinterpret_cast<void*>(&n_audio_store_sample), PERM_FFI);
    builder.add("audio_load_sample_f64", f64, {i64, i64, i64},
                reinterpret_cast<void*>(&n_audio_load_sample_f64), PERM_FFI);
    builder.add("audio_store_sample_f64", type_void(), {i64, i64, i64, f64},
                reinterpret_cast<void*>(&n_audio_store_sample_f64), PERM_FFI);
    builder.add("audio_get_num_sidechain_channels", i64, {i64},
                reinterpret_cast<void*>(&n_audio_get_num_sidechain_channels), PERM_FFI);
    builder.add("audio_load_sidechain", f32, {i64, i64, i64},
                reinterpret_cast<void*>(&n_audio_load_sidechain), PERM_FFI);
    builder.add("audio_load_sidechain_f64", f64, {i64, i64, i64},
                reinterpret_cast<void*>(&n_audio_load_sidechain_f64), PERM_FFI);
    builder.add("audio_get_parameter", f32, {i64, i64},
                reinterpret_cast<void*>(&n_audio_get_parameter), PERM_FFI);
    builder.add("audio_is_playing", i64, {i64},
                reinterpret_cast<void*>(&n_audio_is_playing), PERM_FFI);
    builder.add("audio_get_bpm", f64, {i64},
                reinterpret_cast<void*>(&n_audio_get_bpm), PERM_FFI);
    builder.add("audio_get_ppq", f64, {i64},
                reinterpret_cast<void*>(&n_audio_get_ppq), PERM_FFI);
    builder.add("audio_get_param_change_count", i64, {i64},
                reinterpret_cast<void*>(&n_audio_get_param_change_count), PERM_FFI);
    builder.add("audio_get_param_change_id", i64, {i64, i64},
                reinterpret_cast<void*>(&n_audio_get_param_change_id), PERM_FFI);
    builder.add("audio_get_param_change_offset", i64, {i64, i64},
                reinterpret_cast<void*>(&n_audio_get_param_change_offset), PERM_FFI);
    builder.add("audio_get_param_change_value", f32, {i64, i64},
                reinterpret_cast<void*>(&n_audio_get_param_change_value), PERM_FFI);
    builder.add("audio_get_event_count", i64, {i64},
                reinterpret_cast<void*>(&n_audio_get_event_count), PERM_FFI);
    builder.add("audio_get_event_type", i64, {i64, i64},
                reinterpret_cast<void*>(&n_audio_get_event_type), PERM_FFI);
    builder.add("audio_get_event_channel", i64, {i64, i64},
                reinterpret_cast<void*>(&n_audio_get_event_channel), PERM_FFI);
    builder.add("audio_get_event_note", i64, {i64, i64},
                reinterpret_cast<void*>(&n_audio_get_event_note), PERM_FFI);
    builder.add("audio_get_event_velocity", i64, {i64, i64},
                reinterpret_cast<void*>(&n_audio_get_event_velocity), PERM_FFI);
    builder.add("audio_get_event_offset", i64, {i64, i64},
                reinterpret_cast<void*>(&n_audio_get_event_offset), PERM_FFI);
    builder.add("audio_add_event", type_void(), {i64, i64, i64, i64, i64, i64},
                reinterpret_cast<void*>(&n_audio_add_event), PERM_FFI);

    builder.add("load_f32",  f32, {i64, i64},
                reinterpret_cast<void*>(&n_load_f32), PERM_FFI);
    builder.add("store_f32", type_void(), {i64, i64, f32},
                reinterpret_cast<void*>(&n_store_f32), PERM_FFI);
    builder.add("load_f64",  f64, {i64, i64},
                reinterpret_cast<void*>(&n_load_f64), PERM_FFI);
    builder.add("store_f64", type_void(), {i64, i64, f64},
                reinterpret_cast<void*>(&n_store_f64), PERM_FFI);
    builder.add("load_i32",  i32, {i64, i64},
                reinterpret_cast<void*>(&n_load_i32), PERM_FFI);
    builder.add("store_i32", type_void(), {i64, i64, i32},
                reinterpret_cast<void*>(&n_store_i32), PERM_FFI);
    builder.add("load_i64",  i64, {i64, i64},
                reinterpret_cast<void*>(&n_load_i64), PERM_FFI);
    builder.add("store_i64", type_void(), {i64, i64, i64},
                reinterpret_cast<void*>(&n_store_i64), PERM_FFI);
    builder.add("audio_state_buffer", i64, {i64},
                reinterpret_cast<void*>(&n_audio_state_buffer), PERM_FFI);
    builder.add("audio_state_commit", i64, {},
                reinterpret_cast<void*>(&n_audio_state_commit), PERM_FFI);

    NativeTable table = builder.build();
    for (auto& item : table.natives) {
        natives[item.first] = std::move(item.second);
    }
    // The four sample accessors may be inlined by the JIT (CodeGenCtx::audio.inline_samples). The inline code in
    // thin_emit*.cpp repeats these functions' guards exactly (precision, channel and index range, null channel).
    natives["audio_load_sample"].intrinsic = NativeIntrinsic::AudioLoadF32;
    natives["audio_store_sample"].intrinsic = NativeIntrinsic::AudioStoreF32;
    natives["audio_load_sample_f64"].intrinsic = NativeIntrinsic::AudioLoadF64;
    natives["audio_store_sample_f64"].intrinsic = NativeIntrinsic::AudioStoreF64;
}

} // namespace ember::ext_audio
