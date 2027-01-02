// console/native/alsa_out.hpp - the handheld's way to the speaker: the synth writes to ALSA itself instead of through SDL's audio (header only, no SDL).
//
// What SDL's ALSA driver costs a handheld and this does not: a thread that looks for new sound cards ten times a second (SDLHotplugALSA; SDL has no switch
// for it), two callbacks for every period of the card, and a sound thread that goes on writing silence when nothing sounds. The device is the same one SDL
// opens (AUDIODEV, else "default"), so the system's volume and its choice between speaker and headphones act on it as before.
//
// The sound thread sleeps when there is nothing to hear: kRest seconds with no voice, no note to come and no tail of an effect (AudioScheduler::at_rest),
// or as long in a pause. It then stops writing; wake() (the main thread, after it queued notes) gets it going again. Before the first new sample it
// fills the card's buffer with silence once more: the first note comes as late after its tick as any other note does, and the next ones keep the beat.
//
// libasound is opened by name at run time: no header, no link, and a system without it (or one whose device refuses) keeps SDL's way.
#pragma once

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <dlfcn.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "pocket_audio.hpp"

namespace ember::pocket {

// The few calls of libasound that are needed, by their C types. A test puts its own in.
struct AlsaApi {
    int (*open)(void** pcm, const char* name, int stream, int mode) = nullptr;
    int (*close)(void* pcm) = nullptr;
    long (*writei)(void* pcm, const void* buf, unsigned long frames) = nullptr;
    int (*recover)(void* pcm, int err, int silent) = nullptr;
    int (*prepare)(void* pcm) = nullptr;
    int (*drop)(void* pcm) = nullptr;
    int (*hw_params_malloc)(void** p) = nullptr;
    void (*hw_params_free)(void* p) = nullptr;
    int (*hw_params_any)(void* pcm, void* p) = nullptr;
    int (*hw_params_set_access)(void* pcm, void* p, int access) = nullptr;
    int (*hw_params_set_format)(void* pcm, void* p, int format) = nullptr;
    int (*hw_params_set_channels)(void* pcm, void* p, unsigned n) = nullptr;
    int (*hw_params_set_rate_near)(void* pcm, void* p, unsigned* rate, int* dir) = nullptr;
    int (*hw_params_set_period_size_near)(void* pcm, void* p, unsigned long* frames, int* dir) = nullptr;
    int (*hw_params_set_periods_near)(void* pcm, void* p, unsigned* n, int* dir) = nullptr;
    int (*hw_params)(void* pcm, void* p) = nullptr;
    int (*hw_params_get_period_size)(const void* p, unsigned long* frames, int* dir) = nullptr;
    int (*hw_params_get_buffer_size)(const void* p, unsigned long* frames) = nullptr;
    int (*sw_params_malloc)(void** p) = nullptr;
    void (*sw_params_free)(void* p) = nullptr;
    int (*sw_params_current)(void* pcm, void* p) = nullptr;
    int (*sw_params_set_start_threshold)(void* pcm, void* p, unsigned long frames) = nullptr;
    int (*sw_params_set_avail_min)(void* pcm, void* p, unsigned long frames) = nullptr;
    int (*sw_params)(void* pcm, void* p) = nullptr;

    // The system's libasound. The library stays loaded for the rest of the process.
    bool load() {
#if defined(__linux__)
        void* l = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
        if (!l) return false;
        bool ok = true;
        auto get = [&](auto& f, const char* name) { void* p = dlsym(l, name); if (!p) ok = false; std::memcpy(&f, &p, sizeof p); };
#define EMBER_ALSA(n) get(n, "snd_pcm_" #n)
        EMBER_ALSA(open); EMBER_ALSA(close); EMBER_ALSA(writei); EMBER_ALSA(recover); EMBER_ALSA(prepare); EMBER_ALSA(drop);
        EMBER_ALSA(hw_params_malloc); EMBER_ALSA(hw_params_free); EMBER_ALSA(hw_params_any); EMBER_ALSA(hw_params_set_access); EMBER_ALSA(hw_params_set_format);
        EMBER_ALSA(hw_params_set_channels); EMBER_ALSA(hw_params_set_rate_near); EMBER_ALSA(hw_params_set_period_size_near); EMBER_ALSA(hw_params_set_periods_near);
        EMBER_ALSA(hw_params); EMBER_ALSA(hw_params_get_period_size); EMBER_ALSA(hw_params_get_buffer_size);
        EMBER_ALSA(sw_params_malloc); EMBER_ALSA(sw_params_free); EMBER_ALSA(sw_params_current); EMBER_ALSA(sw_params_set_start_threshold);
        EMBER_ALSA(sw_params_set_avail_min); EMBER_ALSA(sw_params);
#undef EMBER_ALSA
        return ok;
#else
        return false;
#endif
    }
};

class AlsaOut {
public:
    static constexpr double kRest = 0.5;       // seconds of true silence, or of a pause, until the thread sleeps
    static constexpr int kFade = 256;          // samples over which a pause takes the sound away and brings it back

