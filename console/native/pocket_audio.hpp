// console/native/pocket_audio.hpp - SDL-free chiptune synth + tick-timed note scheduler of the
// native Ember Pocket runtime.
//
// The native twin of web/console/audio.js startTime(frame) ("option A", plan_MUSIC_KIT.md 2.7):
// the console frame counter is anchored to the sample counter of the audio device, so a note
// queued on tick N starts at anchorS + tick_offset(N - anchorF) samples (ceil(k * rate / 60) in exact integers: 735 k
// at 44.1 kHz, 800 k at 48 kHz, and no drift at a rate 60 does not divide), whatever the size or rhythm of the SDL
// callbacks. The scheduler renders at the rate the audio device runs at (the constructor's argument). Before this, every note started at the next
// callback, and on the ANS13 (dmix, callbacks in back-to-back pairs every ~21.3 ms) notes from
// ticks 16.7 ms apart snapped to a 21.3 ms grid ("chunky").
//
// The loops over the samples are in pocket_audio_kern.hpp (four at a time), the voices and the master compressor work in runs of up to 64 and 32.
//
// Voice rendering follows the web engine (web/console/audio.js playOne() as Web Audio renders it; see
// pocket_audio_dsp.hpp and docs/planning/plan_NATIVE_AUDIO_PARITY.md): noise is a looped 1 s white-noise buffer read at
// playbackRate f/440 through a lowpass biquad, square/pulse/triangle/saw are band-limited wavetables, the gain
// envelope is the web's (3 ms attack, hold to 70%, exponential release), and the sum goes through the master gain
// and Chromium's DynamicsCompressor.
//
// Over-budget loops (two re-anchors < 120 ticks apart, the first anchor after a reset not counted) fall back to next-callback starts.
// Threads: queue()/clear_voices() run on the main thread, render()/note_callback() on the audio
// thread. One mutex guards the voices, the pending queue and the anchor; nothing allocates. render() holds it while it works, half a millisecond and more on a
// handheld, and the game's thread is not made to wait for that: a tick that finds a block in work leaves its records in an inbox, and the block takes them in at
// its very end, where the waiting tick would have been let in. So what sounds is the same.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <chrono>
#include <memory>
#include <mutex>
#include <vector>

#include "pocket_audio_dsp.hpp"

namespace ember::pocket {

namespace detail {
// Wavetables and the noise buffer of one sample rate: built once, immutable afterwards. One set per rate, kept for the
// process's lifetime; only AudioScheduler's constructor calls shared_for(), so nothing is built on the audio thread.
struct Shared {
    int rate = 0;
    dsp::WaveTables tables;
    std::vector<float> noise;
};
inline const Shared& shared_for(int sr) {
    static std::mutex m;
    static std::vector<std::unique_ptr<Shared>> all;
    std::lock_guard<std::mutex> lk(m);
    for (const auto& s : all) if (s->rate == sr) return *s;
    auto s = std::make_unique<Shared>();
    s->rate = sr; s->tables.build(sr); s->noise = dsp::make_noise_buffer(sr);
    all.push_back(std::move(s));
    return *all.back();
}
}  // namespace detail

// The per-lane filter, as the scheduler sees it (docs/planning/plan_FILTER_LAB.md 6.1; the Ember-script implementation is
// pocket_filters.hpp, so this header and its SDL-free test need no compiler). Every call is on the audio thread, after
// everything was prepared on the main thread; none may allocate or block.
struct LaneHook {
    virtual ~LaneHook() = default;
    // Main thread, with every queue() that has a settings table: which filters the tune is about to use (3 rows of 8 int32).
    // The implementation may start compiling them (it must not block); until they are ready available() says no.
    virtual void prepare(const int32_t* /*rows*/) {}
    // Can this lane filter type (1..8) run on this lane now (compiled, not trapped)?
    virtual bool available(int lane, int type) const = 0;
    // A note starts on the lane: apply the 8-int settings row of ec_audio_filters(); `retrigger` restarts the cutoff envelope
    // (a legato continuation of a held lead note only updates the settings).
    virtual void start(int lane, const int32_t* settings, double note_hz, bool retrigger) = 0;
    // Filter n samples in place (mono). A lane whose script trapped leaves the samples as they are.
    virtual void process(int lane, float* buf, int n) = 0;
    // Shared music-bus effects (plan_MUSIC_MIX S4/S5). Optional: default no-op so lane-only test hooks keep working.
    // A new game (clear_voices) or a lifted safety cut: forget every filter state, the reverb tail and the glue's envelopes, as a
    // fresh instance would have them. Called with the scheduler's lock held, never concurrently with process(). Optional.
    virtual void reset() {}
    // The glue alone back to a fresh instance (its envelopes and the kick counter it has seen): the tune's glue and ducking went off, so
    // the script no longer runs and what it holds would be frozen in the middle of a release. Same rules as reset(). Optional.
    virtual void glue_reset() {}
    virtual bool reverb_available() const { return false; }
    virtual bool glue_available() const { return false; }
    virtual bool pad_detune() const { return false; }
    virtual void reverb_process(const float* /*in*/, float* out, int n, int /*size*/, int /*damp*/) {
        if (out && n > 0) std::memset(out, 0, size_t(n) * sizeof(float));
    }
    virtual void glue_process(float* /*buf*/, int /*n*/, int /*preset*/, int /*mix*/,
                              int /*duck_amt*/, int /*duck_rel_ms*/, uint32_t /*kick_trig*/) {}
};

struct VoiceState {
    int lane = 0;           // 0 = dry, 1..3 = the lead, bass or arpeggio bus of a filter
    int mix_lane = 0;       // 0 = untagged, 1..4 = lead/bass/arp/pad, 5 = drums-kick, 6 = drums-snare/hat
    bool active = false;
    bool is_music = false;
    int wave = 0;           // 0=square, 1=pulse(25%), 2=triangle, 3=saw, 4=noise
    double f0 = 440.0;
    double f1 = 440.0;
    int64_t n = 0;          // frames rendered since the start
    double d = 0.0;         // note length in frames
    dsp::Envelope env;      // env.stop = the frame at which the voice is gone
    double vri = 0.0;       // read index: table entries (tonal) or noise buffer samples
    double f = 440.0;       // current frequency (tonal, running product for a sweep)
    double fmul = 1.0;      // per-frame frequency ratio of a sweep (1 = constant)
    float pitch = 0.0f, pstep = 0.0f;   // table pick (pitch ranges) and its per-frame step
    double rate = 1.0;      // noise playback rate, updated every 128 frames
    dsp::BiquadCoeffs bq;   // noise lowpass
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    uint64_t born = 0;
    double sweep_end = 0.0; // frame at which the pitch sweep ends: d for a plain note, the glide for a slide (plan_MUSIC_SLIDE 7)
    double level = 0.0;     // the envelope level of the last frame rendered (the start of a continuation's linear move)
};

// A voice is worked out in runs of kRun frames counted from its note's own first frame, whatever blocks the caller asks for, so that the sound
// does not depend on how it is cut (the music plugin promises that, and so does a bounce against what was heard). When a block ends inside a run,
// the state is already the one at the run's end, `left` frames lie ready at the end of `ahead`, and `at` is the state the run began with.
struct Voice : VoiceState {
    static constexpr int kRun = 64;      // frames of one voice at once (a multiple of four; the position in the table starts exact in each run)
    int left = 0, run = 0;
    VoiceState at;
    alignas(16) float ahead[kRun];
};

class AudioScheduler {
public:
    static constexpr int kMinRate = 32000, kMaxRate = 96000;   // 32 kHz is the lowest tested rate: below about 30,100 Hz the burst cap is under two 512-sample callbacks
    static constexpr int kMaxVoices = 8;
    static constexpr int kMaxPadVoices = 6;         // pad pool of two triads: the one that sounds and the one in its release (never steals from the 8 main/SFX voices)
    static constexpr int kMaxSoftVoices = 4;        // the pool of the soft tones (wind, water): one more than that is not begun; they never take a note's voice, and no note takes theirs
    // Field 0 of a record (plan_MUSIC_SLIDE 5.1, plan_MUSIC_MIX; same constants as ember::console::kAudio*, asserted in pocket_sdl.cpp)
    static constexpr int kWaveMask = 7, kHold = 8, kSlide = 16, kGlideShift = 12;
    static constexpr int kMixLaneShift = 5, kMixLaneMask = 7, kSoft = 1 << 8, kPad = 1 << 11;
    static constexpr int kSoftMaxMs = 10000;        // ember::console::kSoftMaxMs
    static constexpr int kFields = 5;               // int32 per record: wave, f0, f1, ms, vol (= console kAudioFields)
    static constexpr int kLaneShift = 22, kLaneMask = 3;   // field 0 bits 22-23: lane + 1 (the same as ember::console::kAudioLane*)
    static constexpr int kDryShift = 24, kDryVolShift = 27;   // field 0 bits 24-26 dry wave + 1, 27-30 dry volume (ember::console::kAudioDry*)
    static constexpr int kFilterFields = 8;         // int32 per row of ec_audio_filters()
    static constexpr int kMixFields = 16;           // int32 in ec_audio_mix()
    static constexpr int kChunk = 512;              // samples a lane bus is filtered at once
    static constexpr int kFadeFrames = 256;         // the crossfade when the safety cut drops the filters
    static constexpr int kMaxPending = 256;         // pending starts; a tick queues at most 40
    static constexpr int64_t kBurstWindowNs = 5000000000LL;  // the burst maximum forgets after 5-10 s
    // Over-budget detection: two re-anchors less than kUnstableFrames ticks apart mean the main
    // loop is not holding 60 Hz (the frame counter advances rate / 60 samples per tick, the audio clock
    // more), so frame anchoring would clump notes. Notes then start at the next callback (the old
    // behaviour) until the anchor has held for kStableFrames ticks.
    static constexpr int kUnstableFrames = 120;
    static constexpr int kStableFrames = 240;
    // A loop that draws slower than it ticks runs two or three ticks in one turn, so the first of them comes late: at 20 pictures a second by 33 ms. How
    // much more lead that takes is measured on every tick that has notes (need_) and added when the anchor is set; what one stall asks beyond kNeedMs is
    // no rhythm of the loop and is not followed. The largest need of the last 15 to 30 s counts; when it has become less, the anchor creeps back by
    // 1/12000 s a tick (half a percent of the tempo), so the delay does not stay longer than the loop asks for and no note jumps.
    static constexpr int kNeedMs = 34, kNeedWindowS = 15, kCreepDiv = 12000;

