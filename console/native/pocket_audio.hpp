// console/native/pocket_audio.hpp - SDL-free chiptune synth + tick-timed note scheduler of the
// native Ember Pocket runtime.
//
// The native twin of web/console/audio.js startTime(frame) ("option A", plan_MUSIC_KIT.md 2.7):
// the console frame counter is anchored to the sample counter of the audio device, so a note
// queued on tick N starts at anchorS + (N - anchorF) * 735 samples (44100 / 60 = 735 exactly),
// whatever the size or rhythm of the SDL callbacks. Before this, every note started at the next
// callback, and on the ANS13 (dmix, callbacks in back-to-back pairs every ~21.3 ms) notes from
// ticks 16.7 ms apart snapped to a 21.3 ms grid ("chunky").
//
// Over-budget loops (two re-anchors < 120 ticks apart, the first anchor after a reset not counted) fall back to next-callback starts.
// Threads: queue()/clear_voices() run on the main thread, render()/note_callback() on the audio
// thread. One short mutex guards the voices, the pending queue and the anchor; nothing allocates.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace ember::pocket {

struct Voice {
    bool active = false;
    bool is_music = false;
    int wave = 0;           // 0=square, 1=pulse(25%), 2=triangle, 3=saw, 4=noise
    double f0 = 440.0;
    double f1 = 440.0;
    double phase = 0.0;
    double elapsed = 0.0;
    double duration = 0.1;
    double peak = 0.15;
    uint32_t lfsr = 0xACE1u;
    uint64_t born = 0;
};

class AudioScheduler {
public:
    static constexpr int kSampleRate = 44100;
    static constexpr int kMaxVoices = 8;
    static constexpr int kFields = 5;               // int32 per record: wave, f0, f1, ms, vol (= console kAudioFields)
    static constexpr int kMaxPending = 256;         // pending starts; a tick queues at most 40
    static constexpr int kTickSamples = kSampleRate / 60;   // 735, exact
    static constexpr int kReanchorAhead = kSampleRate / 10; // a start > 100 ms ahead re-anchors (audio.js: 0.1 s)
    static constexpr int kBaseLead = 529;           // 12 ms (audio.js re-anchors to now + 12 ms)
    // A burst is clamped so that kBaseLead + 2 * kMaxBurst (+ jitter) stays well below
    // kReanchorAhead: a larger lead would make every start look "too far ahead" and re-anchor
    // on every tick (an underrun or a suspend/resume must never wedge the scheduler).
    static constexpr int kMaxBurst = 1500;
    static constexpr int64_t kBurstWindowNs = 5000000000LL;  // the burst maximum forgets after 5-10 s
    // Over-budget detection: two re-anchors less than kUnstableFrames ticks apart mean the main
    // loop is not holding 60 Hz (the frame counter advances 735 samples per tick, the audio clock
    // more), so frame anchoring would clump notes. Notes then start at the next callback (the old
    // behaviour) until the anchor has held for kStableFrames ticks.
    static constexpr int kUnstableFrames = 120;
    static constexpr int kStableFrames = 240;

    std::atomic<bool> muted{false};
    bool even = true;   // false: the old behaviour, a note starts at the next callback

    // Until a burst has been measured the lead assumes two buffers back to back (dmix pairs).
    void set_buffer_samples(int n) { initial_burst_ = std::clamp(2 * n, 0, kMaxBurst); }

    // Samples rendered so far (the audio clock).
    int64_t position() { std::lock_guard<std::mutex> lk(mtx_); return pos_; }
    int lead_samples() const {
        return kBaseLead + std::max(initial_burst_, observed_burst_.load(std::memory_order_relaxed));
    }
    int dropped() { std::lock_guard<std::mutex> lk(mtx_); return dropped_; }
    bool unstable() { std::lock_guard<std::mutex> lk(mtx_); return unstable_; }

    void clear_voices() {
        std::lock_guard<std::mutex> lk(mtx_);
        for (int i = 0; i < kMaxVoices; ++i) voices_[i].active = false;
        pend_n_ = 0;
        anchored_ = false;
        anchor_first_ = false;
        unstable_ = false;
    }

