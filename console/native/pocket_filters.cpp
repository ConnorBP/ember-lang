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
constexpr int kReverbIdx = 4, kGlueIdx = 5;
constexpr std::int64_t kBudget = 1LL << 44;   // our own scripts are trusted: the budget only stops a bug

// bus_glue.ember presets (plan_MUSIC_MIX S5): Threshold, Ratio, Attack, Release, Knee, Makeup
struct GluePreset { float thresh, ratio, attack, release, knee, makeup; };
constexpr GluePreset kGluePresets[4] = {
    {0.0f,   1.0f, 12.0f, 120.0f, 6.0f, 0.0f},   // 0: off (unity compression so kick ducking can run alone)
    {-14.0f, 2.5f, 12.0f, 120.0f, 6.0f, 1.5f},   // 1: gentle
    {-18.0f, 3.0f, 15.0f, 160.0f, 8.0f, 2.5f},   // 2: warm
    {-16.0f, 4.0f, 25.0f,  90.0f, 4.0f, 2.0f},   // 3: punch
};

}  // namespace

struct EmberLaneFilters::Impl {
    struct Inst {
        std::unique_ptr<fp::aot::Instance> run;   // one per lane and script: its own globals (the filter state)
        std::atomic<bool> ready{false};
        std::atomic<bool> dead{false};
        float defaults[kParams] = {};
    };
    Inst inst[kLanes][kScripts];
    Inst reverb;
    Inst glue;
    float reverb_params[kParams] = {};
    float glue_params[kParams] = {};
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
    auto init_mix = [&](Impl::Inst& in, float* params, int idx) {
        if (std::size_t(idx) >= n) { I.failed.fetch_add(1); in.dead.store(true); return; }
        in.run.reset(new fp::aot::Instance(*all[idx]));
        if (!in.run->ok()) {
            in.run.reset();
            in.dead.store(true);
            I.failed.fetch_add(1);
            I.errs += std::string("mix ") + all[idx]->name + ": the generated code does not fit this build; ";
            return;
        }
        for (std::size_t k = 0; k < all[idx]->param_count; ++k) {
            const fp::aot::Param& p = all[idx]->params[k];
            if (p.id < unsigned(kParams)) in.defaults[p.id] = p.def;
        }
        std::memcpy(params, in.defaults, kParams * sizeof(float));
        in.ready.store(true, std::memory_order_release);
    };
    init_mix(I.reverb, I.reverb_params, kReverbIdx);
    init_mix(I.glue, I.glue_params, kGlueIdx);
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
    if (!st || lane < 0 || lane >= kLanes || st[0] < 1 || st[0] > 8) return;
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
    p[14] = (std::isfinite(note_hz) && note_hz > 0.0) ? float(note_hz) : 0.0f;
    if (retrigger) { L.trig += 1.0f; if (L.trig > 8388608.0f) L.trig = 1.0f; }
    p[15] = L.trig;
}

void EmberLaneFilters::process(int lane, float* buf, int n) {
    if (!buf || lane < 0 || lane >= kLanes || n <= 0) return;
    Impl::Lane& L = impl_->lane[lane];
    if (!L.init || L.script < 0 || L.script >= kScripts) return;
    Impl::Inst& in = impl_->inst[lane][L.script];
    if (!in.ready.load(std::memory_order_acquire) || in.dead.load(std::memory_order_relaxed)) return;
    for (int off = 0; off < n; ) {
        const int chunk = std::min(n - off, int(Impl::PocketBlock));
        float* dst = buf + off;
        std::memcpy(impl_->scratch, dst, size_t(chunk) * sizeof(float));
        float* inp[1] = {impl_->scratch};
        float* outp[1] = {dst};
        ember::ext_audio::AudioContext ctx;
        ctx.sample_rate = impl_->rate;
        ctx.block_size = chunk;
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
            ok = in.run->process32(ctx, chunk, kBudget);
        }
        if (!ok) {
            std::memcpy(dst, impl_->scratch, size_t(chunk) * sizeof(float));
            in.dead.store(true, std::memory_order_relaxed);
            dead_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        off += chunk;
    }
}

bool EmberLaneFilters::reverb_available() const {
    return impl_->reverb.ready.load(std::memory_order_acquire) && !impl_->reverb.dead.load(std::memory_order_relaxed);
}

bool EmberLaneFilters::glue_available() const {
    return impl_->glue.ready.load(std::memory_order_acquire) && !impl_->glue.dead.load(std::memory_order_relaxed);
}