    // The rate is the audio device's own and fixed for the scheduler's life (changing it means a new scheduler); the
    // lead, the burst cap and the re-anchor window scale with it. A burst is clamped so that base_lead + 2 * max_burst
    // (+ jitter) stays well below reanchor_ahead (0.012 + 0.068 < 0.1 s): a larger lead would make every start look
    // "too far ahead" and re-anchor on every tick (an underrun or a suspend/resume must never wedge the scheduler).
    // The shared wavetables and noise buffer of this rate are built here, never on the audio thread.
    explicit AudioScheduler(int sample_rate)
        : sr_(std::clamp(sample_rate, kMinRate, kMaxRate)), reanchor_ahead_(sr_ / 10),
          base_lead_(int(std::lround(0.012 * sr_))), max_burst_(int(int64_t(1500) * sr_ / 44100)),
          sh_(&detail::shared_for(sr_)), table_bits_(sh_->tables.size == 16384 ? 14 : sh_->tables.size == 2048 ? 11 : 12) { comp_.init(float(sr_)); comp_.learn_rest(); }
    int sample_rate() const { return sr_; }
    int base_lead() const { return base_lead_; }
    int max_burst() const { return max_burst_; }
    int reanchor_ahead() const { return reanchor_ahead_; }
    // Start offset, in samples, of the tick k ticks after the anchor tick: ceil(k * rate / 60) in exact integers (as
    // Chromium starts a note on the first frame at or after its start time). Every 60 ticks add exactly `rate` samples.
    static int64_t tick_offset(int64_t k, int sr) {
        const int64_t num = k * int64_t(sr);
        return num >= 0 ? (num + 59) / 60 : -((-num) / 60);
    }
    int64_t tick_offset(int64_t k) const { return tick_offset(k, sr_); }

    std::atomic<bool> muted{false};
    // The player's loudness choice (pocket_settings.hpp volume_gain): a factor on the master gain; 1.0 is the old loudness exactly, so the pins stay.
    std::atomic<float> user_gain{1.0f};
    bool even = true;   // false: the old behaviour, a note starts at the next callback

    // The web's master gain (volume 0.7 * 0.6) and the DynamicsCompressor behind it. Off: the master gain only, with
    // no compressor and so no 6 ms pre-delay (tests that locate onsets or measure raw voices).
    void set_block_voices(bool on) { block_voices_ = on; }   // false: frame by frame (the test compares both)
    void set_master_stage(bool on) { std::lock_guard<std::mutex> lk(mtx_); master_stage_ = on; }

    // Until a burst has been measured the lead assumes two buffers back to back (dmix pairs).
    void set_buffer_samples(int n) { initial_burst_ = std::clamp(2 * n, 0, max_burst_); }

    // Idle skip (test hook, default on): a block with no voice and an idle compressor is not run sample by sample.
    void set_idle_skip(bool on) { std::lock_guard<std::mutex> lk(mtx_); idle_skip_ = on; }
    int64_t idle_skipped() { std::lock_guard<std::mutex> lk(mtx_); return comp_.skipped(); }

    // The lane filters (main thread, before audio runs or while no filtered voice is queued). `hook` outlives the scheduler.
    // max_lanes: how many lane buses may be filtered at once (the handheld takes 2); a third lane plays dry. The safety cut:
    // when the filters' share of the audio time (smoothed over the last calls) stays above `cut_ratio` for `cut_calls`
    // render calls in a row, or two callbacks in about a second take longer than their own buffer, every lane plays dry (a
    // short crossfade). The cut is not for good: after kRearmSeconds of audio with no filtered note still sounding, it is
    // lifted once (one retry per cart, so a trip while the cart and the filters were still compiling does not cost the
    // rest of the session); a second trip stays until clear_voices() (the next cart). The clock (ns) is injectable so a test can feed a slow one.
    void set_lane_hook(LaneHook* hook, int max_lanes = 3, double cut_ratio = 0.6, int cut_calls = 12) {
        std::lock_guard<std::mutex> lk(mtx_);
        hook_ = hook; max_lanes_ = std::clamp(max_lanes, 1, 3); cut_ratio_ = cut_ratio; cut_calls_ = std::max(1, cut_calls);
    }
    void set_clock_for_test(int64_t (*fn)(void*), void* user) { std::lock_guard<std::mutex> lk(mtx_); clock_fn_ = fn; clock_user_ = user; }
    bool filters_cut() { std::lock_guard<std::mutex> lk(mtx_); return cut_; }
    int filter_trips() { std::lock_guard<std::mutex> lk(mtx_); return trips_; }              // times the cut tripped since the start
    double first_trip_seconds() { std::lock_guard<std::mutex> lk(mtx_); return first_trip_pos_ < 0 ? -1.0 : double(first_trip_pos_) / double(sr_); }
    bool filters_sticky() { std::lock_guard<std::mutex> lk(mtx_); return cut_ && retried_; }   // the retry is spent: dry until clear_voices()
    double last_trip_seconds() { std::lock_guard<std::mutex> lk(mtx_); return double(cut_pos_) / double(sr_); }
    static constexpr double kRearmSeconds = 6.0;
    static constexpr int64_t kLockSpinNs = 200000;   // the longest the audio callback tries for the lock (M9)
    int64_t lock_misses() const { return lock_misses_.load(std::memory_order_relaxed); }   // blocks skipped because the main thread held the lock
    std::mutex& mutex_for_test() { return mtx_; }
    // One snapshot of the safety cut's figures under a single lock hold (the main thread reads them after every tick; several short
    // holds in a row would give the audio callback several chances to find the lock taken).
    struct TripInfo { int trips = 0; double load = 0.0, last_trip_s = 0.0; bool sticky = false; };
    TripInfo trip_info() {
        std::lock_guard<std::mutex> lk(mtx_);
        TripInfo t; t.trips = trips_; t.load = load_ewma_; t.last_trip_s = double(cut_pos_) / double(sr_); t.sticky = cut_ && retried_;
        return t;
    }
    double filter_load() { std::lock_guard<std::mutex> lk(mtx_); return load_ewma_; }   // filter time over audio time, smoothed
    int64_t filter_ns_total() { std::lock_guard<std::mutex> lk(mtx_); return filter_ns_; }

    // Nothing sounds and nothing is about to: no voice, no note that waits, no tail of a filter, the reverb or the glue (or the sound is muted). What
    // render() gives from here on is silence, but for the 6 ms that lie in the master compressor.
    bool at_rest() {
        std::lock_guard<std::mutex> lk(mtx_);
        { std::lock_guard<std::mutex> in(in_mtx_); if (in_n_ > 0) return false; }
        if (muted.load(std::memory_order_relaxed)) return true;
        if (pend_n_ > 0 || rev_ringing_ || glue_ringing_ || fade_left_ > 0) return false;
        for (int l = 0; l < 3; ++l) if (ringing_[l]) return false;
        for (int v = 0; v < kMaxVoices; ++v) if (voices_[v].active && voices_[v].n < voices_[v].env.stop) return false;
        for (int v = 0; v < kMaxPadVoices; ++v) if (pad_voices_[v].active && pad_voices_[v].n < pad_voices_[v].env.stop) return false;
        for (int v = 0; v < kMaxSoftVoices; ++v) if (soft_voices_[v].active && soft_voices_[v].n < soft_voices_[v].env.stop) return false;
        return true;
    }
    // Audio thread: the next calls fill an empty buffer, so their rhythm says nothing about the device's (as in the first 300 ms after the start).
    void forget_burst() { if (first_ns_ >= 0) { first_ns_ = -1; last_ns_ = -1; run_ = 0; } }

    // Samples rendered so far (the audio clock).
    int64_t position() { std::lock_guard<std::mutex> lk(mtx_); return pos_; }
    int lead_samples() const {
        return base_lead_ + std::max(initial_burst_, observed_burst_.load(std::memory_order_relaxed));
    }
    // test hook (plan_MUSIC_SLIDE T8g): a voice slot as the audio thread left it; not for use while render() runs elsewhere
    const Voice& voice_for_test(int i) const { return voices_[i]; }
    const Voice& pad_voice_for_test(int i) const { return pad_voices_[i]; }
    const Voice& soft_voice_for_test(int i) const { return soft_voices_[i]; }
    int64_t cut_notes_for_test() const { return cut_notes_; }   // notes that a later one pushed out while they still sounded (an edge one can hear)
    bool reverb_ringing_for_test() const { return rev_ringing_; }
    bool glue_ringing_for_test() const { return glue_ringing_; }
    // the start frame (scheduler clock) the last queue() call gave its last record, -1 when it starts at the next callback; for the
    // parity tools (slide_compare), which align every record at its own start. Written under the lock in queue(), read by a test.
    int64_t last_target_for_test() const { return last_target_; }
    int extra_lead_for_test() { std::lock_guard<std::mutex> lk(mtx_); return extra_; }   // samples the notes come later than usual, for a loop that stumbles
    int dropped() { std::lock_guard<std::mutex> lk(mtx_); return dropped_; }
    uint64_t begun_for_test() { std::lock_guard<std::mutex> lk(mtx_); return seq_; }   // notes that began to sound
    // How the notes were begun since the start: `ticks` that had any, `late` of them at the next block because their place on the clock had passed (or
    // the loop does not keep up), `moves` of the clock's anchor (each one a gap or a squeeze between two notes), and the mean way from the tick to its note.
    struct Starts { int64_t ticks = 0, late = 0, moves = 0; double delay_ms = 0.0; };
    Starts starts() {
        std::lock_guard<std::mutex> lk(mtx_);
        Starts s = starts_;
        s.delay_ms = s.ticks > s.late ? double(start_delay_) * 1000.0 / double(sr_) / double(s.ticks - s.late) : 0.0;
        return s;
    }
    bool unstable() { std::lock_guard<std::mutex> lk(mtx_); return unstable_; }