    // Main thread. aq = records of kFields int32; records at index >= music_from are music.
    // frame = the main loop's monotonic tick counter.
    // backlog = ticks the main loop still owes after this one (catch-up after a stall or a cart
    // load). While it is > 0 the loop runs ticks back to back with almost no audio time passing,
    // so anchoring on one of them would pin the anchor to the oldest backlog tick and push every
    // later tick's start ahead of the audio clock. Such a tick that cannot use the current
    // anchor starts at the next callback and drops the anchor; the first tick without backlog
    // anchors afresh (and a deferred anchor never counts towards the over-budget detection).
    void queue(const int32_t* aq, int count, int music_from, int64_t frame, int backlog = 0) {
        if (!aq || count <= 0 || muted.load(std::memory_order_relaxed)) return;
        std::lock_guard<std::mutex> lk(mtx_);
        int64_t t = 0;
        if (even) {
            const int64_t now = pos_;
            t = anchored_ ? anchorS_ + (frame - anchorF_) * kTickSamples : -1;
            if (!anchored_ || frame < lastF_ || t < now || t > now + kReanchorAhead) {
                if (backlog > 0) {
                    anchored_ = false;       // catch-up tick: no anchor now, next callback start
                    t = -1;
                } else {
                    if (anchored_ && !anchor_first_ && frame >= lastF_ && frame - anchorF_ < kUnstableFrames) {
                        unstable_ = true;
                    }
                    anchor_first_ = !anchored_;
                    anchorS_ = now + lead_samples();
                    anchorF_ = frame;
                    anchored_ = true;
                    t = anchorS_;
                }
            } else if (unstable_ && frame - anchorF_ >= kStableFrames) {
                unstable_ = false;
            }
            lastF_ = frame;
            if (unstable_) t = -1;   // over budget: start at the next callback (the anchor is still tracked)
        }
        for (int i = 0; i < count; ++i) {
            const int32_t* e = aq + i * kFields;
            const int vol = std::clamp(int(e[4]), 0, 15);
            if (vol <= 0) continue;
            Pending p;
            p.target = t;
            p.wave = e[0];
            p.f0 = double(std::clamp(int(e[1]), 20, 20000));
            p.f1 = double(std::clamp(int(e[2]), 20, 20000));
            p.dur = double(std::clamp(int(e[3]), 1, 2000)) / 1000.0;
            p.peak = (double(vol) / 15.0) * 0.18;
            p.music = (i >= music_from);
            if (!even) { start_voice(p); continue; }
            if (pend_n_ >= kMaxPending) { ++dropped_; continue; }
            int k = pend_n_++;      // stable insert by target: arrival order breaks ties
            while (k > 0 && pend_[k - 1].target > p.target) { pend_[k] = pend_[k - 1]; --k; }
            pend_[k] = p;
        }
    }

    // Audio thread. Optional burst measurement: callbacks arriving within ~2 ms of the previous
    // one form a burst; the largest recent burst (in samples, clamped to kMaxBurst) grows the
    // re-anchor lead. The maximum is windowed (current + previous 5 s window) so one hiccup does
    // not inflate the lead for the whole session. The first 300 ms are ignored (the device
    // prefills its buffer at open). Only the audio thread calls this.
    void note_callback(int nsamples, int64_t now_ns) {
        if (first_ns_ < 0) { first_ns_ = now_ns; win_ns_ = now_ns; }
        if (last_ns_ >= 0 && now_ns - last_ns_ < 2000000) run_ += nsamples; else run_ = nsamples;
        last_ns_ = now_ns;
        if (now_ns - win_ns_ >= kBurstWindowNs) {
            prev_burst_ = (now_ns - win_ns_ >= 2 * kBurstWindowNs) ? 0 : cur_burst_;
            cur_burst_ = 0;
            win_ns_ = now_ns;
        }
        if (now_ns - first_ns_ >= 300000000) cur_burst_ = std::max(cur_burst_, std::min(run_, kMaxBurst));
        observed_burst_.store(std::max(cur_burst_, prev_burst_), std::memory_order_relaxed);
    }

    // Audio thread (SDL callback), or a test. Always advances the clock, also when muted.
    void render(float* out, int nsamples) {
        if (!out || nsamples <= 0) return;
        std::memset(out, 0, size_t(nsamples) * sizeof(float));
        std::lock_guard<std::mutex> lk(mtx_);
        if (muted.load(std::memory_order_relaxed)) {
            pend_n_ = 0;
            pos_ += nsamples;
            return;
        }
        int i = 0;
        while (i < nsamples) {
            int n_started = 0;
            while (n_started < pend_n_ && pend_[n_started].target <= pos_ + i) {
                start_voice(pend_[n_started]);   // targets in the past start at this block's first sample
                ++n_started;
            }
            if (n_started > 0) {
                std::memmove(pend_, pend_ + n_started, size_t(pend_n_ - n_started) * sizeof(Pending));
                pend_n_ -= n_started;
            }
            int end = nsamples;
            if (pend_n_ > 0) end = int(std::min<int64_t>(end, pend_[0].target - pos_));
            mix(out, i, end);
            i = end;
        }
        pos_ += nsamples;
    }

private:
    struct Pending {
        int64_t target = 0;
        int wave = 0;
        double f0 = 440.0, f1 = 440.0, dur = 0.1, peak = 0.15;
        bool music = false;
    };