    ~AlsaOut() { stop(); }

    // Opens the device, 32-bit stereo; `period` is a wish (SDL's own: two periods of it). False: nothing is open, SDL can have its turn.
    bool open(const AlsaApi& api, const std::string& device, int rate, int period) {
        api_ = api; device_ = device; want_rate_ = rate; want_period_ = period;
        return open_device();
    }
    int rate() const { return rate_; }
    int block() const { return block_; }
    int buffer() const { return buffer_; }

    void start(AudioScheduler* s) {
        sched_ = s;
        thread_ = std::thread([this] { run(); });
    }
    void stop() {
        if (thread_.joinable()) {
            { std::lock_guard<std::mutex> lk(m_); quit_ = true; }
            cv_.notify_all();
            thread_.join();
        }
        close_device();
    }
    // Main thread, after AudioScheduler::queue(): a sleeping thread goes on when there is something to play.
    void wake() {
        if (!asleep_.load()) return;
        std::lock_guard<std::mutex> lk(m_);
        if (!asleep_.load(std::memory_order_relaxed) || held_ || sched_->at_rest()) return;
        rouse_locked();
    }
    // A screen of the console is up, or the program went to the background: the synth stands still and goes on from the same sample.
    void hold(bool on) {
        std::lock_guard<std::mutex> lk(m_);
        if (held_ == on) return;
        held_ = on;
        if (!on && asleep_.load(std::memory_order_relaxed) && !sched_->at_rest()) rouse_locked();
    }
    bool asleep() const { return asleep_.load(std::memory_order_acquire); }
    int64_t sleeps() const { return sleeps_.load(std::memory_order_relaxed); }
    int64_t underruns() const { return underruns_.load(std::memory_order_relaxed); }      // while it was awake
    int64_t blocks() const { return blocks_.load(std::memory_order_relaxed); }

private:
    void rouse_locked() {
        // the card's buffer is empty: as much silence goes first as lies in it when the sound runs; the synth's clock stands still for so long
        lead_in_ = buffer_;
        asleep_.store(false, std::memory_order_release);
        cv_.notify_all();
    }
    bool open_device() {
        void* h = nullptr;
        if (api_.open(&h, device_.c_str(), 0 /* playback */, 0) < 0 || !h) return false;
        void *p = nullptr, *s = nullptr;
        unsigned rate = unsigned(want_rate_), periods = 2;
        unsigned long per = (unsigned long)want_period_, buf = 0;
        bool ok = api_.hw_params_malloc(&p) >= 0 && p && api_.hw_params_any(h, p) >= 0 && api_.hw_params_set_access(h, p, 3 /* rw interleaved */) >= 0 &&
                  api_.hw_params_set_format(h, p, 10 /* S32_LE */) >= 0 && api_.hw_params_set_channels(h, p, 2) >= 0 &&
                  api_.hw_params_set_rate_near(h, p, &rate, nullptr) >= 0 && api_.hw_params_set_period_size_near(h, p, &per, nullptr) >= 0 &&
                  api_.hw_params_set_periods_near(h, p, &periods, nullptr) >= 0 && api_.hw_params(h, p) >= 0 &&
                  api_.hw_params_get_period_size(p, &per, nullptr) >= 0 && api_.hw_params_get_buffer_size(p, &buf) >= 0;
        if (p) api_.hw_params_free(p);
        ok = ok && rate >= unsigned(AudioScheduler::kMinRate) && rate <= unsigned(AudioScheduler::kMaxRate) && per >= 32 && buf >= 2 * 32 && buf <= 32768;
        const int block = int(std::clamp<unsigned long>(per, 256, 2048));
        ok = ok && api_.sw_params_malloc(&s) >= 0 && s && api_.sw_params_current(h, s) >= 0 && api_.sw_params_set_start_threshold(h, s, 1) >= 0 &&
             api_.sw_params_set_avail_min(h, s, (unsigned long)std::min<unsigned long>(unsigned(block), buf)) >= 0 && api_.sw_params(h, s) >= 0;
        if (s) api_.sw_params_free(s);
        if (!ok) { api_.close(h); return false; }
        pcm_ = h; rate_ = int(rate); buffer_ = int(buf); block_ = block;
        return true;
    }
    void close_device() { if (pcm_) { api_.close(pcm_); pcm_ = nullptr; } }

