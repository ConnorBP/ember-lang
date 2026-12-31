// aot_instance.cpp - runs the generated filter code (see ember_aot.cpp). No executable memory is ever made:
// the code lives in the plugin's own code section, and the per-instance table points it at its data.
#include <optional>
#include "aot_info.hpp"

#include "context.hpp"
#include "engine.hpp"
#include "ext_audio.hpp"
#include "ext_math.hpp"
#include "sema.hpp"

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>

extern "C" void fpAotTrap(ember::context_t* c, int reason, const char*) noexcept {
    if (c) {
        c->last_trap = static_cast<ember::TrapReason>(reason);
        if (c->has_checkpoint) EMBER_LONGJMP(c->checkpoint, 1);
    }
    std::abort();   // a trap with no checkpoint cannot happen: every entry point installs one
}

namespace fp::aot {

namespace {
std::unordered_map<std::string, ember::NativeSig>& nativeTable() {
    static std::unordered_map<std::string, ember::NativeSig> table;
    static std::once_flag once;
    std::call_once(once, [] {
        ember::ext_audio::register_natives(table);
        ember::ext_math::register_natives(table);
    });
    return table;
}
}

Instance::Instance(const FilterInfo& info) : info_(&info) {
    if (info.table_offset != (sizeof(ember::context_t) + 7) / 8 * 8) return;   // built against another context_t
    const std::size_t tableBytes = 8 * (3 + info.native_count);
    const std::size_t total = info.table_offset + tableBytes;
    mem_raw_ = ::operator new(total + 64, std::nothrow);
    globals_ = static_cast<unsigned char*>(::operator new(info.globals_size + 16, std::nothrow));
    dispatch_ = static_cast<void**>(::operator new(sizeof(void*) * (info.slot_count + 1), std::nothrow));
    if (!mem_raw_ || !globals_ || !dispatch_) return;
    mem_ = reinterpret_cast<unsigned char*>((reinterpret_cast<std::uintptr_t>(mem_raw_) + 63) & ~std::uintptr_t(63));
    std::memset(mem_, 0, total);
    if (info.globals_size > 0 && info.globals) std::memcpy(globals_, info.globals, info.globals_size);
    for (std::size_t i = 0; i < info.slot_count; ++i)
        dispatch_[i] = info.slot_offset[i] == 0xFFFFFFFFu ? nullptr : const_cast<unsigned char*>(info.code) + info.slot_offset[i];
    auto& nat = nativeTable();
    void** t = reinterpret_cast<void**>(mem_ + info.table_offset);
    t[0] = dispatch_;
    t[1] = globals_;
    t[2] = reinterpret_cast<void*>(&fpAotTrap);
    for (std::size_t i = 0; i < info.native_count; ++i) {
        auto it = nat.find(info.natives[i]);
        if (it == nat.end()) return;   // a native the plugin does not provide: ok() stays false
        t[3 + i] = it->second.fn_ptr;
    }
    ctx_ = new (mem_) ember::context_t;
}

Instance::~Instance() {
    if (ctx_) ctx_->~context_t();
    ::operator delete(mem_raw_);
    ::operator delete(globals_);
    ::operator delete(dispatch_);
}

bool Instance::call(int slot, std::int64_t a, std::int64_t b, std::int64_t budget, std::int64_t* result) noexcept {
    if (!ctx_ || slot < 0 || std::size_t(slot) >= info_->slot_count || !dispatch_[slot]) return false;
    std::optional<ember::ext_audio::ScopedContextGuard> guard;
    if (!trusted_) guard.emplace(reinterpret_cast<const ember::ext_audio::AudioContext*>(a));   // natives refuse any other ctx
    ctx_->budget_remaining = budget;
    ctx_->call_depth = 0;
    ctx_->last_trap = ember::TrapReason::None;
    ctx_->has_checkpoint = true;
    if (EMBER_SETJMP(ctx_->checkpoint)) { ctx_->has_checkpoint = false; return false; }
    const std::int64_t r = ember::ember_call_i64_i64(dispatch_[slot], ctx_, a, b);
    ctx_->has_checkpoint = false;
    if (result) *result = r;
    return true;
}

bool Instance::process32(ember::ext_audio::AudioContext& c, std::int64_t frames, std::int64_t budget) noexcept {
    return call(info_->slot_f32, reinterpret_cast<std::int64_t>(&c), frames, budget, nullptr);
}
bool Instance::process64(ember::ext_audio::AudioContext& c, std::int64_t frames, std::int64_t budget) noexcept {
    return call(info_->slot_f64, reinterpret_cast<std::int64_t>(&c), frames, budget, nullptr);
}
std::int64_t Instance::latency() noexcept {
    std::int64_t r = 0;
    return call(info_->slot_latency, 0, 0, 1000000, &r) ? r : 0;
}
void Instance::reset() noexcept {
    if (globals_ && info_->globals_size > 0 && info_->globals) std::memcpy(globals_, info_->globals, info_->globals_size);
}
int Instance::lastTrap() const noexcept { return ctx_ ? static_cast<int>(ctx_->last_trap) : -1; }

} // namespace fp::aot