    void clear_voices() {
        std::lock_guard<std::mutex> lk(mtx_);
        { std::lock_guard<std::mutex> in(in_mtx_); in_n_ = 0; }
        for (int i = 0; i < kMaxVoices; ++i) voices_[i].active = false;
        for (int i = 0; i < kMaxPadVoices; ++i) pad_voices_[i].active = false;
        for (int i = 0; i < kMaxSoftVoices; ++i) soft_voices_[i].active = false;
        tie_ = -1;
        pend_n_ = 0;
        cut_ = false; over_run_ = 0; fade_left_ = 0; fade_in_left_ = 0; overrun_score_ = 0.0; retried_ = false;
        for (int l = 0; l < 3; ++l) { ringing_[l] = false; idle_[l] = 0; }
        std::memset(mix_, 0, sizeof mix_);
        rev_on_ = false; glue_on_ = false; duck_on_ = false;
        rev_ringing_ = false; rev_idle_ = 0;
        glue_ringing_ = false; glue_idle_ = 0;
        last_kick_trig_ = 0;
        glue_learn_ = false;
        if (hook_) hook_->reset();      // the reverb tail, the lane filters and the glue's envelopes of the last game
        comp_.rest();                   // the master compressor: its pre-delay empty, its gain where silence leaves it (not init(): a first note would fade in)
        load_ewma_ = 0.0;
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
    // filters: ec_audio_filters() (3 rows of 8 int32) or null; a record that carries lane bits takes its lane's row.
    // mix: ec_audio_mix() (16 int32) or null; configures shared reverb, sends, glue compressor, and kick ducking.
    void queue(const int32_t* aq, int count, int music_from, int64_t frame, int backlog = 0,
               const int32_t* filters = nullptr, const int32_t* mix = nullptr) {
        if (!aq || count <= 0) { aq = nullptr; count = 0; if (!mix) return; }
        if (filters && hook_ && count > 0) hook_->prepare(filters);
        if (busy_.load(std::memory_order_acquire) && count <= Posted::kRecs) {
            std::lock_guard<std::mutex> in(in_mtx_);
            if (busy_.load(std::memory_order_relaxed) && in_n_ < kInbox) {   // (still: the block clears it and empties the inbox under this lock)
                Posted& q = inbox_[in_n_++];
                if (count > 0) std::memcpy(q.recs, aq, size_t(count) * kFields * sizeof(int32_t));
                q.count = count; q.music_from = music_from; q.backlog = backlog; q.frame = frame;
                q.has_filters = filters != nullptr; q.has_mix = mix != nullptr;
                if (filters) std::memcpy(q.filters, filters, sizeof q.filters);
                if (mix) std::memcpy(q.mix, mix, sizeof q.mix);
                posted_.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }
        std::lock_guard<std::mutex> lk(mtx_);
        { std::lock_guard<std::mutex> in(in_mtx_); empty_inbox_locked(); }      // (only ever holds something here when a block had to leave it: older ticks first)
        queue_locked(aq, count, music_from, frame, backlog, filters, mix);
    }
    int64_t posted() const { return posted_.load(std::memory_order_relaxed); }   // ticks that did not wait for a block in work
    int trips_now() const { return trips_pub_.load(std::memory_order_relaxed); }   // filter_trips() without the lock

private:
    // A tick's queue() call, kept until the block in work is done.
    struct Posted {
        static constexpr int kRecs = 64;
        int count = 0, music_from = 0, backlog = 0;
        int64_t frame = 0;
        bool has_filters = false, has_mix = false;
        int32_t recs[kRecs * 5], filters[24], mix[16];
    };
    static constexpr int kInbox = 8;      // ticks; the longest block asked for (1632 samples) is two ticks long
    // The end of a block: what was posted meanwhile is taken in, and from then on queue() goes the direct way. The lock is held by the game's thread for a copy
    // of a few hundred bytes; should it have been put to sleep with it, the block does not wait for that: busy_ stays set and the next block empties the inbox.
    void take_posted_locked() {
        const auto t0 = std::chrono::steady_clock::now();
        for (int tries = 0; !in_mtx_.try_lock(); ++tries) {
            for (int k = 0; k < 32; ++k) cpu_relax();
            if ((tries & 15) == 15 && std::chrono::steady_clock::now() - t0 > std::chrono::nanoseconds(kLockSpinNs)) return;
        }
        empty_inbox_locked();
        busy_.store(false, std::memory_order_release);
        in_mtx_.unlock();
    }
    void empty_inbox_locked() {      // (both locks are held)
        for (int i = 0; i < in_n_; ++i) {
            const Posted& q = inbox_[i];
            queue_locked(q.count > 0 ? q.recs : nullptr, q.count, q.music_from, q.frame, q.backlog, q.has_filters ? q.filters : nullptr, q.has_mix ? q.mix : nullptr);
        }
        in_n_ = 0;
    }
    void queue_locked(const int32_t* aq, int count, int music_from, int64_t frame, int backlog, const int32_t* filters, const int32_t* mix) {
        if (count <= 0 || muted.load(std::memory_order_relaxed)) {
            if (mix) apply_mix_locked(mix);   // the mix follows the tune while muted
            return;
        }
        if (mix) {
            // a kick of this tick: a music record of the kick lane (the console counts a kick in the tick in which it queues that record)
            bool kick = false;
            for (int i = std::max(0, music_from); i < count && !kick; ++i) kick = ((aq[i * 5] >> kMixLaneShift) & kMixLaneMask) == 5;
            apply_mix_locked(mix, kick);
        }
        int64_t t = 0;
        if (even) {
            const int64_t now = pos_;
            t = anchored_ ? anchorS_ + tick_offset(frame - anchorF_) : -1;
            if (anchored_ && frame >= lastF_) {
                const int64_t miss = now - (t - extra_);       // how late this tick would be with no extra lead
                if (miss > 0 && miss <= int64_t(kNeedMs) * sr_ / 1000) cur_need_ = std::max(cur_need_, int(miss) + sr_ / 500);
                if (now - need_at_ >= int64_t(kNeedWindowS) * sr_) {
                    prev_need_ = now - need_at_ >= 2 * int64_t(kNeedWindowS) * sr_ ? 0 : cur_need_;
                    cur_need_ = 0;
                    need_at_ = now;
                }
                const int back = int(std::min<int64_t>(extra_ - std::max(cur_need_, prev_need_), std::min<int64_t>(frame - lastF_, 60) * sr_ / kCreepDiv));
                if (back > 0) { extra_ -= back; anchorS_ -= back; t -= back; }
            }
            if (!anchored_ || frame < lastF_ || t < now || t > now + reanchor_ahead_ + extra_) {
                if (backlog > 0) {
                    anchored_ = false;       // catch-up tick: no anchor now, next callback start
                    t = -1;
                } else {
                    if (anchored_ && !anchor_first_ && frame >= lastF_ && frame - anchorF_ < kUnstableFrames) {
                        unstable_ = true;
                    }
                    if (anchored_) ++starts_.moves;
                    anchor_first_ = !anchored_;
                    extra_ = std::max(cur_need_, prev_need_);
                    anchorS_ = now + lead_samples() + extra_;
                    anchorF_ = frame;
                    anchored_ = true;
                    t = anchorS_;
                }
            } else if (unstable_ && frame - anchorF_ >= kStableFrames) {
                unstable_ = false;
            }
            lastF_ = frame;
            if (unstable_) t = -1;   // over budget: start at the next callback (the anchor is still tracked)
            ++starts_.ticks;
            if (t < 0) ++starts_.late; else start_delay_ += t - now;
        }
        // Which lanes may take a filter: with fewer lanes than the tune has filters (the handheld takes one), the preference is
        // bass, then lead, then arp; the others play without a filter (a bass then with its fallback sound).
        bool lane_allowed[3] = {true, true, true};
        if (filters && hook_ && max_lanes_ < 3) {
            int left = max_lanes_;
            static const int order[3] = {1, 0, 2};
            for (int k = 0; k < 3; ++k) {
                if (filters[order[k] * kFilterFields] <= 0) continue;
                if (left > 0) --left; else lane_allowed[order[k]] = false;
            }
        }
        for (int i = 0; i < count; ++i) {
            const int32_t* e = aq + i * kFields;
            const int vol = std::clamp(int(e[4]), 0, 15);
            if (vol <= 0) continue;
            last_target_ = t;
            Pending p;
            p.target = t;
            p.wave = e[0] & kWaveMask;
            p.hold = (e[0] & kHold) != 0;
            p.slide = (e[0] & kSlide) != 0;
            p.pad = (e[0] & kPad) != 0;
            p.soft = (e[0] & kSoft) != 0;
            p.mix_lane = (e[0] >> kMixLaneShift) & kMixLaneMask;
            p.glide_ms = (e[0] >> kGlideShift) & 1023;
            p.f0 = double(std::clamp(int(e[1]), 20, 20000));
            p.f1 = double(std::clamp(int(e[2]), 20, 20000));
            p.ms = std::clamp(int(e[3]), 1, p.soft ? kSoftMaxMs : 2000);
            p.peak = std::max(0.0002, (double(vol) / 15.0) * 0.25);   // audio.js play(): the master gain follows
            p.music = (i >= music_from);
            const int ln = (e[0] >> kLaneShift) & kLaneMask;
            const int dw = (e[0] >> kDryShift) & 7;
            if (dw > 0 && dw <= 4) {
                p.dry_wave = dw - 1;
                p.dry_peak = std::max(0.0002, (double((e[0] >> kDryVolShift) & 15) / 15.0) * 0.25);
            }
            if (ln > 0 && ln <= 3 && filters && hook_ && filters[(ln - 1) * kFilterFields] > 0 && lane_allowed[ln - 1]) {
                p.lane = ln;
                for (int q = 0; q < kFilterFields; ++q) p.fset[q] = filters[(ln - 1) * kFilterFields + q];
            }
            if (!even) { start_voice(p); continue; }
            if (pend_n_ >= kMaxPending) { ++dropped_; continue; }
            int k = pend_n_++;      // stable insert by target: arrival order breaks ties
            while (k > 0 && pend_[k - 1].target > p.target) { pend_[k] = pend_[k - 1]; --k; }
            pend_[k] = p;
        }
    }

public:
    // Audio thread. Optional burst measurement: callbacks arriving within ~2 ms of the previous
    // one form a burst; the largest recent burst (in samples, clamped to max_burst_) grows the
    // re-anchor lead. The maximum is windowed (current + previous 5 s window) so one hiccup does
    // not inflate the lead for the whole session. The first 300 ms are ignored (the device
    // prefills its buffer at open). Only the audio thread calls this.
    void note_callback(int nsamples, int64_t now_ns) {
        if (first_ns_ < 0) { first_ns_ = now_ns; if (win_ns_ == 0) win_ns_ = now_ns; }
        if (last_ns_ >= 0 && now_ns - last_ns_ < 2000000) run_ += nsamples; else run_ = nsamples;
        last_ns_ = now_ns;
        if (now_ns - win_ns_ >= kBurstWindowNs) {
            prev_burst_ = (now_ns - win_ns_ >= 2 * kBurstWindowNs) ? 0 : cur_burst_;
            cur_burst_ = 0;
            win_ns_ = now_ns;
        }
        if (now_ns - first_ns_ >= 300000000) cur_burst_ = std::max(cur_burst_, std::min(run_, max_burst_));
        observed_burst_.store(std::max(cur_burst_, prev_burst_), std::memory_order_relaxed);
    }

    // Audio thread (SDL callback), or a test. Always advances the clock, also when muted.
    // M9: the callback never waits for the main thread. The lock is held by the main thread for a few microseconds (a tick's
    // records, a mix row); it is tried for at most kLockSpinNs, and when the main thread still holds it (it was descheduled while
    // holding it) the block is silence with the old state kept (no voice, effect or envelope moves), the samples are added to the
    // clock by the next block that gets the lock, and lock_misses() counts it. No allocation, no wait that can be long.
    void render(float* out, int nsamples) {
        if (!out || nsamples <= 0) return;
        std::memset(out, 0, size_t(nsamples) * sizeof(float));
        busy_.store(true, std::memory_order_release);      // from here on a tick's records go into the inbox
        std::unique_lock<std::mutex> lk(mtx_, std::try_to_lock);
        if (!lk.owns_lock()) {
            const auto t0 = std::chrono::steady_clock::now();
            do {
                if (lk.try_lock()) break;
                for (int k = 0; k < 32; ++k) cpu_relax();
            } while (std::chrono::steady_clock::now() - t0 < std::chrono::nanoseconds(kLockSpinNs));
            if (!lk.owns_lock()) {      // (busy_ stays set: what is posted now is taken in by the next block)
                missed_samples_.fetch_add(nsamples, std::memory_order_relaxed);
                lock_misses_.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        }
        const int64_t missed = missed_samples_.exchange(0, std::memory_order_relaxed);
        if (missed > 0) pos_ += missed;   // the clock ran on while the blocks were skipped: notes due in it start at this block's first sample
        if (muted.load(std::memory_order_relaxed)) {
            // muted: every note that sounds or waits is gone, not frozen until the unmute (once; the clock still runs)
            if (!mute_dropped_) drop_sound_locked();
            mute_dropped_ = true;
            pend_n_ = 0;
            pos_ += nsamples;
            take_posted_locked();
            return;
        }
        if (mute_dropped_) {
            // the unmute: the glue was reset by the mute, and the counter went on with the tune meanwhile; the glue learns it without a duck
            mute_dropped_ = false;
            glue_ringing_ = false; glue_idle_ = 0;
            glue_learn_ = true; glue_learn_trig_ = last_kick_trig_;
        }
        call_ns_ = 0;
        const int64_t r0 = hook_ ? now_ns() : 0;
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
        if (hook_) {
            const int64_t total_ns = now_ns() - r0;
            if (call_ns_ > 0) {
                const double ratio = double(call_ns_) / (double(nsamples) * 1e9 / double(sr_));
                load_ewma_ = 0.8 * load_ewma_ + 0.2 * ratio;
                if (load_ewma_ > cut_ratio_) ++over_run_; else over_run_ = 0;
                // the whole callback matters too: one that takes longer than its buffer is an underrun on a device
                overrun_score_ = overrun_score_ * 0.99 + (double(total_ns) > double(nsamples) * 1e9 / double(sr_) ? 1.0 : 0.0);
                if (!cut_ && (over_run_ >= cut_calls_ || overrun_score_ >= 1.9)) {
                    cut_ = true; fade_left_ = kFadeFrames; fade_in_left_ = 0; cut_pos_ = pos_; ++trips_; trips_pub_.store(trips_, std::memory_order_relaxed);
                    if (first_trip_pos_ < 0) first_trip_pos_ = pos_;
                }
            } else {
                load_ewma_ *= 0.8;
                over_run_ = 0;
            }
            // lift the cut once, when it has been on a while and no filtered lane voice is left (a voice that joined its lane before
            // the cut must not switch back to a bus whose filter state is stale). When shared reverb, glue or ducking is on under
            // sounding music or pad voices, lift anyway and fade the shared effects back in over kFadeFrames instead of waiting for a pause.
            if (cut_ && !retried_ && fade_left_ == 0 && double(pos_ - cut_pos_) >= kRearmSeconds * double(sr_)) {
                bool lane_voice = false;
                for (int v = 0; v < kMaxVoices; ++v) if (voices_[v].active && voices_[v].lane > 0) { lane_voice = true; break; }
                if (!lane_voice) {
                    bool music_sounding = false;
                    if (rev_on_ || glue_on_ || duck_on_) {
                        for (int v = 0; v < kMaxVoices && !music_sounding; ++v) if (voices_[v].active && voices_[v].is_music) music_sounding = true;
                        for (int v = 0; v < kMaxPadVoices && !music_sounding; ++v) if (pad_voices_[v].active) music_sounding = true;
                    }
                    if (hook_) hook_->reset();
                    glue_learn_ = true; glue_learn_trig_ = last_kick_trig_;
                    cut_ = false; retried_ = true; over_run_ = 0; overrun_score_ = 0.0; load_ewma_ = 0.0;
                    if (music_sounding) fade_in_left_ = kFadeFrames;
                }
            }
        }
        take_posted_locked();
    }

private:
    // Every voice, pending start and tail of effects gone (the lock is held): what a mute does, so that the unmute starts clean.
    void drop_sound_locked() {
        for (int i = 0; i < kMaxVoices; ++i) voices_[i].active = false;
        for (int i = 0; i < kMaxPadVoices; ++i) pad_voices_[i].active = false;
        for (int i = 0; i < kMaxSoftVoices; ++i) soft_voices_[i].active = false;
        tie_ = -1;
        for (int l = 0; l < 3; ++l) { ringing_[l] = false; idle_[l] = 0; }
        rev_ringing_ = false; rev_idle_ = 0;
        glue_ringing_ = false; glue_idle_ = 0;
        fade_in_left_ = 0;
        if (hook_) hook_->reset();
        comp_.rest();
    }

    struct Pending {
        int64_t target = 0;
        int wave = 0;
        double f0 = 440.0, f1 = 440.0, peak = 0.25;
        int ms = 100;
        bool music = false;
        bool hold = false, slide = false, pad = false;   // lead / pad flags; honoured on tonal waves only
        bool soft = false;                  // a soft tone of the cart, any wave
        int mix_lane = 0;                   // 0 untagged, 1..4 lead/bass/arp/pad, 5 kick, 6 snare/hat
        int glide_ms = 0;
        int lane = 0;                       // 0 dry, 1..3: through that lane's filter, with the settings in fset
        int dry_wave = -1;                  // the sound of a filtered note that does not join its lane (-1: the record's own wave)
        double dry_peak = 0.0;
        int32_t fset[kFilterFields] = {};
    };

    // Wait: if glue/duck were disabled mid-session, clear glue_ringing_ so no stale tail stays active.
    void apply_mix_locked(const int32_t* mix, bool kick = false) {
        std::memcpy(mix_, mix, sizeof mix_);
        const bool any_send = (mix_[3] > 0 || mix_[4] > 0 || mix_[5] > 0 || mix_[6] > 0 || mix_[7] > 0);
        rev_on_ = (mix_[0] >= 0 && mix_[2] > 0 && any_send);
        const bool was_on = glue_on_ || duck_on_;
        glue_on_ = (mix_[8] > 0 && mix_[9] > 0);
        duck_on_ = (mix_[11] > 0);
        bool learn = false, learn_zero = false;
        if (!glue_on_ && !duck_on_) {
            // the glue and the ducking went off: the script stops here, in the middle of whatever release it was in. It starts fresh the
            // next time (the sound has no glue in between, so nothing jumps), not with a duck or a gain reduction frozen from this moment.
            if (was_on && hook_) { hook_->glue_reset(); learn = true; }
            glue_ringing_ = false; glue_idle_ = 0;
        }
        // The kick counter follows the console's, 0 included (a new tune starts it at 0 again), whether ducking is on or not: the glue
        // script compares it with the one it saw last, so a counter that stayed at the old tune's last value would swallow the new tune's
        // kick that reaches it. While ducking is on, a step from one counter above 0 to the next is a kick (also one whose record was
        // not queued: a muted drum lane still ducks, as it always did). A step up from 0 is a kick only when this tick queued a kick
        // record (`kick`): the console sends 0 while a tune is stopped and while a section has no ducking, so the counter that comes
        // back after it is the old one, no kick, unless a kick sounds in that very tick. A change that is a kick wakes the glue and
        // reaches the script with its next block. Any other change (the 0 itself, the counter that comes back) is taught to the
        // script without a duck before its next block (glue_learn_), also when it is not running now.
        const uint32_t kt = uint32_t(mix_[13]);
        if (kt != last_kick_trig_) {
            const bool hit = duck_on_ && kt > 0 && (kick || last_kick_trig_ != 0);
            last_kick_trig_ = kt;
            if (hit) { glue_ringing_ = true; glue_idle_ = 0; }
            else learn = true;
        } else if (kick && duck_on_ && kt > 0) {
            // a kick record and the counter did not move: the next tune started in this very tick with a kick, and its counter (back
            // at 0, then this kick) stands where the old tune's stood. The script is taught the 0 first, so the kick is a step for it.
            learn = true; learn_zero = true;
            glue_ringing_ = true; glue_idle_ = 0;
        }
        if (learn) { glue_learn_ = true; glue_learn_trig_ = learn_zero ? 0 : last_kick_trig_; }
    }

    // A filtered note starts: the lane is taken unless the safety cut is on, the filter is not available, or the
    // lane limit is reached. Returns the lane the voice joins (0 = dry) and triggers the lane's envelope.
    int join_lane(const Pending& p, bool trigger) {
        const int ln = p.lane;
        if (ln <= 0 || !hook_ || cut_) return 0;
        if (!hook_->available(ln - 1, p.fset[0])) return 0;
        if (!lane_busy(ln - 1)) {
            int busy = 0;
            for (int l = 0; l < 3; ++l) if (lane_busy(l)) ++busy;
            if (busy >= max_lanes_) return 0;
        }
        ringing_[ln - 1] = true;
        idle_[ln - 1] = 0;
        hook_->start(ln - 1, p.fset, p.f1, trigger);
        return ln;
    }
    bool lane_busy(int l) const {
        if (ringing_[l]) return true;
        for (int v = 0; v < kMaxVoices; ++v) if (voices_[v].active && voices_[v].lane == l + 1) return true;
        return false;
    }

    static double noise_rate(double f) { return std::min(4.0, std::max(0.05, f / 440.0)); }

    // Dedicated pad pool (plan_MUSIC_MIX S3): never touches voices_[0..7], so SFX are never cut by pads. Two triads: a chord starts when the
    // hold of the one before ends, and that one still has its 180 ms release to play; with one triad it was cut at full level, a click at every change.
    void start_pad(const Pending& p) {
        int slot = -1;
        for (int v = 0; v < kMaxPadVoices; ++v) {
            if (!pad_voices_[v].active || pad_voices_[v].n >= pad_voices_[v].env.stop) { slot = v; break; }
        }
        if (slot < 0) {
            slot = 0;
            for (int v = 1; v < kMaxPadVoices; ++v)
                if (pad_voices_[v].born < pad_voices_[slot].born) slot = v;
        }
        Voice& dst = pad_voices_[slot];
        dst = Voice();
        dst.lane = 0;
        dst.mix_lane = p.mix_lane > 0 ? p.mix_lane : 4;
        dst.active = true;
        dst.is_music = true;
        dst.wave = std::clamp(p.wave, 0, 3);
        double f0 = p.f0, f1 = p.f1;
        if (hook_ && hook_->pad_detune()) {
            // Optional gentle detune on Quality 1 only: -6 cents for the first note of a triad, 0 for the second, +6 for the third.
            const double cents = (slot % 3 == 0) ? -6.0 : (slot % 3 == 2) ? 6.0 : 0.0;
            if (cents != 0.0) {
                const double m = std::pow(2.0, cents / 1200.0);
                f0 = std::clamp(f0 * m, 20.0, 20000.0);
                f1 = std::clamp(f1 * m, 20.0, 20000.0);
            }
        }
        dst.f0 = f0;
        dst.f1 = f1;
        dst.env.init_pad(p.peak, p.ms, sr_);
        dst.d = dst.env.d;
        dst.born = ++seq_;
        dst.sweep_end = dst.d;
        const auto& tb = sh_->tables;
        dst.fmul = (f1 == f0) ? 1.0 : std::pow(f1 / f0, 1.0 / dst.d);
        dst.f = f0;
        dst.pitch = tb.pitch(float(dst.f));
        dst.pstep = (f1 == f0) ? 0.0f : float(3.0 * std::log2(dst.fmul));
    }

    // A soft tone takes a free place of its own pool or is not begun. Noise starts somewhere else in the buffer each time, so two gusts are never the same.
    void start_soft(const Pending& p) {
        int slot = 0;
        while (slot < kMaxSoftVoices && soft_voices_[slot].active && soft_voices_[slot].n < soft_voices_[slot].env.stop) ++slot;
        if (slot == kMaxSoftVoices) return;
        Voice& dst = soft_voices_[slot];
        dst = Voice();
        dst.active = true;
        dst.wave = p.wave;
        dst.f0 = p.f0;
        dst.f1 = p.f1;
        dst.env.init_soft(p.peak, p.ms, sr_);
        dst.d = dst.env.d;
        dst.born = ++seq_;
        dst.sweep_end = dst.d;
        if (p.wave == 4) {
            dst.bq = dsp::lowpass_coeffs(std::min(p.f0 * 6.0, 12000.0), sr_);
            dst.rate = noise_rate(p.f0);
            dst.vri = double((seq_ * 10007u) % sh_->noise.size());
        } else {
            dst.fmul = (p.f1 == p.f0) ? 1.0 : std::pow(p.f1 / p.f0, 1.0 / dst.d);
            dst.f = p.f0;
            dst.pitch = sh_->tables.pitch(float(dst.f));
            dst.pstep = (p.f1 == p.f0) ? 0.0f : float(3.0 * std::log2(dst.fmul));
        }
    }

    // Free slot, else the oldest music voice, else the oldest voice (web: musicFirst).
    void start_voice(const Pending& p) {
        if (p.soft) { start_soft(p); return; }
        if (p.pad && p.wave >= 0 && p.wave <= 3) { start_pad(p); return; }
        if ((p.hold || p.slide) && p.wave >= 0 && p.wave <= 3) { start_lead(p); return; }
        int slot = -1;
        for (int v = 0; v < kMaxVoices; ++v) {   // a voice whose note has ended is free too
            if (!voices_[v].active || voices_[v].n >= voices_[v].env.stop) { slot = v; break; }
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
            voice_settle(voices_[slot]);
            if (voices_[slot].level > 1e-3) ++cut_notes_;
        }
        const int jl = join_lane(p, true);
        // a note that has no filter now (not ready, cut, over the lane limit) plays the tune's fallback sound, from its first sample
        const bool fb = jl == 0 && p.dry_wave >= 0;
        const int wave = fb ? p.dry_wave : p.wave;
        Voice& dst = voices_[slot];
        dst = Voice();
        dst.lane = jl;
        dst.mix_lane = p.mix_lane;
        dst.active = true;
        dst.is_music = p.music;
        dst.wave = wave;
        dst.f0 = p.f0;
        dst.f1 = p.f1;
        dst.env.init(fb ? p.dry_peak : p.peak, p.ms, sr_);
        dst.d = dst.env.d;
        dst.born = ++seq_;
        dst.sweep_end = dst.d;
        if (wave == 4) {
            dst.bq = dsp::lowpass_coeffs(std::min(p.f0 * 6.0, 12000.0), sr_);
            dst.rate = noise_rate(p.f0);
        } else {
            const auto& tb = sh_->tables;
            dst.fmul = (p.f1 == p.f0) ? 1.0 : std::pow(p.f1 / p.f0, 1.0 / dst.d);
            dst.f = p.f0;
            dst.pitch = tb.pitch(float(dst.f));
            dst.pstep = (p.f1 == p.f0) ? 0.0f : float(3.0 * std::log2(dst.fmul));
        }
    }

    // Free slot, else the oldest music voice, else the oldest voice (as start_voice picks it).
    int pick_slot() {
        for (int v = 0; v < kMaxVoices; ++v)
            if (!voices_[v].active || voices_[v].n >= voices_[v].env.stop) return v;
        int oldest_music = -1, oldest_any = 0;
        for (int v = 0; v < kMaxVoices; ++v) {
            if (voices_[v].born < voices_[oldest_any].born) oldest_any = v;
            if (voices_[v].is_music && (oldest_music < 0 || voices_[v].born < voices_[oldest_music].born)) oldest_music = v;
        }
        const int victim = oldest_music >= 0 ? oldest_music : oldest_any;
        voice_settle(voices_[victim]);
        if (voices_[victim].level > 1e-3) ++cut_notes_;
        return victim;
    }

    // The lead's HOLD and SLIDE records (plan_MUSIC_SLIDE 7). A SLIDE continues the held voice when it is still the same,
    // live, same-wave and not yet released: no new voice, the phase and the level carry on, the pitch glides f0 -> f1
    // over the glide frames. Otherwise (D6) a fresh voice attacks and glides. A HOLD note holds its peak until ms + 60 ms
    // and releases over 30 ms unless a SLIDE continues it first.
    void start_lead(const Pending& p) {
        const double glide = p.slide ? double(p.glide_ms) * 0.001 * sr_ : 0.0;   // frames; 0 = a hammer-on
        const bool cont = p.slide && tie_ >= 0 && voices_[tie_].active && voices_[tie_].born == tie_born_ &&
                          voices_[tie_].wave == p.wave && voices_[tie_].env.hold && double(voices_[tie_].n) < voices_[tie_].env.hold_end;
        int slot;
        if (cont) {
            slot = tie_;
            Voice& v = voices_[slot];
            voice_settle(v);
            if (v.lane > 0 && p.lane == v.lane && hook_) hook_->start(v.lane - 1, p.fset, p.f1, false);   // settings follow; the envelope runs on (legato)
            v.env.init_ext(p.peak, v.level, p.ms, p.hold, 5.0, sr_);
            v.n = 0;
            v.d = v.env.d;
            v.is_music = p.music;
        } else {
            slot = pick_slot();
            const int jl = join_lane(p, true);
            // a lead that has no filter now plays the tune's fallback sound, as start_voice does (tonal waves only here)
            const bool fb = jl == 0 && p.dry_wave >= 0 && p.dry_wave != 4;
            Voice& dst = voices_[slot];
            dst = Voice();
            dst.lane = jl;
            dst.active = true;
            dst.is_music = p.music;
            dst.wave = fb ? p.dry_wave : p.wave;
            dst.env.init_ext(fb ? p.dry_peak : p.peak, 0.0, p.ms, p.hold, 3.0, sr_);
            dst.d = dst.env.d;
            dst.f = p.f0;
        }
        Voice& v = voices_[slot];
        const auto& tb = sh_->tables;
        v.mix_lane = p.mix_lane;
        v.born = ++seq_;
        v.f0 = p.f0;
        v.f1 = p.f1;
        if (!p.slide || p.f1 == p.f0) {
            v.f = p.f0;
            v.fmul = 1.0;
            v.sweep_end = v.d;
            v.pstep = 0.0f;
        } else if (glide < 1.0) {
            v.f = p.f1;                     // glide 0: the pitch steps at the onset, still legato
            v.fmul = 1.0;
            v.sweep_end = v.d;
            v.pstep = 0.0f;
        } else {
            v.f = p.f0;
            v.fmul = std::pow(p.f1 / p.f0, 1.0 / glide);
            v.sweep_end = glide;
            v.pstep = float(3.0 * std::log2(v.fmul));
        }
        v.pitch = tb.pitch(float(v.f));
        tie_ = p.hold ? slot : -1;
        tie_born_ = v.born;
    }

    // One frame of one voice, before the master gain.
    double voice_sample(Voice& vc) {
        const detail::Shared& sh = *sh_;
        const double env = vc.env.next(vc.n);
        vc.level = env;
        double x;
        if (vc.wave == 4) {
            if ((vc.n & 127) == 0) set_noise_rate(vc, vc.n);
            const size_t len = sh.noise.size();
            const size_t i0 = size_t(vc.vri);
            const double fr = vc.vri - double(i0);
            const size_t i1 = i0 + 1 >= len ? i0 + 1 - len : i0 + 1;
            const float xin = float((1.0 - fr) * sh.noise[i0] + fr * sh.noise[i1]);
            vc.vri += vc.rate;
            if (vc.vri >= double(len)) vc.vri -= double(len);
            const dsp::BiquadCoeffs& c = vc.bq;
            const float y = float(c.b0 * xin + c.b1 * vc.x1 + c.b2 * vc.x2 - c.a1 * vc.y1 - c.a2 * vc.y2);
            vc.x2 = vc.x1; vc.x1 = xin; vc.y2 = vc.y1; vc.y1 = y;
            x = y;
        } else {
            const dsp::WaveTables& tb = sh.tables;
            const int shape = (vc.wave >= 1 && vc.wave <= 3) ? vc.wave : 0;
            const float p = std::clamp(vc.pitch, 0.0f, float(tb.ranges - 1));
            const int r1 = int(p);
            const int r2 = r1 < tb.ranges - 1 ? r1 + 1 : r1;
            const float tf = p - float(r1);
            const float* hi = tb.table(shape, r1);
            const float* lo = tb.table(shape, r2);
            const unsigned mask = unsigned(tb.size - 1);
            unsigned i0 = unsigned(vc.vri);
            const double fr = double(float(vc.vri)) - double(i0);   // Chromium: static_cast<float>(vri) - index
            const unsigned i1 = (i0 + 1) & mask;
            i0 &= mask;
            const double sh_ = (1 - fr) * hi[i0] + fr * hi[i1];
            const double sl = (1 - fr) * lo[i0] + fr * lo[i1];
            x = double(float((1 - tf) * sh_ + tf * sl));
            // F3: the step is never negative (fmax: a NaN counts as 0; every frequency is clamped to 20..20,000 Hz long before this), so the position stays in
            // [0, size) and the wrap is one select; the same double as the old v - floor(v / size) * size for every step the synth can make
            vc.vri = dsp::wrap_phase(vc.vri + std::fmax(0.0, std::min(vc.f, 0.5 * sr_)) * tb.rate_scale, tb.size);
            if (vc.fmul != 1.0) {   // sweep: running product, no per-sample pow
                if (double(vc.n) + 1 >= vc.sweep_end) { vc.f = vc.f1; vc.pitch = tb.pitch(float(vc.f1)); vc.fmul = 1.0; }
                else { vc.f *= vc.fmul; vc.pitch += vc.pstep; }
            }
        }
        ++vc.n;
        return x * env;
    }

    static constexpr int kRun = Voice::kRun;
    // The bare wave of a tonal voice, cnt frames (a multiple of four, at most kRun): voice_sample's table reading with the position in 32 bits
    // and float arithmetic (kern::tone). f, pitch and the position move on as they do there.
    void wave_run(Voice& vc, float* out, int cnt) {
        const dsp::WaveTables& tb = sh_->tables;
        const int shape = (vc.wave >= 1 && vc.wave <= 3) ? vc.wave : 0;
        const float p = std::clamp(vc.pitch, 0.0f, float(tb.ranges - 1));
        const int r1 = int(p), r2 = r1 < tb.ranges - 1 ? r1 + 1 : r1;
        kern::Tone t;
        t.hi = tb.table(shape, r1);
        t.lo = tb.table(shape, r2);
        t.bits = table_bits_;
        const double fix = double(uint64_t(1) << (32 - t.bits)), step = std::fmax(0.0, std::min(vc.f, 0.5 * sr_)) * tb.rate_scale;
        t.ph = uint32_t(uint64_t(vc.vri * fix));
        t.inc = uint32_t(int64_t(step * fix + 0.5));
        t.tf = p - float(r1);
        t.dinc = 0; t.tfs = nullptr;
        float tfs[16];
        double adv = step * cnt;
        if (vc.fmul != 1.0) {      // a sweep: the steps are a geometric row, close enough to a straight one inside a short run
            t.dinc = uint32_t(int32_t(std::lround(step * (vc.fmul - 1.0) * fix)));
            float q = vc.pitch;                            // the pitch range moves as in voice_sample, by one float addition a frame
            for (int k = 0; k < cnt; ++k) { tfs[k] = std::clamp(q, 0.0f, float(tb.ranges - 1)) - float(r1); q += vc.pstep; }
            vc.pitch = q;
            t.tfs = tfs;
            double m = vc.fmul;
            for (int k = cnt; k > 1; k >>= 1) m *= m;      // fmul^cnt (cnt is a power of two in a sweep)
            adv = step * (m - 1.0) / (vc.fmul - 1.0);
            vc.f *= m;
        }
        kern::tone(t, out, cnt);
        vc.vri += adv;
        vc.vri -= std::floor(vc.vri / tb.size) * tb.size;
    }
    // The bare noise of a voice, cnt frames: voice_sample's arithmetic with the state in locals.
    void noise_run(Voice& vc, float* out, int cnt) {
        const float* nz = sh_->noise.data();
        const size_t len = sh_->noise.size();
        const double dl = double(len);
        const dsp::BiquadCoeffs c = vc.bq;
        double vri = vc.vri, x1 = vc.x1, x2 = vc.x2, y1 = vc.y1, y2 = vc.y2;
        int64_t n = vc.n;
        for (int k = 0; k < cnt;) {
            if ((n & 127) == 0) set_noise_rate(vc, n);
            const int m = int(std::min<int64_t>(cnt - k, 128 - (n & 127)));
            const double rate = vc.rate;
            for (int i = 0; i < m; ++i) {
                const size_t i0 = size_t(vri);
                const double fr = vri - double(i0);
                const size_t i1 = i0 + 1 >= len ? i0 + 1 - len : i0 + 1;
                const float xin = float((1.0 - fr) * nz[i0] + fr * nz[i1]);
                vri += rate;
                if (vri >= dl) vri -= dl;
                const float y = float(c.b0 * xin + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2);
                x2 = x1; x1 = xin; y2 = y1; y1 = y;
                out[k + i] = y;
            }
            k += m;
            n += m;
        }
        vc.vri = vri; vc.x1 = x1; vc.x2 = x2; vc.y1 = y1; vc.y2 = y2;
    }
    void set_noise_rate(Voice& vc, int64_t n) {   // k-rate playbackRate, on a grid of 128 frames from the voice's first frame
        if (vc.f1 == vc.f0) vc.rate = noise_rate(vc.f0);
        else if (double(n) >= vc.d) vc.rate = noise_rate(vc.f1);
        else vc.rate = noise_rate(vc.f0) * std::pow(noise_rate(vc.f1) / noise_rate(vc.f0), double(n) / vc.d);
    }
    // The envelope of cnt frames from frame n on, onto out (the bare wave); vc.level is the last frame's afterwards. False when this note's
    // envelope has no pieces.
    bool shape_run(Voice& vc, float* out, int cnt) {
        alignas(16) float tail[4];
        int k = 0;
        while (k < cnt) {
            const dsp::Envelope::Piece e = vc.env.piece(vc.n + k);
            if (e.n <= 0) return false;
            const int m = int(std::min<int64_t>(cnt - k, e.n)), m4 = m & ~3;
            double v = e.v0;
            if (e.mul == 1.0) {
                kern::ramp(out + k, m4, float(e.v0), float(e.dv));
                for (int i = m4; i < m; ++i) out[k + i] *= float(e.v0 + double(i) * e.dv);
                v = e.v0 + double(m - 1) * e.dv;
            } else {
                const double q2 = e.mul * e.mul;
                if (m4 > 0) {
                    tail[0] = float(v); tail[1] = float(v * e.mul); tail[2] = float(v * q2); tail[3] = float(v * q2 * e.mul);
                    kern::decay(out + k, m4, tail, float(q2 * q2));
                    for (int i = 0; i < m4; i += 4) v *= q2 * q2;
                }
                for (int i = m4; i < m; ++i) { out[k + i] *= float(v); v *= e.mul; }
                v /= e.mul;
            }
            vc.level = v;
            k += m;
        }
        vc.env.in_exp = false;      // a frame that goes through next() after this one finds its level anew
        return true;
    }

    // `cnt` frames of one voice (cnt <= env.stop - n) as floats in out[0, cnt): what cnt calls of voice_sample return, to within -90 dB of the voice
    // (float instead of double arithmetic, and a position in the wave table that is finer than voice_sample's), and the same bits however the
    // caller cuts them. vc.n counts the frames handed out.
    void voice_block(Voice& vc, float* out, int cnt) {
        int k = 0;
        if (vc.left > 0) {
            k = std::min(cnt, vc.left);
            std::memcpy(out, vc.ahead + (vc.run - vc.left), size_t(k) * sizeof(float));
            vc.left -= k;
        }
        const int64_t n0 = vc.n;
        while (k < cnt) {      // here a run begins
            vc.n = n0 + k;
            const int m = int(std::min<int64_t>(kRun, vc.env.stop - vc.n));
            if (m <= cnt - k) { voice_run(vc, out + k, m); k += m; continue; }
            vc.at = vc;
            voice_run(vc, vc.ahead, m);
            vc.run = m;
            vc.left = m - (cnt - k);
            std::memcpy(out + k, vc.ahead, size_t(cnt - k) * sizeof(float));
            k = cnt;
        }
        vc.n = n0 + cnt;
    }
    // The state as it is at the last frame handed out (a slurred note goes on from there), not at the end of the run begun: the run's first
    // frames once more from its beginning. The run is over with that.
    void voice_settle(Voice& vc) {
        if (vc.left <= 0) return;
        const int m = vc.run - vc.left;
        static_cast<VoiceState&>(vc) = vc.at;
        voice_run(vc, vc.ahead, m);
        vc.left = 0;
    }

    // One run: cnt frames (at most kRun) from vc.n on. What comes out, and the state after it, hang on the state before it and on cnt alone. The few
    // frames around the end of a sweep, the last ones of a run that is no multiple of four and the notes of 1 to 4 ms go through voice_sample itself.
    void voice_run(Voice& vc, float* out, int cnt) {
        int k = 0;
        const bool pieces = vc.env.ext || vc.env.h >= vc.env.a;
        while (k < cnt) {
            int m = std::min(cnt - k, kRun);
            if (!block_voices_ || !pieces) m = 0;
            else if (vc.wave != 4) {
                if (vc.fmul != 1.0) {
                    const double left = vc.sweep_end - 1.0 - double(vc.n);      // frames before the one that ends the sweep
                    // wave_run takes the steps of a sweep for a straight row. They are a geometric one, and after m frames the position is off by
                    // step * (fmul - 1)^2 * m^3 / 6 entries: a run is only so long that this stays below what voice_sample's own rounding makes.
                    const double bend = vc.f * sh_->tables.rate_scale * (vc.fmul - 1.0) * (vc.fmul - 1.0) * (1.0 / 6.0);
                    const int most = m;
                    m = std::max(vc.f0, vc.f1) > 0.5 * sr_ ? 0 : 16;
                    while (m > 0 && (m > most || double(m) > left || bend * double(m * m * m) > 0.0005)) m = m > 4 ? m >> 1 : 0;
                    // a run reads two tables: none over the point where the sweep goes on to the next one
                    const float top = float(sh_->tables.ranges - 1), last = vc.pitch + float(m - 1) * vc.pstep;
                    if (m > 0 && int(std::clamp(vc.pitch, 0.0f, top)) != int(std::clamp(last, 0.0f, top))) m = 0;
                } else m &= ~3;
            }
            if (m <= 0) { out[k++] = float(voice_sample(vc)); continue; }
            if (vc.wave == 4) noise_run(vc, out + k, m); else wave_run(vc, out + k, m);
            shape_run(vc, out + k, m);
            vc.n += m;
            k += m;
        }
    }

    // Lanes & mix bus (plan_FILTER_LAB 6.1, plan_MUSIC_MIX S3-S5):
    //   - Filtered lanes sum into bus_[0..2] -> lane filter -> music_bus_.
    //   - Unfiltered music voices + pad_voices_[0..2] sum into music_bus_.
    //   - Per-lane sends (excluding kick, mix_lane 5) feed the single shared reverb_room -> music_bus_.
    //   - music_bus_ runs through the single shared bus_glue (glue + kick ducking).
    //   - SFX voices sum into sfx_ and bypass BOTH reverb_room and bus_glue completely.
    void mix_lanes(float* out, int from, int n) {
        const bool to_bus = !(cut_ && fade_left_ == 0);   // after the cut has faded, lane voices are plain dry voices
        const bool rev_active = rev_on_ && hook_ && hook_->reverb_available() && to_bus;
        const size_t bytes = size_t(n) * sizeof(float);
        for (int l = 0; l < 3; ++l) if (lane_busy(l)) std::memset(bus_[l], 0, bytes);
        std::memset(music_bus_, 0, bytes);
        std::memset(sfx_, 0, bytes);
        if (rev_active || rev_ringing_) std::memset(rev_in_, 0, bytes);
        const float sg[5] = {
            float(mix_[3]) / 15.0f, float(mix_[4]) / 15.0f, float(mix_[5]) / 15.0f,
            float(mix_[6]) / 15.0f, float(mix_[7]) / 15.0f
        };
        const float rev_ret = float(mix_[2]) / 15.0f;
        bool lane_voice[3] = {false, false, false};
        bool any_rev_send = false, any_music = false;
        // each voice renders its block into vx_, then adds it where its sample goes; the voices go in the old order (main, then pad), so every
        // bus sum adds the same floats in the same order as the one-frame-at-a-time loop did
        for (int v = 0; v < kMaxVoices + kMaxPadVoices + kMaxSoftVoices; ++v) {
            const bool soft = v >= kMaxVoices + kMaxPadVoices, pad = v >= kMaxVoices && !soft;
            Voice& vc = soft ? soft_voices_[v - kMaxVoices - kMaxPadVoices] : pad ? pad_voices_[v - kMaxVoices] : voices_[v];
            if (!vc.active) continue;
            const int cnt = int(std::min<int64_t>(n, vc.env.stop - vc.n));
            if (cnt <= 0) { vc.active = false; continue; }
            voice_block(vc, vx_, cnt);
            if (cnt < n) vc.active = false;   // the voice ended inside this block (one that ends with the block is dropped by the next, as before)
            if (!pad && vc.lane > 0 && to_bus) {   // (a soft tone has no lane and is no music: it goes to sfx_)
                kern::add(bus_[vc.lane - 1], vx_, cnt);
                lane_voice[vc.lane - 1] = true;
                any_music = true;
            } else if (pad || vc.is_music) {
                kern::add(music_bus_, vx_, cnt);
                any_music = true;
                if (rev_active) {
                    float g = 0.0f;
                    if (pad) g = sg[3];
                    else {
                        const int ml = vc.mix_lane;
                        if (ml >= 1 && ml <= 4) g = sg[ml - 1];
                        else if (ml == 6) g = sg[4];   // snare/hat; kick (ml == 5) never sends to reverb
                    }
                    if (g > 0.0f) {
                        kern::add_scaled(rev_in_, vx_, g, cnt);
                        any_rev_send = true;
                    }
                }
            } else {
                kern::add(sfx_, vx_, cnt);
            }
        }
        const double w_step = 1.0 / double(kFadeFrames);
        const int fade0 = fade_left_;
        const int fade_in0 = fade_in_left_;
        for (int l = 0; l < 3; ++l) {
            if (!ringing_[l] || !hook_) continue;
            if (!to_bus) { ringing_[l] = false; continue; }
            std::memcpy(wet_[l], bus_[l], size_t(n) * sizeof(float));
            const int64_t t0 = now_ns();
            hook_->process(l, wet_[l], n);
            const int64_t dt = now_ns() - t0;
            call_ns_ += dt;
            filter_ns_ += dt;
            if (lane_voice[l]) { idle_[l] = 0; }
            else {
                const float pk = kern::peak(wet_[l], n);
                if (pk < 1e-5f) { idle_[l] += n; if (idle_[l] >= sr_ / 10) ringing_[l] = false; }
                else idle_[l] = 0;
            }
            if (rev_active && sg[l] > 0.0f) {
                kern::add_scaled(rev_in_, wet_[l], sg[l], n);
                if (kern::peak(wet_[l], n) * sg[l] != 0.0f) any_rev_send = true;
            }
        }
        // Merge filtered lane outputs (or crossfade during safety cut) into music_bus_.
        // The weight of the filtered signal at sample i of this chunk: 1 with no cut, 256 steps down to 0 over the fade, 0 after it.
        auto wt = [&](int i) { return cut_ ? (i < fade0 ? double(fade0 - i) * w_step : 0.0) : 1.0; };
        auto win = [&](int i) { return i < fade_in0 ? (1.0 - double(fade_in0 - i) * w_step) : 1.0; };
        if (!cut_) {
            for (int l = 0; l < 3; ++l) if (ringing_[l] || lane_voice[l]) kern::add(music_bus_, wet_[l], n);
        } else for (int i = 0; i < n; ++i) {
            float mb = music_bus_[i];
            const double w = wt(i);
            for (int l = 0; l < 3; ++l) {
                if (!ringing_[l] && !lane_voice[l]) continue;
                if (w > 0.0) mb += float(double(wet_[l][i]) * w + double(bus_[l][i]) * (1.0 - w));
                else mb += bus_[l][i];   // H3: after the fade of this chunk the lane plays dry, it does not drop out
            }
            music_bus_[i] = mb;
        }
        if (cut_) fade_left_ = std::max(0, fade0 - n);
        else if (fade_in0 > 0) fade_in_left_ = std::max(0, fade_in0 - n);
        // Shared reverb tank (runs only when sending or tail ringing, and not safety-cut).
        if (any_rev_send) { rev_ringing_ = true; rev_idle_ = 0; }
        if (rev_ringing_ && hook_ && hook_->reverb_available() && to_bus) {
            const int64_t t0 = now_ns();
            hook_->reverb_process(rev_in_, rev_out_, n, mix_[0], mix_[1]);
            const int64_t dt = now_ns() - t0;
            call_ns_ += dt;
            filter_ns_ += dt;
            const float pk = kern::peak(rev_out_, n);
            if (!any_rev_send && pk < 1e-5f) {
                rev_idle_ += n;
                if (rev_idle_ >= sr_ / 10) rev_ringing_ = false;
            } else {
                rev_idle_ = 0;   // a send, or a tail that is still above the floor: the idle time starts again
            }
            if (!cut_ && fade_in0 == 0) {
                kern::add_scaled(music_bus_, rev_out_, rev_ret, n);
            } else if (!cut_) {   // fade the returning reverb tank in smoothly when the cut lifts under sounding music
                for (int i = 0; i < n; ++i) { const double w = win(i); if (w > 0.0) music_bus_[i] += float(double(rev_out_[i] * rev_ret) * w); }
            } else {   // H4: the tail goes out with the same crossfade as the lanes, not with a step
                for (int i = 0; i < n; ++i) { const double w = wt(i); if (w > 0.0) music_bus_[i] += float(double(rev_out_[i] * rev_ret) * w); }
            }
        } else if (!to_bus) {
            rev_ringing_ = false;
            glue_ringing_ = false; glue_idle_ = 0;   // H4: the glue is not running either, so no stale tail stays marked
        }
        // Shared music-bus glue compressor + kick ducking (never touches sfx_!).
        const bool want_glue = (glue_on_ || duck_on_) && hook_ && hook_->glue_available() && to_bus;
        if (any_music && want_glue) { glue_ringing_ = true; glue_idle_ = 0; }
        if (want_glue && glue_ringing_) {
            if (cut_ || fade_in0 > 0) std::memcpy(glue_dry_, music_bus_, size_t(n) * sizeof(float));
            const int64_t t0 = now_ns();
            if (glue_learn_) {
                // a counter that is no kick (see apply_mix_locked; also the one a reset in the middle of a tune left behind): one silent
                // frame with no duck depth teaches it to the script, so the block that follows ducks only for a kick of its own
                float z = 0.0f;
                hook_->glue_process(&z, 1, mix_[8], mix_[9], glue_learn_trig_ == 0 ? mix_[11] : 0, mix_[12], glue_learn_trig_);
                glue_learn_ = false;
            }
            hook_->glue_process(music_bus_, n, mix_[8], mix_[9], mix_[11], mix_[12], last_kick_trig_);
            const int64_t dt = now_ns() - t0;
            call_ns_ += dt;
            filter_ns_ += dt;
            if (cut_) {   // H4: the glued sum gives way to the dry one over the fade (the dry one is what plays from the next chunk)
                for (int i = 0; i < n; ++i) { const double w = wt(i); music_bus_[i] = float(double(music_bus_[i]) * w + double(glue_dry_[i]) * (1.0 - w)); }
            } else if (fade_in0 > 0) {   // fade the returning glue back in smoothly when the cut lifts under sounding music
                for (int i = 0; i < n; ++i) { const double w = win(i); music_bus_[i] = float(double(music_bus_[i]) * w + double(glue_dry_[i]) * (1.0 - w)); }
            }
            if (!any_music) {
                // H7: the glue is multiplicative, so silence in is silence out at once, but its ducking and compressor envelopes are
                // still moving (the duck release up to 500 ms, the compressor release up to 160 ms): the script keeps running until
                // they have settled (5 time constants), so a later note meets them where their release brought them, not frozen.
                const float pk = kern::peak(music_bus_, n);
                if (pk < 1e-5f) {
                    glue_idle_ += n;
                    if (glue_idle_ >= glue_settle_samples()) glue_ringing_ = false;
                } else {
                    glue_idle_ = 0;
                }
            } else {
                glue_idle_ = 0;
            }
        }
        const float master = kMaster * user_gain.load(std::memory_order_relaxed);
        kern::sum_scaled(out + from, music_bus_, sfx_, master, n);
        if (master_stage_) comp_.process_block(out + from, n);
        kern::clip(out + from, n);
    }

    void mix(float* out, int from, int to) {
        bool any = false, lane_voice = false, pad_any = false, soft_any = false;
        for (int v = 0; v < kMaxVoices; ++v) if (voices_[v].active) { any = true; if (voices_[v].lane > 0) lane_voice = true; }
        for (int v = 0; v < kMaxPadVoices; ++v) if (pad_voices_[v].active) { any = true; pad_any = true; }
        for (int v = 0; v < kMaxSoftVoices; ++v) if (soft_voices_[v].active) soft_any = true;
        const bool mix_on = hook_ && ((rev_on_ && any) || rev_ringing_ || ((glue_on_ || duck_on_) && (any || glue_ringing_)));
        const bool lanes_on = pad_any || mix_on || (hook_ && (lane_voice || ringing_[0] || ringing_[1] || ringing_[2] || fade_left_ > 0));
        if (lanes_on) {
            for (int c = from; c < to; c += kChunk) mix_lanes(out, c, std::min(kChunk, to - c));
            return;
        }
        fade_in_left_ = 0;
        if (!any && !soft_any && idle_skip_ && (!master_stage_ || comp_.idle())) {
            if (master_stage_) comp_.skip(to - from);
            return;   // out[from, to) stays +0.0f, which is what the per-sample path produces
        }
        for (int c = from; c < to; c += kChunk) {
            const int n = std::min(kChunk, to - c);
            // music and effects in two sums, added at the end, as in mix_lanes: which of the two ways a block goes can hang on how the sound is cut
            std::memset(sum_, 0, size_t(n) * sizeof(float));
            std::memset(sfx_, 0, size_t(n) * sizeof(float));
            for (int v = 0; v < kMaxVoices + (soft_any ? kMaxSoftVoices : 0); ++v) {
                Voice& vc = v < kMaxVoices ? voices_[v] : soft_voices_[v - kMaxVoices];
                if (!vc.active) continue;
                const int cnt = int(std::min<int64_t>(n, vc.env.stop - vc.n));
                if (cnt <= 0) { vc.active = false; continue; }
                voice_block(vc, vx_, cnt);
                if (cnt < n) vc.active = false;
                kern::add(v < kMaxVoices && vc.is_music ? sum_ : sfx_, vx_, cnt);
            }
            const float master = kMaster * user_gain.load(std::memory_order_relaxed);
            kern::sum_scaled(out + c, sum_, sfx_, master, n);
            if (master_stage_) comp_.process_block(out + c, n);
            kern::clip(out + c, n);                            // a safety net only: the compressor keeps the game under ~0.9
        }
    }

    LaneHook* hook_ = nullptr;
    int max_lanes_ = 3, cut_calls_ = 3;
    double cut_ratio_ = 0.6, load_ewma_ = 0.0, overrun_score_ = 0.0;
    int64_t (*clock_fn_)(void*) = nullptr;
    void* clock_user_ = nullptr;
    bool cut_ = false, retried_ = false;
    int trips_ = 0;
    int64_t cut_pos_ = 0, first_trip_pos_ = -1;
    int over_run_ = 0, fade_left_ = 0, fade_in_left_ = 0;
    int64_t filter_ns_ = 0;       // all filter time since the start, for the tools
    int64_t call_ns_ = 0;         // filter time inside the current render() call
    bool ringing_[3] = {false, false, false};   // the lane's filter may still sound (a voice, or a tail above 1e-5)
    int idle_[3] = {0, 0, 0};                    // samples of silence since the last voice ended
    int32_t mix_[kMixFields] = {};
    bool rev_on_ = false, glue_on_ = false, duck_on_ = false;
    bool rev_ringing_ = false, glue_ringing_ = false;
    int rev_idle_ = 0, glue_idle_ = 0;
    // the samples of silence after which the glue's envelopes have settled: 5 time constants of the slowest one in use
    int glue_settle_samples() const {
        const int rel_ms = std::max(std::clamp(int(mix_[12]), 20, 500), 160);
        return int(int64_t(sr_) * rel_ms * 5 / 1000);
    }
    uint32_t last_kick_trig_ = 0;
    bool mute_dropped_ = false;
    bool glue_learn_ = false;          // the glue script must be told glue_learn_trig_ (a counter that is no kick) before its next block
    uint32_t glue_learn_trig_ = 0;
    float dry_[kChunk], bus_[3][kChunk], wet_[3][kChunk];
    float glue_dry_[kChunk], music_bus_[kChunk], sfx_[kChunk], rev_in_[kChunk], rev_out_[kChunk], vx_[kChunk], sum_[kChunk];
    bool block_voices_ = true;   // false: every voice frame by frame (the old way; the test compares the two)
    static int64_t steady_ns() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    int64_t now_ns() const { return clock_fn_ ? clock_fn_(clock_user_) : steady_ns(); }
    static constexpr float kMaster = 0.7f * 0.6f;   // audio.js: the volume preference (default 0.7) * 0.6
    const int sr_, reanchor_ahead_, base_lead_, max_burst_;
    const detail::Shared* const sh_;
    const int table_bits_;           // the wave tables have 1 << table_bits_ entries
    std::mutex mtx_;
    std::mutex in_mtx_;              // the inbox; taken for a copy only, and after mtx_ where both are held
    std::atomic<bool> busy_{false};  // a block is in work (or had to leave the inbox as it was)
    std::atomic<int64_t> posted_{0};
    std::atomic<int> trips_pub_{0};
    int in_n_ = 0;
    Posted inbox_[kInbox];
    bool master_stage_ = true;
    bool idle_skip_ = true;
    dsp::Compressor comp_;
    Voice voices_[kMaxVoices];
    Voice pad_voices_[kMaxPadVoices];
    Voice soft_voices_[kMaxSoftVoices];
    Pending pend_[kMaxPending];
    int64_t last_target_ = -1;
    int pend_n_ = 0;
    int dropped_ = 0;
    Starts starts_;
    int64_t start_delay_ = 0;        // the sum of the ways from a tick to its note, in samples
    uint64_t seq_ = 0;
    int64_t cut_notes_ = 0;
    int tie_ = -1;                   // the held lead voice a SLIDE continues, and its born stamp
    uint64_t tie_born_ = 0;
    static void cpu_relax() {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
        asm volatile("yield" ::: "memory");
#endif
    }
    std::atomic<int64_t> missed_samples_{0};
    std::atomic<int64_t> lock_misses_{0};
    int64_t pos_ = 0;                // samples rendered (the audio clock)
    bool anchored_ = false;
    bool anchor_first_ = false;      // the current anchor is the first since clear_voices / a deferral
    int extra_ = 0;                  // the part of the anchor's lead that is there for a loop whose ticks come late
    int cur_need_ = 0, prev_need_ = 0;   // the most any tick needed of it, in this window and the one before
    int64_t need_at_ = 0;            // where on the audio clock this window began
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