    static int64_t ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

    void run() {
#if defined(__linux__)
        setpriority(PRIO_PROCESS, id_t(syscall(SYS_gettid)), -19);      // what SDL asks for its sound thread; without the right to it nothing changes
#endif
        std::vector<float> x(static_cast<size_t>(block_));
        std::vector<int32_t> out(static_cast<size_t>(block_) * 2);
        const int64_t rest = std::max<int64_t>(int64_t(kRest * rate_), 2 * buffer_);
        int64_t quiet = 0;            // samples written since the last one that could be heard
        bool was_held = false;
        int lead_in = 0;
        for (;;) {
            bool held;
            {
                std::unique_lock<std::mutex> lk(m_);
                if (quit_) break;
                held = held_;
                // asleep_ is set before the last look: a note that is queued after this look finds it set, and wake() waits for m_
                bool sleep = quiet >= rest;
                if (sleep) { asleep_.store(true); sleep = held || sched_->at_rest(); if (!sleep) { asleep_.store(false); quiet = 0; } }
                if (sleep) {
                    sleeps_.fetch_add(1, std::memory_order_relaxed);
                    if (pcm_) api_.drop(pcm_);        // the card's buffer holds nothing but silence by now
                    cv_.wait(lk, [this] { return quit_ || !asleep_.load(std::memory_order_relaxed); });
                    if (quit_) break;
                    lead_in = lead_in_;
                    held = held_;
                    quiet = 0;
                    sched_->forget_burst();
                    if (pcm_ && api_.prepare(pcm_) < 0) close_device();
                }
            }
            int n = block_;
            if (lead_in > 0) {
                n = std::min(n, lead_in);
                lead_in -= n;
                std::fill(x.begin(), x.begin() + n, 0.0f);
            } else if (held && was_held) {
                std::fill(x.begin(), x.end(), 0.0f);
                quiet += n;
            } else {
                sched_->note_callback(n, ns());
                sched_->render(x.data(), n);
                quiet = sched_->at_rest() ? quiet + n : 0;
                // a pause takes the sound away over a few milliseconds and brings it back the same way
                const int f = std::min(kFade, n);
                if (held) { for (int i = 0; i < f; ++i) x[size_t(i)] *= 1.0f - float(i) / float(f); std::fill(x.begin() + f, x.begin() + n, 0.0f); }
                else if (was_held) for (int i = 0; i < f; ++i) x[size_t(i)] *= float(i) / float(f);
                was_held = held;
            }
            kern::stereo32(x.data(), out.data(), n);
            write(out.data(), n);
            blocks_.fetch_add(1, std::memory_order_relaxed);
        }
    }
    void write(const int32_t* p, int n) {
        int fails = 0;
        while (n > 0) {
            if (!pcm_) {      // the device is gone: the music runs on in time, and every half second the device is asked for again
                std::this_thread::sleep_for(std::chrono::microseconds(int64_t(n) * 1000000 / rate_));
                lost_ += n;
                if (lost_ >= rate_ / 2) { lost_ = 0; const int r = rate_, b = block_; if (open_device() && (rate_ != r || block_ != b)) { close_device(); rate_ = r; block_ = b; } }
                return;
            }
            const long r = api_.writei(pcm_, p, (unsigned long)n);
            if (r >= 0) { p += 2 * r; n -= int(r); if (r == 0 && ++fails > 100) { close_device(); } continue; }
            if (r == -EAGAIN) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
            if (r == -EPIPE) underruns_.fetch_add(1, std::memory_order_relaxed);
            if (++fails > 8 || api_.recover(pcm_, int(r), 1) < 0) close_device();
        }
    }

    AlsaApi api_;
    std::string device_;
    int want_rate_ = 48000, want_period_ = 512;
    void* pcm_ = nullptr;
    int rate_ = 48000, block_ = 512, buffer_ = 1024;
    int64_t lost_ = 0;
    AudioScheduler* sched_ = nullptr;
    std::thread thread_;
    std::mutex m_;
    std::condition_variable cv_;
    bool quit_ = false, held_ = false;
    int lead_in_ = 0;
    std::atomic<bool> asleep_{false};
    std::atomic<int64_t> sleeps_{0}, underruns_{0}, blocks_{0};
};

}  // namespace ember::pocket