    // Free slot, else the oldest music voice, else the oldest voice (web: musicFirst).
    void start_voice(const Pending& p) {
        int slot = -1;
        for (int v = 0; v < kMaxVoices; ++v) {   // a voice whose duration has elapsed is free too
            if (!voices_[v].active || voices_[v].elapsed >= voices_[v].duration) { slot = v; break; }
        }
        if (slot < 0) {
            int oldest_music = -1, oldest_any = 0;
            for (int v = 0; v < kMaxVoices; ++v) {
                if (voices_[v].born < voices_[oldest_any].born) oldest_any = v;
                if (voices_[v].is_music &&
                    (oldest_music < 0 || voices_[v].born < voices_[oldest_music].born)) {
                    oldest_music = v;
                }
            }
            slot = (oldest_music >= 0) ? oldest_music : oldest_any;
        }
        Voice& dst = voices_[slot];
        dst.active = true;
        dst.is_music = p.music;
        dst.wave = p.wave;
        dst.f0 = p.f0;
        dst.f1 = p.f1;
        dst.phase = 0.0;
        dst.elapsed = 0.0;
        dst.duration = p.dur;
        dst.peak = p.peak;
        dst.lfsr = 0xACE1u ^ uint32_t(++seq_ * 2654435761u);
        if (dst.lfsr == 0) dst.lfsr = 0xACE1u;
        dst.born = seq_;
    }

    void mix(float* out, int from, int to) {
        const double dt = 1.0 / double(kSampleRate);
        for (int i = from; i < to; ++i) {
            double mix = 0.0;
            for (int v = 0; v < kMaxVoices; ++v) {
                Voice& vc = voices_[v];
                if (!vc.active) continue;
                if (vc.elapsed >= vc.duration) {
                    vc.active = false;
                    continue;
                }
                const double u = vc.elapsed / vc.duration;
                const double freq = (vc.f0 == vc.f1)
                    ? vc.f0
                    : vc.f0 * std::pow(vc.f1 / vc.f0, u);
                vc.phase += freq * dt;
                if (vc.phase >= 1.0) vc.phase -= std::floor(vc.phase);

                double sample = 0.0;
                switch (vc.wave) {
                    case 1:  // 25% pulse
                        sample = (vc.phase < 0.25) ? 1.0 : -1.0;
                        break;
                    case 2:  // triangle
                        sample = 1.0 - 4.0 * std::fabs(vc.phase - 0.5);
                        break;
                    case 3:  // sawtooth
                        sample = 2.0 * vc.phase - 1.0;
                        break;
                    case 4:  // white noise (LFSR stepped with freq)
                        if (vc.phase < freq * dt * 2.0) {
                            uint32_t bit = ((vc.lfsr >> 0) ^ (vc.lfsr >> 2) ^
                                            (vc.lfsr >> 3) ^ (vc.lfsr >> 5)) & 1u;
                            vc.lfsr = (vc.lfsr >> 1) | (bit << 15);
                        }
                        sample = (vc.lfsr & 1u) ? 0.8 : -0.8;
                        break;
                    default: // 0: 50% square
                        sample = (vc.phase < 0.5) ? 1.0 : -1.0;
                        break;
                }

                // Envelope: 3ms attack, sustain to 70%, release to 100%.
                double env = 1.0;
                if (vc.elapsed < 0.003) {
                    env = vc.elapsed / 0.003;
                } else if (u > 0.7) {
                    env = (1.0 - u) / 0.3;
                }
                mix += sample * vc.peak * env;
                vc.elapsed += dt;
            }
            // Soft clip.
            if (mix > 0.95) mix = 0.95;
            if (mix < -0.95) mix = -0.95;
            out[i] = float(mix);
        }
    }

    std::mutex mtx_;
    Voice voices_[kMaxVoices];
    Pending pend_[kMaxPending];
    int pend_n_ = 0;
    int dropped_ = 0;
    uint64_t seq_ = 0;
    int64_t pos_ = 0;                // samples rendered (the audio clock)
    bool anchored_ = false;
    bool anchor_first_ = false;      // the current anchor is the first since clear_voices / a deferral
    int64_t anchorS_ = 0, anchorF_ = 0, lastF_ = 0;
    // Re-anchor lead = 12 ms + the largest burst. The rendered counter does not advance smoothly:
    // callbacks arriving back to back (dmix on the ANS13) each render a block at once, so right
    // after a re-anchor the counter can jump by one whole burst before the next tick arrives; a
    // lead of only 12 ms would then put that tick's start in the past and re-anchor again.
    int initial_burst_ = 1024;       // until measured: two obtained buffers
    std::atomic<int> observed_burst_{0};
    int64_t first_ns_ = -1, last_ns_ = -1, win_ns_ = 0;
    int cur_burst_ = 0, prev_burst_ = 0;
    bool unstable_ = false;
    int run_ = 0;
};

}  // namespace ember::pocket
