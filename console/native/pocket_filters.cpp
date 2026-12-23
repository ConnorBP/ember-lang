// console/native/pocket_filters.cpp - see pocket_filters.hpp.
#include "pocket_filters.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "aot_info.hpp"
#include "ext_audio.hpp"
#include "denormal_guard.hpp"

namespace ember::pocket {

namespace {

// filter type 1..8 -> script (0 howl, 1 cascade, 2 prism, 3 squelch), Mode and the filter's own fifth parameter (id 4)
struct TypeMap { int script, mode; float p4; };
constexpr TypeMap kTypes[9] = {{0, 0, 0.0f},                                    // 0: unused
                               {0, 0, 0.0f}, {0, 1, 0.0f}, {0, 0, 1.0f},         // howl, howl_hp, howl_late
                               {1, 0, 0.0f}, {1, 1, 0.0f},                       // cascade, cascade12
                               {2, 0, 0.0f}, {2, 1, 0.0f},                       // prism, prism_bp
                               {3, 0, -1.0f}};                                   // squelch (keeps its default Comp)
constexpr int kScripts = 4, kLanes = 3, kParams = 16;
constexpr std::int64_t kBudget = 1LL << 44;   // our own scripts are trusted: the budget only stops a bug

}  // namespace

struct EmberLaneFilters::Impl {
    struct Inst {
        std::unique_ptr<fp::aot::Instance> run;   // one per lane and script: its own globals (the filter state)
        std::atomic<bool> ready{false};
        std::atomic<bool> dead{false};
        float defaults[kParams] = {};
    };
    Inst inst[kLanes][kScripts];
    struct Lane {
        int script = 0;
        float params[kParams] = {};
        float trig = 0.0f;
        bool init = false;
    } lane[kLanes];
    static constexpr int PocketBlock = 8192;
    float scratch[PocketBlock] = {};
    std::int64_t rate = 48000;
    int quality = 1;
    std::atomic<int> failed{0};
    mutable std::mutex mu;
    std::string errs;
};

EmberLaneFilters::EmberLaneFilters() : impl_(new Impl) {}
EmberLaneFilters::~EmberLaneFilters() = default;

// The scripts are not compiled here: ember_aot turned them into machine code at build time (examples/filter_plugin/aot), the same
// Ember source and the same compiler, so a lane filter is only an instance (a context, a table and the script's globals). Nothing waits.
bool EmberLaneFilters::init(int sample_rate, int quality, std::string& err) {
    Impl& I = *impl_;
    I.rate = sample_rate;
    I.quality = quality ? 1 : 0;
    quality_ = I.quality;
    const auto t0 = std::chrono::steady_clock::now();
    std::size_t n = 0;
    const fp::aot::FilterInfo* const* all = fp::aot::builtinFilters(&n);
    for (int s = 0; s < kScripts; ++s) {
        for (int l = 0; l < kLanes; ++l) {
            Impl::Inst& in = I.inst[l][s];
            if (std::size_t(s) >= n) { I.failed.fetch_add(1); in.dead.store(true); continue; }
            in.run.reset(new fp::aot::Instance(*all[s]));
            if (!in.run->ok()) {
                in.run.reset();
                in.dead.store(true);
                I.failed.fetch_add(1);
                I.errs += std::string("filter ") + all[s]->name + ": the generated code does not fit this build; ";
                continue;
            }
            for (std::size_t k = 0; k < all[s]->param_count; ++k) {
                const fp::aot::Param& p = all[s]->params[k];
                if (p.id < unsigned(kParams)) in.defaults[p.id] = p.def;
            }
            in.ready.store(true, std::memory_order_release);
        }
    }
    init_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    err = I.errs;
    return I.failed.load() == 0;
}

bool EmberLaneFilters::wait_ready(double) { return impl_->failed.load() == 0; }

std::string EmberLaneFilters::errors() const { std::lock_guard<std::mutex> lk(impl_->mu); return impl_->errs; }

void EmberLaneFilters::prepare(const int32_t*) {}

bool EmberLaneFilters::available(int lane, int type) const {
    if (lane < 0 || lane >= kLanes || type < 1 || type > 8) return false;
    const Impl::Inst& in = impl_->inst[lane][kTypes[type].script];
    return in.ready.load(std::memory_order_acquire) && !in.dead.load(std::memory_order_relaxed);
}

void EmberLaneFilters::start(int lane, const int32_t* st, double note_hz, bool retrigger) {
    if (lane < 0 || lane >= kLanes || st[0] < 1 || st[0] > 8) return;
    Impl::Lane& L = impl_->lane[lane];
    const TypeMap& tm = kTypes[st[0]];
    if (!impl_->inst[lane][tm.script].ready.load(std::memory_order_acquire)) return;
    if (L.script != tm.script || !L.init) {   // another filter takes the lane: its own defaults, then the tune's settings
        L.script = tm.script;
        L.init = true;
        std::memcpy(L.params, impl_->inst[lane][tm.script].defaults, sizeof L.params);
    }
    float* p = L.params;
    p[0] = float(std::clamp<int>(st[1], 20, 20000));        // Cutoff
    p[1] = float(std::clamp<int>(st[2], 0, 15)) / 15.0f;   // Resonance: 15 = the filter's own threshold of self-oscillation
    p[2] = float(std::clamp<int>(st[5], 0, 15)) / 15.0f;   // Drive
    p[3] = float(tm.mode);                                  // Mode
    if (tm.p4 >= 0.0f) p[4] = tm.p4;                       // Character / Comp / Morph
    p[5] = float(impl_->quality);                           // Quality
    p[7] = 0.0f;                                            // Output
    p[8] = 0.0f;                                            // Bypass
    p[11] = float(std::clamp<int>(st[3], 0, 15)) * 6.0f / 15.0f;   // envelope depth, octaves
    p[12] = float(std::clamp<int>(st[4], 1, 5000));          // envelope decay, ms
    p[13] = float(std::clamp<int>(st[6], 0, 15)) / 15.0f;   // key tracking
    p[14] = float(note_hz);
    if (retrigger) { L.trig += 1.0f; if (L.trig > 8388608.0f) L.trig = 1.0f; }
    p[15] = L.trig;
}

void EmberLaneFilters::process(int lane, float* buf, int n) {
    if (lane < 0 || lane >= kLanes || n <= 0) return;
    Impl::Lane& L = impl_->lane[lane];
    Impl::Inst& in = impl_->inst[lane][L.script];
    if (!in.ready.load(std::memory_order_acquire) || in.dead.load(std::memory_order_relaxed)) return;
    if (n > Impl::PocketBlock) n = Impl::PocketBlock;
    std::memcpy(impl_->scratch, buf, size_t(n) * sizeof(float));
    float* inp[1] = {impl_->scratch};
    float* outp[1] = {buf};
    ember::ext_audio::AudioContext ctx;
    ctx.sample_rate = impl_->rate;
    ctx.block_size = n;
    ctx.num_input_channels = 1;
    ctx.num_output_channels = 1;
    ctx.input_buffer_ptr = reinterpret_cast<std::int64_t>(inp);
    ctx.output_buffer_ptr = reinterpret_cast<std::int64_t>(outp);
    ctx.sample_precision = 32;
    ctx.parameter_count = kParams;
    ctx.parameter_values_ptr = reinterpret_cast<std::int64_t>(L.params);
    bool ok;
    {
        EmberVst3::ScopedDenormalDisabler ftz;
        ok = in.run->process32(ctx, n, kBudget);
    }
    if (!ok) {
        std::memcpy(buf, impl_->scratch, size_t(n) * sizeof(float));
        in.dead.store(true, std::memory_order_relaxed);
        dead_.fetch_add(1, std::memory_order_relaxed);
    }
}

const float* EmberLaneFilters::params_for_test(int lane) const { return impl_->lane[lane].params; }

}  // namespace ember::pocket
