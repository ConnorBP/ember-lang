// safety_limiter.hpp - the output safety stage shared by Ember's plugins. It is the last thing in the chain and is plain
// C++, not an Ember script, so a broken script cannot take it down.
//
//   guard      non-finite samples become silence. Always on, even with the limiter off.
//   DC servo   a constant offset (a filter or script stuck at a value) that stays for a third of a second is taken out,
//              blended in over 100 ms, and let go again once the offset is gone. Limiter on only.
//   limiter    look-ahead peak limiter, stereo-linked, sample peak (no true-peak: a -1 dBFS ceiling leaves the room an
//              inter-sample peak needs, and oversampled detection would cost more than the problem is worth). The gain
//              is the minimum of the wanted gain over the look-ahead window, smoothed by a box filter of the same
//              length, so no sample ever exceeds the ceiling and there is no click. The release is a linear rise.
//              Not acting means a gain of exactly 1.0: the output is then the input delayed, bit for bit.
//   runaway    a signal that stays more than 12 dB over the ceiling for 0.4 s is faded to silence over 50 ms, the stage
//              says so (tripped()), and it fades back in over 100 ms once the input has been under the ceiling for 1 s
//              or when reset() is called. Limiter on only.
//
// Latency is constant (kLatency samples at every sample rate, limiter on or off, so the host never has to be told of a
// change at run time). One stage serves 1 or 2 channels. No allocation or lock in process().
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace shell {

class SafetyLimiter {
public:
    static constexpr int kWindow = 65;                    // look-ahead window in samples
    static constexpr int kLatency = kWindow - 1;          // delay of the signal
    static constexpr int kRing = 128;

    void prepare(double sampleRate, int channels) {
        sr_ = sampleRate; nch_ = channels < 1 ? 1 : (channels > 2 ? 2 : channels);
        reset_state();
        dcA_ = 1.0 - std::exp(-1.0 / (0.1 * sr_));
        dcOnN_ = int(0.3 * sr_); dcOffN_ = int(0.5 * sr_); dcBlendStep_ = 1.0 / (0.1 * sr_);
        runOverN_ = int(0.4 * sr_); runSaneN_ = int(1.0 * sr_);
        fadeDown_ = 1.0 / (0.05 * sr_); fadeUp_ = 1.0 / (0.1 * sr_);
    }
    void reset_state() {
        for (auto& c : dly_) for (auto& v : c) v = 0.0;
        for (auto& v : minVal_) v = 1.0;
        for (auto& v : minIdx_) v = 0;
        for (auto& v : boxRing_) v = 1.0;
        w_ = 0; head_ = tail_ = 0; sample_ = 0;
        gPrev_ = 1.0; safeGain_ = 1.0; tripped_ = false; overCount_ = saneCount_ = 0;
        for (int c = 0; c < 2; ++c) { dcAvg_[c] = 0.0; }
        dcEngaged_ = false; dcOn_ = dcOff_ = 0; dcBlend_ = 0.0;
        grDb_.store(0.0f); trippedA_.store(false); nonFinite_.store(0);
    }

    // settings: ceiling in dBFS (<= 0), release in ms
    void set(bool limiterOn, double ceilingDb, double releaseMs) {
        on_ = limiterOn;
        ceil_ = std::pow(10.0, std::min(0.0, ceilingDb) / 20.0);
        relStep_ = 1.0 / std::max(1.0, releaseMs * 0.001 * sr_);
    }
    // another thread: the user clicked the SAFETY mark
    void requestReset() { resetReq_.store(true, std::memory_order_relaxed); }

    // readable from any thread
    double gainReductionDb() const { return grDb_.load(std::memory_order_relaxed); }
    bool tripped() const { return trippedA_.load(std::memory_order_relaxed); }
    std::uint64_t nonFiniteCount() const { return nonFinite_.load(std::memory_order_relaxed); }

    // One frame in, one frame out (nch values each). in and out may be the same.
    template <class T>
    void frame(const T* in, T* out) noexcept {
        double x[2] = {0, 0};
        bool bad = false;
        for (int c = 0; c < nch_; ++c) {
            double v = double(in[c]);
            if (!std::isfinite(v)) { v = 0.0; bad = true; }
            x[c] = v;
        }
        if (bad) nonFinite_.fetch_add(1, std::memory_order_relaxed);
        if (resetReq_.exchange(false, std::memory_order_relaxed)) { tripped_ = false; overCount_ = 0; saneCount_ = 0; }

        // DC servo
        if (on_) {
            double mx = 0;
            for (int c = 0; c < nch_; ++c) { dcAvg_[c] += (x[c] - dcAvg_[c]) * dcA_; mx = std::max(mx, std::fabs(dcAvg_[c])); }
            if (!dcEngaged_) { dcOn_ = mx > 0.05 ? dcOn_ + 1 : 0; if (dcOn_ >= dcOnN_) { dcEngaged_ = true; dcOff_ = 0; } }
            else { dcOff_ = mx < 0.01 ? dcOff_ + 1 : 0; if (dcOff_ >= dcOffN_) { dcEngaged_ = false; dcOn_ = 0; } }
        } else {
            dcEngaged_ = false; dcOn_ = 0;
        }
        dcBlend_ = dcEngaged_ ? std::min(1.0, dcBlend_ + dcBlendStep_) : std::max(0.0, dcBlend_ - dcBlendStep_);
        if (dcBlend_ > 0.0) for (int c = 0; c < nch_; ++c) x[c] -= dcAvg_[c] * dcBlend_;

        // wanted gain for this frame (stereo-linked)
        double p = 0;
        for (int c = 0; c < nch_; ++c) p = std::max(p, std::fabs(x[c]));
        const double need = p > ceil_ ? ceil_ / p : 1.0;

        // runaway
        if (on_) {
            if (need < 0.25) { ++overCount_; saneCount_ = 0; if (!tripped_ && overCount_ >= runOverN_) tripped_ = true; }
            else {
                overCount_ = std::max(0, overCount_ - 1);
                if (p <= ceil_) { if (tripped_ && ++saneCount_ >= runSaneN_) { tripped_ = false; saneCount_ = 0; overCount_ = 0; } }
                else saneCount_ = 0;
            }
        } else { tripped_ = false; overCount_ = 0; saneCount_ = 0; }
        safeGain_ = tripped_ ? std::max(0.0, safeGain_ - fadeDown_) : std::min(1.0, safeGain_ + fadeUp_);
        trippedA_.store(tripped_ || safeGain_ < 1.0, std::memory_order_relaxed);

        // sliding minimum of `need` over the window (monotonic queue: ring of indices and values)
        while (head_ != tail_ && minVal_[(tail_ - 1) & (kRing - 1)] >= need) --tail_;
        minVal_[tail_ & (kRing - 1)] = need; minIdx_[tail_ & (kRing - 1)] = sample_; ++tail_;
        while (minIdx_[head_ & (kRing - 1)] <= sample_ - kWindow) ++head_;
        const double mn = minVal_[head_ & (kRing - 1)];
        boxRing_[int(w_ % kWindow)] = mn;
        double sum = 0; for (int k = 0; k < kWindow; ++k) sum += boxRing_[k];
        const double box = sum / double(kWindow);

        double g = 1.0;
        if (on_) {
            g = std::min(box, gPrev_ + relStep_);
            if (g > 1.0) g = 1.0;
            gPrev_ = g;
        } else {
            gPrev_ = 1.0;
        }
        grDb_.store(g < 1.0 ? float(-20.0 * std::log10(g)) : 0.0f, std::memory_order_relaxed);

        // delay line: write the (DC-corrected) frame, read the one kLatency frames ago
        const int rd = int((w_ + kRing - kLatency) & (kRing - 1));
        const int wr = int(w_ & (kRing - 1));
        for (int c = 0; c < nch_; ++c) {
            dly_[c][wr] = x[c];
            const double d = dly_[c][rd];
            out[c] = T(g == 1.0 && safeGain_ == 1.0 ? d : d * g * safeGain_);
        }
        ++w_; ++sample_;
    }

private:
    double sr_ {48000.0};
    int nch_ {2};
    bool on_ {true};
    double ceil_ {0.8912509381337456};      // -1 dBFS
    double relStep_ {1.0 / 4800.0};
    double dly_[2][kRing] {};
    double minVal_[kRing] {};
    long long minIdx_[kRing] {};
    double boxRing_[kWindow] {};
    long long w_ {0};
    long long head_ {0}, tail_ {0}, sample_ {0};
    double gPrev_ {1.0}, safeGain_ {1.0};
    bool tripped_ {false};
    int overCount_ {0}, saneCount_ {0};
    int runOverN_ {19200}, runSaneN_ {48000};
    double fadeDown_ {1.0 / 2400.0}, fadeUp_ {1.0 / 4800.0};
    double dcAvg_[2] {0, 0}, dcA_ {0.0002}, dcBlend_ {0}, dcBlendStep_ {1.0 / 4800.0};
    bool dcEngaged_ {false};
    int dcOn_ {0}, dcOff_ {0}, dcOnN_ {14400}, dcOffN_ {24000};
    std::atomic<float> grDb_ {0.0f};
    std::atomic<bool> trippedA_ {false}, resetReq_ {false};
    std::atomic<std::uint64_t> nonFinite_ {0};
};

} // namespace shell