void EmberLaneFilters::reverb_process(const float* in, float* out, int n, int size, int damp) {
    if (!in || !out || n <= 0) return;
    Impl& I = *impl_;
    if (!I.reverb.ready.load(std::memory_order_acquire) || I.reverb.dead.load(std::memory_order_relaxed)) {
        std::memset(out, 0, size_t(n) * sizeof(float));
        return;
    }
    float* p = I.reverb_params;
    p[0] = float(std::clamp(size, 0, 15)) / 15.0f;   // Size
    p[1] = float(std::clamp(damp, 0, 15)) / 15.0f;   // Damp
    p[2] = 1.0f;                                     // Mix: 100% wet on the parallel send bus
    p[5] = 1.0f;                                     // Quality: with the diffusers, on every machine (see the header)
    p[8] = 0.0f;                                     // Bypass
    for (int off = 0; off < n; ) {
        const int chunk = std::min(n - off, int(Impl::PocketBlock));
        const float* inp[1] = {in + off};
        float* outp[1] = {out + off};
        ember::ext_audio::AudioContext ctx;
        ctx.sample_rate = I.rate;
        ctx.block_size = chunk;
        ctx.num_input_channels = 1;
        ctx.num_output_channels = 1;
        ctx.input_buffer_ptr = reinterpret_cast<std::int64_t>(inp);
        ctx.output_buffer_ptr = reinterpret_cast<std::int64_t>(outp);
        ctx.sample_precision = 32;
        ctx.parameter_count = 9;
        ctx.parameter_values_ptr = reinterpret_cast<std::int64_t>(p);
        bool ok;
        {
            EmberVst3::ScopedDenormalDisabler ftz;
            ok = I.reverb.run->process32(ctx, chunk, kBudget);
        }
        if (!ok) {
            std::memset(out + off, 0, size_t(n - off) * sizeof(float));
            I.reverb.dead.store(true, std::memory_order_relaxed);
            dead_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        off += chunk;
    }
}

void EmberLaneFilters::glue_process(float* buf, int n, int preset, int mix, int duck_amt, int duck_rel_ms, uint32_t kick_trig) {
    if (!buf || n <= 0) return;
    Impl& I = *impl_;
    if (!I.glue.ready.load(std::memory_order_acquire) || I.glue.dead.load(std::memory_order_relaxed)) return;
    const GluePreset& gp = kGluePresets[std::clamp(preset, 0, 3)];
    float* p = I.glue_params;
    p[0] = gp.thresh;
    p[1] = gp.ratio;
    p[2] = gp.attack;
    p[3] = gp.release;
    p[4] = gp.knee;
    p[5] = gp.makeup;
    p[6] = float(std::clamp(duck_amt, 0, 15)) / 15.0f;
    p[7] = float(std::clamp(duck_rel_ms, 20, 500));
    p[8] = 0.0f;
    p[9] = float(kick_trig > 8388608u ? (kick_trig % 8388608u) : kick_trig);
    // When glue is off and ducking runs alone, keep Mix at 1.0 so the duck envelope acts at full depth.
    p[10] = (preset <= 0) ? 1.0f : (float(std::clamp(mix, 0, 15)) / 15.0f);
    p[11] = 0.0f;
    p[12] = 1.0f;                                    // Quality: by level and peaks, on every machine (see the header)
    for (int off = 0; off < n; ) {
        const int chunk = std::min(n - off, int(Impl::PocketBlock));
        float* dst = buf + off;
        std::memcpy(I.scratch, dst, size_t(chunk) * sizeof(float));
        float* inp[1] = {I.scratch};
        float* outp[1] = {dst};
        ember::ext_audio::AudioContext ctx;
        ctx.sample_rate = I.rate;
        ctx.block_size = chunk;
        ctx.num_input_channels = 1;
        ctx.num_output_channels = 1;
        ctx.input_buffer_ptr = reinterpret_cast<std::int64_t>(inp);
        ctx.output_buffer_ptr = reinterpret_cast<std::int64_t>(outp);
        ctx.sample_precision = 32;
        ctx.parameter_count = 13;
        ctx.parameter_values_ptr = reinterpret_cast<std::int64_t>(p);
        bool ok;
        {
            EmberVst3::ScopedDenormalDisabler ftz;
            ok = I.glue.run->process32(ctx, chunk, kBudget);
        }
        if (!ok) {
            std::memcpy(dst, I.scratch, size_t(chunk) * sizeof(float));
            I.glue.dead.store(true, std::memory_order_relaxed);
            dead_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        off += chunk;
    }
}

// A new game must not hear the last one: the lanes' filter states and settings, the reverb's delay lines and the glue's envelopes (and its
// KickTrig counter) go back to what a new instance has. Called by the scheduler with its lock held, so no block runs at the same time;
// a memcpy of each script's initial globals, no allocation. A script that was marked dead stays dead (its code does not run).
void EmberLaneFilters::reset() {
    Impl& I = *impl_;
    for (int l = 0; l < kLanes; ++l) {
        for (int s = 0; s < kScripts; ++s) if (I.inst[l][s].run) I.inst[l][s].run->reset();
        I.lane[l] = Impl::Lane();
    }
    if (I.reverb.run) { I.reverb.run->reset(); std::memcpy(I.reverb_params, I.reverb.defaults, sizeof I.reverb_params); }
    if (I.glue.run) { I.glue.run->reset(); std::memcpy(I.glue_params, I.glue.defaults, sizeof I.glue_params); }
}

void EmberLaneFilters::glue_reset() {
    Impl& I = *impl_;
    if (I.glue.run) { I.glue.run->reset(); std::memcpy(I.glue_params, I.glue.defaults, sizeof I.glue_params); }
}

const float* EmberLaneFilters::params_for_test(int lane) const { return impl_->lane[lane].params; }

}  // namespace ember::pocket
