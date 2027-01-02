// console/native/pocket_sdl.cpp - SDL2 windowed frontend of the native Ember Pocket runtime.
// Moved verbatim from console/linux/main.cpp (GA-POCKET-01).

#include "load_timing.hpp"
#include "pocket_sdl.hpp"

#include "display_core.hpp"
#include "alsa_hw.hpp"
#include "alsa_out.hpp"
#include "pocket_audio.hpp"
#include "pocket_filters.hpp"
#include "pocket_backend.hpp"
#include "pocket_jit_guard.hpp"
#include "pocket_message.hpp"
#include "pocket_settings.hpp"
#include "pocket_stop.hpp"
#include "pocket_overlap.hpp"
#include "pocket_perf.hpp"
#include "pocket_sdl_gl.hpp"
#include "pocket_status.hpp"

#include "ember_console.hpp"
#include "console_catalog.hpp"
#include "lit.hpp"
#include "market_client.hpp"
#include "pad_map.hpp"
#include "save_format.hpp"
#include "blob_store.hpp"
#include "cart_store.hpp"
#include "shell_raster.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <thread>
#include <cerrno>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iterator>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#ifdef __linux__
#include <unistd.h>
#endif
#include <SDL.h>

namespace fs = std::filesystem;

namespace ember::pocket {

// ---- Polyphonic chiptune audio (synth + tick-timed scheduler: pocket_audio.hpp) ----
static_assert(AudioScheduler::kFields == ember::console::kAudioFields, "audio record layout");
static_assert(AudioScheduler::kWaveMask == ember::console::kAudioWaveMask && AudioScheduler::kHold == ember::console::kAudioHold &&
                  AudioScheduler::kSlide == ember::console::kAudioSlide && AudioScheduler::kGlideShift == ember::console::kAudioGlideShift,
              "audio record field 0 flags (plan_MUSIC_SLIDE 5.1)");
static_assert(AudioScheduler::kLaneShift == ember::console::kAudioLaneShift && AudioScheduler::kDryShift == ember::console::kAudioDryShift &&
                  AudioScheduler::kDryVolShift == ember::console::kAudioDryVolShift,
              "audio record field 0 lane and fallback bits (plan_MUSIC_FILTERS 1.3)");

// The device's own rate: opening at it means the host's mixer (ALSA plug, PulseAudio, CoreAudio, WASAPI) has nothing to
// resample. The synth renders at whatever rate SDL actually returns (docs/planning/plan_NATIVE_AUDIO_PARITY.md section 10).
struct RatePick {
    int rate;
    bool forced;
    const char* source;
};

#if SDL_VERSION_ATLEAST(2, 24, 0) && defined(__linux__) && defined(__GNUC__)
// SDL_GetDefaultAudioInfo is SDL 2.24+. A plain reference would be an undefined dynamic symbol: the binary then needs SDL
// 2.24 wherever it is bound eagerly (-z now / LD_BIND_NOW), even though the call is guarded at run time. A weak
// reference resolves to null on an older libSDL2 and is never an error, so the same build runs on SDL 2.0.9 and later.
extern "C" __attribute__((weak)) int SDL_GetDefaultAudioInfo(char** name, SDL_AudioSpec* spec, int iscapture);
#endif

static int sdl_default_device_rate() {   // 0 = unknown
#if SDL_VERSION_ATLEAST(2, 24, 0)
#if defined(__linux__) && defined(__GNUC__)
    if (SDL_GetDefaultAudioInfo == nullptr) return 0;   // libSDL2 older than 2.24
#else
    SDL_version v;
    SDL_GetVersion(&v);   // a newer header than the runtime library: do not call it
    if (SDL_VERSIONNUM(v.major, v.minor, v.patch) < SDL_VERSIONNUM(2, 24, 0)) return 0;
#endif
    SDL_AudioSpec s{};
    char* name = nullptr;
    if (SDL_GetDefaultAudioInfo(&name, &s, 0) != 0) return 0;   // ALSA: "not supported"
    SDL_free(name);
    return s.freq;
#else
    return 0;   // SDL older than 2.24 headers: the symbol is never referenced
#endif
}

// EMBER_POCKET_AUDIO_RATE (32000..96000, or auto), else the default device's rate when SDL can tell, else 48000 (ALSA's
// dmix default, PulseAudio, PipeWire, and most WASAPI and CoreAudio devices).
static RatePick pick_audio_rate(bool quiet, bool ask_sdl) {
    if (const char* e = std::getenv("EMBER_POCKET_AUDIO_RATE"); e && *e && std::strcmp(e, "auto") != 0) {
        char* end = nullptr;
        const long v = std::strtol(e, &end, 10);
        if (end != e && end == e + std::strlen(e) && v >= AudioScheduler::kMinRate && v <= AudioScheduler::kMaxRate) return {int(v), true, "env"};
        if (!quiet) {
            std::fprintf(stderr, "warning: ignoring EMBER_POCKET_AUDIO_RATE='%s' (expected auto or %d to %d)\n", e,
                         AudioScheduler::kMinRate, AudioScheduler::kMaxRate);
        }
    }
    const int d = ask_sdl ? sdl_default_device_rate() : 0;      // (SDL can only tell once its audio runs)
    if (d >= AudioScheduler::kMinRate && d <= AudioScheduler::kMaxRate) return {d, false, "sdl-default"};
    return {48000, false, "default"};
}

// EMBER_POCKET_AUDIO_BUFFER: the callback size in samples (a power of two, 256 to 4096), else 512. On the ANS13 through ALSA's default (dmix) the size changes
// nothing: the device runs its own period of 1024. With the device opened directly (AUDIODEV=plughw:0,0, which SDL reads) the sound thread takes 1.06
// instead of 1.25 ms a frame in Ridge Run at 1024 (0.17 instead of 0.31 in the launcher), and the device's own buffer is 2 periods, so the delay is not longer
// than the dmix default's 4096 samples (plan_ARM_SPEED.md open question 2).
static int pick_audio_buffer(bool quiet) {
    const char* e = std::getenv("EMBER_POCKET_AUDIO_BUFFER");
    if (!e || !*e) return 512;
    char* end = nullptr;
    const long v = std::strtol(e, &end, 10);
    if (end != e && end == e + std::strlen(e) && v >= 256 && v <= 4096 && (v & (v - 1)) == 0) return int(v);
    if (!quiet) std::fprintf(stderr, "warning: ignoring EMBER_POCKET_AUDIO_BUFFER='%s' (expected a power of two from 256 to 4096)\n", e);
    return 512;
}

// The format asked of the device. On the handhelds the sound goes through ALSA's plug, which turned our mono floats into the card's stereo whole numbers one
// sample at a time; there the synth does it itself, four at a time and with the same rounding (kern::stereo32). EMBER_POCKET_AUDIO_FORMAT=float|s32 overrides;
// a device that refuses 32-bit stereo gets the floats as before.
static bool pick_audio_s32() {
    if (const char* e = std::getenv("EMBER_POCKET_AUDIO_FORMAT"); e && *e) return std::strcmp(e, "s32") == 0;
#if defined(__aarch64__) && defined(__linux__)
    const char* drv = SDL_GetCurrentAudioDriver();
    return drv && std::strcmp(drv, "alsa") == 0;
#else
    return false;
#endif
}

// Whether the synth writes to ALSA itself (alsa_out.hpp) instead of through SDL. EMBER_POCKET_AUDIO_OUT=alsa|sdl says it; without it SDL is the way
// until somebody has tried the volume keys and a headset with the other one (docs/LINUX_HANDHELD.md). Switched on here, it holds for the ARM
// handhelds, unless SDL was told to take another driver or a sound server is there, which SDL would prefer to ALSA as well.
static constexpr bool kDirectByDefault = false;
static bool pick_audio_direct() {
#if defined(__linux__)
    if (const char* e = std::getenv("EMBER_POCKET_AUDIO_OUT"); e && *e) return std::strcmp(e, "alsa") == 0;
#if defined(__aarch64__)
    if (!kDirectByDefault) return false;
    if (const char* e = std::getenv("SDL_AUDIODRIVER"); e && *e && std::strcmp(e, "alsa") != 0) return false;
    if (const char* e = std::getenv("EMBER_POCKET_AUDIO_FORMAT"); e && std::strcmp(e, "float") == 0) return false;      // (only SDL's way has the floats)
    if (const char* e = std::getenv("PULSE_SERVER"); e && *e) return false;
    std::string run = "/run";
    if (const char* e = std::getenv("XDG_RUNTIME_DIR"); e && *e) run = e;
    for (const std::string& q : {run + "/pulse/native", std::string("/run/pulse/native"), std::string("/var/run/pulse/native")}) if (access(q.c_str(), F_OK) == 0) return false;
    return true;
#endif
#endif
    return false;
}

struct AudioSynth {
    std::unique_ptr<ember::pocket::EmberLaneFilters> filters;   // the music's lane filters (Ember scripts); declared before sched: it outlives it
    int logged_trips = 0;      // the cut trips already reported on stderr
    std::unique_ptr<AudioScheduler> sched;   // made once the device is open, at the obtained rate (never with --no-audio)
    SDL_AudioDeviceID dev = 0;
    std::unique_ptr<ember::pocket::AlsaOut> direct;   // the synth's own way to ALSA; then SDL's audio is not even started (dev stays 0)
    int requested = 0;
    const char* rate_source = "";            // env | sdl-default | default | fallback
    SDL_AudioSpec have{};
    int hw_rate = 0;                         // ALSA: the hardware stream's rate (0 = unknown)
    bool hw_own = false;                     // hw_rate is this process's stream (false: a hardware stream, maybe another process's)
    bool s32 = false;                        // the device takes 32-bit whole numbers in stereo (pick_audio_s32); else mono floats
    float block[1024];                       // s32: the samples of one callback (or a part of it) before they are turned

    int scheduler_rate() const { return sched ? sched->sample_rate() : 0; }

    // ALSA only: the hardware stream's rate right after an open (the device is still paused), identified against a snapshot
    // taken before it (see alsa_hw.hpp). SDL cannot see it: plug converts silently.
    void read_hw_rate(const std::vector<alsa_hw::Stream>& before) {
        hw_rate = 0;
        hw_own = false;
#ifdef __linux__
        const alsa_hw::Pick pk = alsa_hw::pick(before, alsa_hw::snapshot(), int(getpid()));
        hw_rate = pk.rate;
        hw_own = pk.own;
#else
        (void)before;
#endif
    }

    // ALSA without SDL (alsa_out.hpp): the device SDL would open, at its own rate. False: nothing is open.
    bool init_direct(bool quiet) {
        ember::pocket::AlsaApi api;
        if (!api.load()) return false;
        const RatePick pick = pick_audio_rate(quiet, false);
        const char* name = std::getenv("AUDIODEV");
        const std::string device = name && *name ? name : "default";
        auto out = std::make_unique<ember::pocket::AlsaOut>();
        std::vector<alsa_hw::Stream> before;
#ifdef __linux__
        before = alsa_hw::snapshot();
#endif
        const int period = pick_audio_buffer(quiet);
        if (!out->open(api, device, pick.rate, period)) return false;
        requested = pick.rate;
        rate_source = pick.source;
        read_hw_rate(before);
        if (!pick.forced && hw_own && hw_rate != out->rate() && hw_rate >= AudioScheduler::kMinRate && hw_rate <= AudioScheduler::kMaxRate) {
            // the card runs at another rate: asked for that one, nothing between the synth and the card resamples (see init())
            const int first_hw = hw_rate;
            auto again = std::make_unique<ember::pocket::AlsaOut>();
            out->stop();
            if (again->open(api, device, first_hw, period)) { out = std::move(again); requested = first_hw; rate_source = "alsa-hw"; hw_rate = first_hw; }
            else if (!out->open(api, device, pick.rate, period)) return false;
        }
        s32 = true;
        have = SDL_AudioSpec{};
        have.freq = out->rate();
        have.samples = Uint16(out->block());
        make_synth(out->block() / 2);      // (the scheduler reckons with two blocks at once, as SDL's callbacks come; here every block waits for its room)
        direct = std::move(out);
        direct->start(sched.get());
        return true;
    }

    bool init(bool quiet) {
        if (pick_audio_direct()) {
            if (init_direct(quiet)) return true;
            if (!quiet) std::fprintf(stderr, "audio: ALSA could not be opened directly; SDL's way is taken\n");
        }
        if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) return false;
        const RatePick pick = pick_audio_rate(quiet, true);
        SDL_AudioSpec want{};
        want.freq = pick.rate;
        s32 = pick_audio_s32();
        want.format = s32 ? AUDIO_S32SYS : AUDIO_F32SYS;
        want.channels = s32 ? 2 : 1;
        want.samples = Uint16(pick_audio_buffer(quiet));
        want.callback = &AudioSynth::sdl_callback;
        want.userdata = this;
        requested = pick.rate;
        rate_source = pick.source;
        std::vector<alsa_hw::Stream> before;
#ifdef __linux__
        before = alsa_hw::snapshot();   // the driver name is only known once a device is open: snapshot unconditionally (cheap)
#endif
        dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, pick.forced ? 0 : SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
        if (dev == 0 && s32) {
            s32 = false;
            want.format = AUDIO_F32SYS;
            want.channels = 1;
            dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, pick.forced ? 0 : SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
        }
        if (dev != 0 && (have.freq < AudioScheduler::kMinRate || have.freq > AudioScheduler::kMaxRate)) {
            SDL_CloseAudioDevice(dev);   // e.g. a 192 kHz mix format: let SDL convert from 48 kHz instead
            want.freq = 48000;
            requested = 48000;
            rate_source = "fallback";
            dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        }
        if (dev == 0) return false;
        const char* drv = SDL_GetCurrentAudioDriver();
        const bool alsa = drv && std::strcmp(drv, "alsa") == 0;
        // Read before unpausing: the hardware rate is known once the device is open, through plug -> dmix -> hw. ALSA's plug
        // resamples linearly when the synth's rate differs from it, so a guess of 48000 on a dmix at 44100 would turn "no
        // resampling" into a resampling one. The device is closed and opened once at the hardware rate (EMBER_POCKET_AUDIO_RATE
        // is the user's word and is kept). Only the game's own stream counts: a stream another process holds says nothing.
        if (alsa) {
            read_hw_rate(before);
            if (!pick.forced && hw_own && hw_rate != have.freq && hw_rate >= AudioScheduler::kMinRate && hw_rate <= AudioScheduler::kMaxRate) {
                const SDL_AudioSpec first = have;
                const int first_hw = hw_rate;
                SDL_CloseAudioDevice(dev);
                std::vector<alsa_hw::Stream> before2;
#ifdef __linux__
                before2 = alsa_hw::snapshot();
#endif
                want.freq = first_hw;
                dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
                if (dev != 0) {
                    requested = first_hw;
                    rate_source = "alsa-hw";
                    read_hw_rate(before2);
                    if (!hw_own) hw_rate = first_hw;   // the reopened stream is not identifiable (a held dmix): same device, same rate
                } else {   // the hardware rate was refused: keep the first open
                    want.freq = requested;
                    dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
                    if (dev == 0) { have = first; return false; }
                    hw_rate = first_hw;
                }
            }
        }
        make_synth(have.samples);
        SDL_PauseAudioDevice(dev, 0);
        return true;
    }
    // The synth at the device's rate (have.freq), with its filters; `block` is how many samples the device asks for at once.
    void make_synth(int block) {
        if (warm) warm->join();   // the wavetables of the rate are built by now when it is the one guessed
        ember::lt_event("sched_begin");
        sched = std::make_unique<AudioScheduler>(have.freq);   // the tables are built here: main thread, device still paused
        ember::lt_event("sched_end");
        const char* ev = std::getenv("EMBER_POCKET_EVEN_AUDIO");
        if (ev && std::strcmp(ev, "0") == 0) sched->even = false;
        sched->set_buffer_samples(block);
        ember::lt_event("filters_begin");
        start_filters(have.freq);
        ember::lt_event("filters_end");
    }

    void shutdown() {
        if (direct) direct->stop();
        if (dev != 0) {
            SDL_CloseAudioDevice(dev);
            dev = 0;
        }
    }

    void clear_voices() { if (sched) { sched->clear_voices(); } }
    // The device stops (a message screen is up, or the system sent the program to the background) and goes on from the same sample.
    void pause(bool on) {
        if (direct) direct->hold(on);
        if (dev != 0) SDL_PauseAudioDevice(dev, on ? 1 : 0);
    }

    // The tune text's filter lines (docs/planning/plan_FILTER_LAB.md 6.1): the Ember filter scripts, made into machine
    // code at build time (nothing is compiled at start), called from the audio thread. Every machine filters all three lanes, as the web
    // does; the handheld (aarch64) takes Quality 0. (Until 2027-01 it took ONE lane, when a lane cost 45 percent of its core: a tune with a filter on
    // its lead or arp was up to 8 dB off the web's in some bands. A lane now takes 15 to 75 million instructions a second there, by the filter.) With fewer
    // lanes the bass goes first, then lead, then arp. EMBER_POCKET_FILTERS=0
    // plays every tune dry, EMBER_POCKET_FILTER_QUALITY=0|1 and EMBER_POCKET_FILTER_LANES=1..3 override.
    // The settings of the lane filters, from the build and the environment (0 lanes: no filters at all).
    static void filter_plan(int& quality, int& lanes) {
        lanes = 0;
        const char* off = std::getenv("EMBER_POCKET_FILTERS");
        if (off && std::strcmp(off, "0") == 0) return;
#if defined(__aarch64__)
        quality = 0; lanes = 3;
#else
        quality = 1; lanes = 3;
#endif
        if (const char* q = std::getenv("EMBER_POCKET_FILTER_QUALITY"); q && *q) quality = std::atoi(q) != 0;
        if (const char* l = std::getenv("EMBER_POCKET_FILTER_LANES"); l && *l) lanes = std::clamp(std::atoi(l), 1, 3);
    }
    // What a thread of its own made while the cart loaded and the display came up (AudioWarm below): the lane filters for a rate, and the shared
    // wavetables of that rate (the scheduler's constructor finds them built). Used only when the device really gives that rate; else made here as before.
    struct AudioWarm {
        std::thread th;
        std::unique_ptr<ember::pocket::EmberLaneFilters> filters;
        int rate = 0, quality = 0;
        bool filters_ok = false;
        void start() {
            if (const char* w = std::getenv("EMBER_POCKET_AUDIO_WARM"); w && std::strcmp(w, "0") == 0) return;   // off: the audio is made after the join, as before (for comparing)
            int lanes = 0;
            filter_plan(quality, lanes);
            rate = 48000;   // what pick_audio_rate gives where SDL cannot name the device's rate (ALSA), the usual case on the handhelds
            if (const char* e = std::getenv("EMBER_POCKET_AUDIO_RATE"); e && *e && std::strcmp(e, "auto") != 0) {
                char* end = nullptr;
                const long v = std::strtol(e, &end, 10);
                if (end != e && *end == '\0' && v >= AudioScheduler::kMinRate && v <= AudioScheduler::kMaxRate) rate = int(v);
            }
            th = std::thread([this, lanes]() {
                ember::lt_event("audio_warm_begin");
                (void)ember::pocket::detail::shared_for(rate);
                if (lanes > 0) {
                    auto f = std::make_unique<ember::pocket::EmberLaneFilters>();
                    std::string err;
                    filters_ok = f->init(rate, quality, err);
                    if (filters_ok) filters = std::move(f);
                }
                ember::lt_event("audio_warm_end");
            });
        }
        // Waits for the thread; a result for another rate or quality is dropped.
        void join() { if (th.joinable()) th.join(); }
        ~AudioWarm() { join(); }
    };
    AudioWarm* warm = nullptr;

    void start_filters(int rate) {
        int quality = 0, lanes = 0;
        filter_plan(quality, lanes);
        if (lanes == 0) return;
        if (warm) {
            warm->join();
            if (warm->filters && warm->rate == rate && warm->quality == quality) { filters = std::move(warm->filters); sched->set_lane_hook(filters.get(), lanes); return; }
            warm->filters.reset();
        }
        filters = std::make_unique<ember::pocket::EmberLaneFilters>();
        std::string err;
        if (!filters->init(rate, quality, err)) { filters.reset(); return; }
        sched->set_lane_hook(filters.get(), lanes);
    }

    void queue_events(const int32_t* aq, int count, int music_from, int64_t frame, int backlog) {
        if ((dev == 0 && !direct) || !sched) return;
        sched->queue(aq, count, music_from, frame, backlog, ec_audio_filters(), ec_audio_mix());
        if (direct) direct->wake();
        if (sched->trips_now() != logged_trips) {   // (asked without the lock: a block in work would hold the game up)
            const auto ti = sched->trip_info();
            logged_trips = ti.trips;
            std::fprintf(stderr, "audio: the filters took too much of the audio time (%.0f%%) at %.1f s; every lane plays dry %s\n",
                         100.0 * ti.load, ti.last_trip_s,
                         ti.sticky ? "until the next cart" : "for 6 s, then the filters get one more try");
        }
    }

    static void sdl_callback(void* userdata, Uint8* stream, int len) {
        if (!userdata || !stream || len <= 0) return;
        auto* self = static_cast<AudioSynth*>(userdata);
        const int frame = self->s32 ? 2 * int(sizeof(int32_t)) : int(sizeof(float)), n = len / frame;
        const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (!self->sched) { std::memset(stream, 0, size_t(len)); return; }
        self->sched->note_callback(n, ns);
        if (!self->s32) self->sched->render(reinterpret_cast<float*>(stream), n);
        else for (int i = 0; i < n; i += int(std::size(self->block))) {
            const int m = std::min(n - i, int(std::size(self->block)));
            self->sched->render(self->block, m);
            ember::pocket::kern::stereo32(self->block, reinterpret_cast<int32_t*>(stream) + 2 * i, m);
        }
        if (n * frame < len) std::memset(stream + n * frame, 0, size_t(len - n * frame));
    }
};

static_assert(SDL_CONTROLLER_BUTTON_A == kGcA && SDL_CONTROLLER_BUTTON_B == kGcB && SDL_CONTROLLER_BUTTON_X == kGcX &&
              SDL_CONTROLLER_BUTTON_Y == kGcY && SDL_CONTROLLER_BUTTON_BACK == kGcBack &&
              SDL_CONTROLLER_BUTTON_START == kGcStart && SDL_CONTROLLER_BUTTON_LEFTSHOULDER == kGcLeftShoulder &&
              SDL_CONTROLLER_BUTTON_RIGHTSHOULDER == kGcRightShoulder && SDL_CONTROLLER_BUTTON_DPAD_UP == kGcDpadUp &&
              SDL_CONTROLLER_BUTTON_DPAD_DOWN == kGcDpadDown && SDL_CONTROLLER_BUTTON_DPAD_LEFT == kGcDpadLeft &&
              SDL_CONTROLLER_BUTTON_DPAD_RIGHT == kGcDpadRight && SDL_CONTROLLER_AXIS_LEFTX == kGcLeftX &&
              SDL_CONTROLLER_AXIS_LEFTY == kGcLeftY && SDL_CONTROLLER_AXIS_RIGHTX == kGcRightX &&
              SDL_CONTROLLER_AXIS_RIGHTY == kGcRightY && SDL_CONTROLLER_AXIS_TRIGGERLEFT == kGcTriggerLeft &&
              SDL_CONTROLLER_AXIS_TRIGGERRIGHT == kGcTriggerRight,
              "pad_map.hpp's SDL index mirror must match SDL_GameController");

struct InputState {
    SDL_GameController* controller = nullptr;
    SDL_Joystick* joystick = nullptr;
    int key_bits = 0;
    int deadzone = kStickDeadzone;
    bool pad_log = false;
    bool quiet = false;
    bool saw_key = false, saw_mouse = false, saw_touch = false;   // for pad_caps()
    // Keyboard sticks (4.4): WASD is the left stick, the arrows the right. One flag per key.
    bool k_lx_neg = false, k_lx_pos = false, k_ly_neg = false, k_ly_pos = false;
    bool k_rx_neg = false, k_rx_pos = false, k_ry_neg = false, k_ry_pos = false;
    // EMBER_POCKET_PAD_LOG: the raw axes over the last second.
    int log_ticks = 0;
    int16_t log_min[8] = {}, log_max[8] = {};
    bool log_fresh = true;

    void init_from_env() {
        bool bad = false;
        deadzone = parse_deadzone(std::getenv("EMBER_POCKET_STICK_DEADZONE"), kStickDeadzone, &bad);
        if (bad) std::fprintf(stderr, "warning: EMBER_POCKET_STICK_DEADZONE must be 0..32766; using %d\n", deadzone);
        const char* pl = std::getenv("EMBER_POCKET_PAD_LOG");
        pad_log = pl && *pl && std::strcmp(pl, "0") != 0;
        if (const char* ck = std::getenv("EMBER_POCKET_CLICKS")) {   // the ANS13's stick clicks as raw joystick button numbers: "l,r"
            int l = -1, r = -1;
            if (std::sscanf(ck, "%d,%d", &l, &r) == 2 && l >= 0 && l < 32 && r >= 0 && r < 32) { g_ans13_l3 = l; g_ans13_r3 = r; }
            else std::fprintf(stderr, "warning: EMBER_POCKET_CLICKS must be two raw button numbers like 11,12; ignored\n");
        }
    }

    const char* pad_path() const {
        if (controller) return "controller";
        if (joystick) return raw_is_ans13(read_raw()) ? "raw-ans13" : "raw-generic";
        return "none";
    }

    void print_pad() const {
        if (quiet) return;
        SDL_Joystick* j = controller ? SDL_GameControllerGetJoystick(controller) : joystick;
        if (!j) { std::printf("PAD none dz=%d\n", deadzone); return; }
        char guid[64] = "";
        SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(j), guid, sizeof guid);
        const char* nm = SDL_JoystickName(j);
        std::printf("PAD name=\"%s\" guid=%s path=%s dz=%d\n", nm ? nm : "", guid, pad_path(), deadzone);
        std::fflush(stdout);
    }

    void open_first_pad() {
        close_pad();
        const int n = SDL_NumJoysticks();
        for (int i = 0; i < n; ++i) {
            if (SDL_IsGameController(i)) {
                controller = SDL_GameControllerOpen(i);
                if (controller) { print_pad(); return; }
            }
        }
        if (n > 0) joystick = SDL_JoystickOpen(0);
        print_pad();
    }

    void close_pad() {
        if (controller) {
            SDL_GameControllerClose(controller);
            controller = nullptr;
        }
        if (joystick) {
            SDL_JoystickClose(joystick);
            joystick = nullptr;
        }
    }

    // What the player has in hand, told to the cart (pad_caps): the pad's facts, and the keyboard and mouse of a desktop.
    int pad_caps() const {
        if (const char* e = std::getenv("EMBER_POCKET_PAD_CAPS")) return int(std::strtol(e, nullptr, 0));   // tests and the first-frame help
        int c = controller ? caps_controller() : (joystick ? caps_raw(read_raw()) : 0);
        if (!controller && !joystick) c |= kCapKeyboard | kCapMouse;   // a desktop with no pad
        if (saw_key) c |= kCapKeyboard;
        if (saw_mouse) c |= kCapMouse;
        if (saw_touch) c |= kCapTouch;
        return c;
    }

    void handle_key(SDL_Scancode sc, bool down) {
        saw_key = true;
        int bit = 0;
        switch (sc) {
            case SDL_SCANCODE_LEFT:   case SDL_SCANCODE_A: bit = kBtnLeft;   break;
            case SDL_SCANCODE_RIGHT:  case SDL_SCANCODE_D: bit = kBtnRight;  break;
            case SDL_SCANCODE_UP:     case SDL_SCANCODE_W: bit = kBtnUp;     break;
            case SDL_SCANCODE_DOWN:   case SDL_SCANCODE_S: bit = kBtnDown;   break;
            case SDL_SCANCODE_Z:      case SDL_SCANCODE_J:
            case SDL_SCANCODE_SPACE:                       bit = kBtnA;      break;
            case SDL_SCANCODE_X:      case SDL_SCANCODE_K: bit = kBtnB;      break;
            case SDL_SCANCODE_RETURN:                      bit = kBtnStart;  break;
            case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: bit = kBtnSelect; break;
            case SDL_SCANCODE_C: case SDL_SCANCODE_U: bit = kPadX; break;   // (U I lie above J K: W A S D and these are two whole hands, like the arrows and Z X C V)
            case SDL_SCANCODE_V: case SDL_SCANCODE_I: bit = kPadY; break;
            case SDL_SCANCODE_Q: bit = kPadL1; break;
            case SDL_SCANCODE_E: bit = kPadR1; break;
            case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_G: bit = kPadL3; break;   // sprint (the left stick's click)
            case SDL_SCANCODE_H: bit = kPadR3; break;                           // centre the view (the right stick's click)
            case SDL_SCANCODE_R: bit = kPadL2; break;
            case SDL_SCANCODE_F: bit = kPadR2; break;
            default: break;
        }
        if (bit) {
            if (down) key_bits |= bit;
            else key_bits &= ~bit;
        }
        switch (sc) {
            case SDL_SCANCODE_A:     k_lx_neg = down; break;
            case SDL_SCANCODE_D:     k_lx_pos = down; break;
            case SDL_SCANCODE_W:     k_ly_neg = down; break;
            case SDL_SCANCODE_S:     k_ly_pos = down; break;
            case SDL_SCANCODE_LEFT:  k_rx_neg = down; break;
            case SDL_SCANCODE_RIGHT: k_rx_pos = down; break;
            case SDL_SCANCODE_UP:    k_ry_neg = down; break;
            case SDL_SCANCODE_DOWN:  k_ry_pos = down; break;
            default: break;
        }
    }

    ControllerSnap read_controller() const {
        ControllerSnap c;
        for (int i = 0; i < kGcButtons; ++i) c.button[i] = SDL_GameControllerGetButton(controller, SDL_GameControllerButton(i)) != 0;
        for (int i = 0; i < kGcAxes; ++i) c.axis[i] = SDL_GameControllerGetAxis(controller, SDL_GameControllerAxis(i));
        return c;
    }
    RawSnap read_raw() const {
        RawSnap r;
        const char* nm = SDL_JoystickName(joystick);
        r.name = nm ? nm : "";
        r.nbuttons = std::min(SDL_JoystickNumButtons(joystick), 32);
        r.naxes = std::min(SDL_JoystickNumAxes(joystick), 8);
        for (int i = 0; i < r.nbuttons; ++i) r.button[i] = SDL_JoystickGetButton(joystick, i) != 0;
        for (int i = 0; i < r.naxes; ++i) r.axis[i] = SDL_JoystickGetAxis(joystick, i);
        r.hat0 = SDL_JoystickNumHats(joystick) > 0 ? SDL_JoystickGetHat(joystick, 0) : 0;
        return r;
    }

    // The attached pad only (controller or raw joystick); no keyboard. Once a tick: the stick's directions remember the tick before.
    int stick_held = 0;
    PadFrame poll_pad() {
        if (controller) {
            PadFrame f = map_controller(read_controller(), deadzone, stick_held);
            stick_held = f.fold;
            // the ANS13's firmware line maps no stick clicks, so SDL's controller view never shows them: read the raw buttons
            SDL_Joystick* j = SDL_GameControllerGetJoystick(controller);
            if (j && name_is_ans13(SDL_JoystickName(j))) {
                const int nb = SDL_JoystickNumButtons(j);
                if (g_ans13_l3 < nb && SDL_JoystickGetButton(j, g_ans13_l3)) f.bits |= kPadL3;
                if (g_ans13_r3 < nb && SDL_JoystickGetButton(j, g_ans13_r3)) f.bits |= kPadR3;
            }
            return f;
        }
        PadFrame f;
        if (joystick) f = map_raw(read_raw(), deadzone, stick_held);
        stick_held = f.fold;
        return f;
    }
    // The keyboard's contribution: bits 0..19 and the two key sticks.
    PadFrame poll_keys() const {
        PadFrame f;
        f.bits = key_bits;
        f.axes[0] = (k_lx_pos ? 127 : 0) - (k_lx_neg ? 127 : 0);
        f.axes[1] = (k_ly_pos ? 127 : 0) - (k_ly_neg ? 127 : 0);
        f.axes[2] = (k_rx_pos ? 127 : 0) - (k_rx_neg ? 127 : 0);
        f.axes[3] = (k_ry_pos ? 127 : 0) - (k_ry_neg ? 127 : 0);
        return f;
    }
    // EMBER_POCKET_PAD_LOG: once a second, the raw axes' last value and the min/max over that second.
    void log_buttons() {   // EMBER_POCKET_PAD_LOG: every raw joystick button that changes (to find the ANS13's stick clicks)
        SDL_Joystick* j = controller ? SDL_GameControllerGetJoystick(controller) : joystick;
        if (!j) return;
        const int nb = std::min(SDL_JoystickNumButtons(j), 32);
        for (int i = 0; i < nb; ++i) {
            const bool d = SDL_JoystickGetButton(j, i) != 0;
            if (d != log_btn[i]) { std::printf("PADBTN b%d %s\n", i, d ? "down" : "up"); std::fflush(stdout); log_btn[i] = d; }
        }
    }
    bool log_btn[32] = {};
    void log_tick() {
        if (!pad_log || (!controller && !joystick)) return;
        log_buttons();
        int16_t cur[8] = {};
        int n = 0;
        if (controller) { n = 6; for (int i = 0; i < 6; ++i) cur[i] = SDL_GameControllerGetAxis(controller, SDL_GameControllerAxis(i)); }
        else { n = std::min(SDL_JoystickNumAxes(joystick), 8); for (int i = 0; i < n; ++i) cur[i] = SDL_JoystickGetAxis(joystick, i); }
        for (int i = 0; i < n; ++i) {
            if (log_fresh) log_min[i] = log_max[i] = cur[i];
            log_min[i] = std::min(log_min[i], cur[i]);
            log_max[i] = std::max(log_max[i], cur[i]);
        }
        log_fresh = false;
        if (++log_ticks >= 60) {
            std::printf("PADRAW");
            for (int i = 0; i < n; ++i) std::printf(" a%d=%d", i, int(cur[i]));
            std::printf(" min=[");
            for (int i = 0; i < n; ++i) std::printf(i ? ",%d" : "%d", int(log_min[i]));
            std::printf("] max=[");
            for (int i = 0; i < n; ++i) std::printf(i ? ",%d" : "%d", int(log_max[i]));
            std::printf("]\n");
            std::fflush(stdout);
            log_ticks = 0;
            log_fresh = true;
        }
    }
    bool poll_guide() const {
        if (controller && SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_GUIDE)) {
            return true;
        }
        return false;
    }
};

// What the ScreenModel draws into: DisplayGl when there is a GL context, nothing on the flat presenter. `drew` records that the
// model drew since the loop last cleared it (its own draw(), or an invalidate from a look, palette, size or ladder change).
class ModelSink : public ember::display::Sink {
public:
    ember::display::DisplayGl* dg = nullptr;
    bool drew = false;
    void set_palette(const uint8_t pal64[64], const uint8_t glow32[32], bool rebuild) override { if (dg) dg->set_palette(pal64, glow32, rebuild); }
    void set_look(const ember::display::PresetDef& p, int floor, const uint8_t* lut) override { if (dg) dg->set_look(p, floor, lut); }
    void draw(const ember::display::DrawState& st, const uint8_t* fb, const uint8_t* plane) override {
        if (dg) dg->draw(st, fb, plane);
        drew = true;
    }
};

// The picture's scale and the sampling of the screen rect: an exact 160k x 144k rect is drawn at k (nearest); any other rect
// (--fit, or a bare layout that does not fill) gets a composite at the largest whole scale that fits, presented LINEAR.
struct ScreenFit { int s; bool nearest; };
static ScreenFit fit_screen(const ember::shell::ShellLayout& L) {
    const int w = L.screen.w, h = L.screen.h;
    if (w >= 160 && w % 160 == 0 && h == (w / 160) * 144) return {w / 160, true};
    return {std::max(1, std::min(w / 160, h / 144)), false};
}

int run_sdl(const Options& opt, CartSource& current, ember::linux_market::MarketHost& market, bool& watchdog_armed) {
    std::map<int, ember::console::ScriptFrame> script;
    if (!parse_input_spec(opt.input_spec, script)) {
        std::fprintf(stderr, "error: invalid --input specification '%s'\n", opt.input_spec.c_str());
        return 2;
    }

    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    Uint32 init_flags = SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK;
    if (!opt.no_audio && !pick_audio_direct()) init_flags |= SDL_INIT_AUDIO;      // (else AudioSynth::init starts it, if it is needed after all)
    ember::pocket::AudioSynth::AudioWarm audio_warm;   // (declared before the display gate: the thread works while the menu lets go of the screen)
    if (!opt.no_audio) audio_warm.start();
    if (!opt.display_gate.empty()) {
        // Started before the menu let go of the display: the cart loads on its thread meanwhile; the display opens when the launcher says so.
        ember::lt_event("display_gate_begin");
        const char* how = "";
        const int ms = ember::pocket::wait_display_gate(opt.display_gate, opt.display_gate_ms, &how);
        ember::lt_event("display_gate_end");
        if (!opt.quiet) std::printf("DISPLAY gate=%s waited_ms=%d\n", how, ms);
    }
    ember::lt_event("sdl_init_begin");
    if (SDL_Init(init_flags & SDL_INIT_VIDEO) != 0) {
        std::fprintf(stderr, "error: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    ember::lt_event("sdl_video_done");
    if (SDL_InitSubSystem(init_flags & (SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK)) != 0) {
        std::fprintf(stderr, "error: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    ember::lt_event("sdl_pads_done");
    if ((init_flags & SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        std::fprintf(stderr, "error: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    ember::lt_event("sdl_init_done");
    install_signal_handlers();

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");

    // Full without an explicit size: the largest of 4x/3x/2x whose shell fits the usable desktop, else 2x.
    ember::shell::ShellKind shell_now = active_shell_for_cart(opt, current);
    int full_k = 2;
    {
        SDL_Rect usable{};
        if (SDL_GetDisplayUsableBounds(0, &usable) == 0) {
            for (int k : {4, 3, 2}) {
                const ember::shell::WindowSize ws = ember::shell::full_window_for_scale(k, shell_now);
                if (ws.w <= usable.w && ws.h <= usable.h) { full_k = k; break; }
            }
        }
    }
    Options init_opt = opt;
    init_opt.console_shell = shell_now;
    const ember::shell::WindowSize init_size = initial_window_size(init_opt, full_k);
    const int init_w = init_size.w;
    const int init_h = init_size.h;
    Uint32 win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
    if (opt.fullscreen) win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

    // ---- Presenter: an OpenGL ES 2.0 context running the display shaders, or today's flat SDL_Renderer ----
    GlPresenter glp;
    bool use_gl = false;
    bool gl_failed = false;
    SDL_Window* win = nullptr;
    // --display off (or the variable) means the flat presenter. A look of `off` that the player chose on the settings screen does not: the window
    // still gets its GL context and shows the flat look through it, so the row can go on to crisp, soft and glow without a restart.
    if (opt.look != ember::display::kLookOff || opt.look_stored) {
        std::string stage, reason;
        {   // saved GPU programs: the display's own six and the shader pipeline's two are loaded from them before the window's first picture (EMBER_SHADER_CACHE=off: none)
            const char* sc0 = std::getenv("EMBER_SHADER_CACHE");
            const std::string cache_root = !opt.cache_dir.empty() ? opt.cache_dir
                : (!opt.saves_dir.empty() ? std::filesystem::path(opt.saves_dir).parent_path().string() : std::string());
            if (!(sc0 && std::string(sc0) == "off") && !cache_root.empty()) {
                const std::string dir = (std::filesystem::path(cache_root) / "shader_programs").string();
                glp.set_program_dir(dir);   // (no build date in the key: an update that changes no text keeps the saved files)
            }
        }
        glp.set_device(device_number());
        { const std::string b = program_build(); glp.set_build(b.empty() ? 0 : ember::display::fnv1a32(reinterpret_cast<const uint8_t*>(b.data()), b.size())); }
        {   // The settings screen's word. A new trial is asked for once: the file says `try` again before it begins, so that the start after one that hung reads what that one left.
            bool anew = opt.glow == "again" && !std::getenv("EMBER_HALO_MOST");
            if (anew) {
                ember::pocket::SettingsFile f;
                const std::string path = ember::pocket::settings_path(opt.saves_dir);
                ember::pocket::load_settings(path, &f);
                ember::pocket::StoredSettings st;
                const char* word = std::getenv("EMBER_HALO");
                st.glow = word && std::strcmp(word, "try") == 0 ? "old" : "try";   // (where ember.conf has the trial on, it is off again when the line goes)
                anew = ember::pocket::save_settings(path, st, f);
            }
            glp.set_trial(opt.glow == "try" || opt.glow == "again", anew);
        }
        glp.set_before_restart(&ember::pocket::forget_marker);   // (the driver hangs, not the cart's code)
        ember::pocket::set_crash_note(&ember::display::WayKeeper::crashed);
        use_gl = glp.open("Ember Pocket", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, init_w, init_h, win_flags, stage, reason);
        if (use_gl) {
            int dw = 0, dh = 0;
            SDL_GL_GetDrawableSize(glp.win, &dw, &dh);
            if (dw <= 0 || dh <= 0) { dw = init_w; dh = init_h; }
            const ScreenFit f0 = fit_screen(ember::shell::layout_shell(opt.border, dw, dh, opt.fit_scale, opt.status, shell_now));
            ember::lt_event("gl_window_open");
            if (ember::lt_on()) std::fprintf(stderr, "LTCACHE display loaded=%d built=%d stored=%d refused=%d load_ms=%.1f build_ms=%.1f; shader init loaded=%d built=%d\n", glp.dg.cache_stats().loaded, glp.dg.cache_stats().built, glp.dg.cache_stats().stored, glp.dg.cache_stats().refused, glp.dg.cache_stats().load_ms, glp.dg.cache_stats().build_ms, glp.sg.cache_stats().loaded, glp.sg.cache_stats().built);
            use_gl = glp.finish(f0.s, f0.nearest, stage, reason);
            ember::lt_event("gl_finish_done");
            if (!use_gl) glp.close();
        }
        if (opt.wait_load && !opt.wait_load()) {   // the first cart did not load (the error is printed): nothing of the window is wanted
            if (use_gl) glp.close();
            SDL_Quit();
            return 2;
        }
        ember::lt_event("load_joined");
        if (use_gl) {
            win = glp.win;
            // vox_see (plan_GPU_SHADERS, RAYS.md): the walk in a pass of its own where the context can draw it (RG32UI), else inside the shader. Before any cart loads.
            if (glp.sg.ready() && std::getenv("EMBER_SEE_CLEAR") && std::string(std::getenv("EMBER_SEE_CLEAR")) == "0") glp.sg.set_see_clear(false);   // (measuring)
            if (glp.sg.ready() && std::getenv("EMBER_SEE_SKIP") && std::string(std::getenv("EMBER_SEE_SKIP")) == "0") glp.sg.set_see_skip(false);   // (measuring: the walk pass drawn in every picture)
            if (glp.sg.ready() && (!glp.sg.see_ok() || std::getenv("EMBER_NO_SEE_PASS"))) {   // no RG32UI target: vox_see walks inside the shader; the first cart was loaded with the default, so it loads again
                ec_shader_see(0);
                if (ec_shader_count() > 0) load_cart_into_core(current, opt.saves_dir, true, &market);
            }
            { const char* fn = std::getenv("EMBER_FAR_NEAR"); if (fn && fn[0]) ec_far_set(0, std::atoi(fn)); }   // the near view of a world with a far map, in blocks (measuring)
            // The coarse start of vox_see's walk: by default the chip's own pass of 20 x 18 pixels (one table, never two). EMBER_VOX_AIM=0 turns it off, =1 asks for the processor's table instead
            // (the web page's way) and leaves the chip's pass out.
            { const char* aim = std::getenv("EMBER_VOX_AIM"); ec_vox_aim(aim && aim[0] == '1' ? 1 : 0);
              if (!(aim && (aim[0] == '0' || aim[0] == '1'))) glp.sg.set_chip_aim(&ec_aim_glsl, &ec_see_glsl_aimed); else glp.sg.set_chip_aim(nullptr, nullptr); }
            // Saved programs (plan_GPU_SHADERS 10.2): beside the saves, named by a key; EMBER_SHADER_CACHE=off turns them off.
            const char* sc = std::getenv("EMBER_SHADER_CACHE");
            const std::string cache_root = !opt.cache_dir.empty() ? opt.cache_dir
                : (!opt.saves_dir.empty() ? std::filesystem::path(opt.saves_dir).parent_path().string() : std::string());
            if (glp.sg.ready() && !(sc && std::string(sc) == "off") && !cache_root.empty())
                glp.sg.set_program_cache((std::filesystem::path(cache_root) / "shader_programs").string());
        } else {
            gl_failed = true;
            std::fprintf(stderr, "warning: display: OpenGL ES 2.0 unavailable (%s: %s); drawing the flat screen\n",
                         stage.c_str(), reason.c_str());
        }
    }
    if (!win) {
        win = SDL_CreateWindow("Ember Pocket", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, init_w, init_h, win_flags);
        if (!win) {
            std::fprintf(stderr, "error: SDL_CreateWindow failed: %s\n", SDL_GetError());
            SDL_Quit();
            return 1;
        }
    }
    bool is_fullscreen = opt.fullscreen;

    SDL_Renderer* ren = nullptr;
    SDL_Texture* tex = nullptr;
    if (opt.wait_load && !opt.wait_load()) {   // (the look-off path, which has no GL block above)
        if (use_gl) glp.close();
        else if (win) SDL_DestroyWindow(win);
        SDL_Quit();
        return 2;
    }
    const int fb_w = ec_width();
    const int fb_h = ec_height();
    if (!use_gl) {
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        if (!ren) {
            ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
        }
        if (!ren) {
            std::fprintf(stderr, "error: SDL_CreateRenderer failed: %s\n", SDL_GetError());
            SDL_DestroyWindow(win);
            SDL_Quit();
            return 1;
        }
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, fb_w, fb_h);
        if (!tex) {
            std::fprintf(stderr, "error: SDL_CreateTexture failed: %s\n", SDL_GetError());
            SDL_DestroyRenderer(ren);
            SDL_DestroyWindow(win);
            SDL_Quit();
            return 1;
        }
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
    }
    // The window's drawable size in pixels: the GL drawable, or the renderer's output.
    auto output_size = [&](int& w, int& h) {
        if (use_gl) SDL_GL_GetDrawableSize(win, &w, &h);
        else SDL_GetRendererOutputSize(ren, &w, &h);
    };

    // The screen model (render.js create()): looks, the Calm slew and flash gain, and the quality ladder (GL only).
    ModelSink msink;
    msink.dg = use_gl ? &glp.dg : nullptr;
    ember::display::ScreenModel model(msink);
    model.set_screen(opt.look);
    // EMBER_DISPLAY_LEVEL=0|1|2: hold the display quality ladder at that level (for deterministic tests of level 1 or 2).
    int held_display_level = -1;
    if (const char* e = std::getenv("EMBER_DISPLAY_LEVEL"); e && *e) {
        if (std::strcmp(e, "0") == 0 || std::strcmp(e, "1") == 0 || std::strcmp(e, "2") == 0) {
            held_display_level = e[0] - '0';
            model.hold_ladder_level(held_display_level);
        } else {
            std::fprintf(stderr, "warning: ignoring EMBER_DISPLAY_LEVEL='%s' (expected 0, 1, or 2)\n", e);
        }
    }
    // The choices of the settings screen, live: what the window shows now (they start as the command line, the environment or the file said).
    ember::shell::Border border_now = opt.border;
    bool calm_now = opt.calm;
    int look_now = opt.look;
    int volume_now = opt.volume;
    bool speed_now = opt.show_speed;
    // The speed counter: the pictures of the game per wall second, as a small number in the top left corner of the game's own picture (a game
    // drawn by GPU shaders is not stamped: its picture does not pass through here; SPEED lines on stdout say the number there).
    std::array<uint8_t, size_t(kMsgW) * size_t(kMsgH)> speed_fb{};
    std::string speed_text = "-- FPS";
    int speed_pics = 0;
    uint64_t speed_t0 = SDL_GetPerformanceCounter();
    model.set_calm(calm_now);
    // The cart's own 16 colours and their glow (ec_palette_rgba / ec_palette_glow), read each frame just before the model's
    // draw(). The model only marks the frame; the draw that follows shows it (no second draw). A new build, a Reset or a frame
    // counter that went back is a cold start (launch, return to the launcher): the colours snap instead of fading with Calm.
    // The program's own message screens (pocket_message.hpp): while one is up it is the picture, with its own 16 colours at full
    // backlight and no light plane; the game's picture and palette are not read.
    MessageScreen mscreen;
    const bool messages_on = opt.messages && (!opt.explicit_ticks || opt.messages_explicit);
    const bool focus_pause = [&]() {   // EMBER_POCKET_FOCUS_PAUSE=on|off; else decided by the video driver's name (pocket_settings.hpp); EMBER_POCKET_FOCUS_DRIVER names one for tests
        const char* e = std::getenv("EMBER_POCKET_FOCUS_PAUSE");
        if (e && std::strcmp(e, "on") == 0) return true;
        if (e && std::strcmp(e, "off") == 0) return false;
        const char* d = std::getenv("EMBER_POCKET_FOCUS_DRIVER");
        return ember::pocket::focus_pause_applies(d && *d ? d : SDL_GetCurrentVideoDriver());
    }();
    // post_message(m, cb): ask for a message screen from anywhere (the shader code above, which is declared before the screens' own
    // lambdas, included). The next tick of the main loop shows it and later calls cb(id); with the screens off, cb(kMsgNone) at once.
    struct PendingMessage { bool set = false; Message m; std::function<void(int)> cb; } pending_msg;
    auto post_message = [&](const Message& m, std::function<void(int)> cb) {
        if (!messages_on) { if (cb) cb(kMsgNone); return; }
        pending_msg.set = true; pending_msg.m = m; pending_msg.cb = std::move(cb);
    };
    (void)post_message;
    int pal_build = -1, pal_reset = -1, pal_frame = 0;
    auto sync_palette = [&](bool force_snap = false) {
        if (mscreen.active()) { model.sync_palette(mscreen.palette(), MessageScreen::glow(), true); return; }
        const uint8_t* p = ec_palette_rgba();
        if (!p) return;
        const int bid = ec_stat(10), rn = ec_stat(9), fr = ec_stat(0);
        const bool snap = force_snap || bid != pal_build || rn != pal_reset || fr < pal_frame;
        pal_build = bid; pal_reset = rn; pal_frame = fr;
        model.sync_palette(p, ec_palette_glow(), snap);
    };
    sync_palette();
    // The picture the display shows: a message screen's, or the game's.
    auto cur_fb = [&]() -> const uint8_t* {
        if (mscreen.active()) return mscreen.indices();
        const uint8_t* f = ec_framebuffer();
        if (!speed_now || !f) return f;
        std::memcpy(speed_fb.data(), f, speed_fb.size());
        const uint8_t* pal = ec_palette_rgba();
        int hi = 0, lo = 0;
        long bh = -1, bl = 1L << 30;
        for (int i = 0; pal && i < 16; ++i) {
            const long l = 3L * pal[i * 4] + 6L * pal[i * 4 + 1] + pal[i * 4 + 2];
            if (l > bh) { bh = l; hi = i; }
            if (l < bl) { bl = l; lo = i; }
        }
        ember::pocket::stamp_text(speed_fb.data(), 1, 1, speed_text, hi, lo);
        return speed_fb.data();
    };
    auto cur_level = [&](const uint8_t* d) { return mscreen.active() ? 100 : (d ? int(d[1]) : 100); };
    auto cur_plane = [&](const uint8_t* d) -> const uint8_t* { return (!mscreen.active() && d && d[2]) ? ec_light_plane() : nullptr; };
    if (use_gl && !opt.quiet) {
        const auto& gi = glp.dg.info();
        auto tok = [](std::string v) { for (char& c : v) if (c == ' ') c = '_'; return v; };
        std::printf("DISPLAY gles2 renderer=%s version=%s rgb=%d%d%d highp=%d vsync=%d bloom=%d max_tex=%d\n", tok(gi.renderer).c_str(),
                    tok(gi.version).c_str(), glp.rgb[0], glp.rgb[1], glp.rgb[2], gi.highp ? 1 : 0, glp.vsync ? 1 : 0,
                    gi.bloom_ok ? 1 : 0, gi.max_tex);
        std::printf("DISPLAY halo=%s%s%s%s\n", glp.dg.way() == ember::display::Way::Dispatch ? "dispatch" : glp.dg.halo_cpu() ? "processor" : glp.dg.way() == ember::display::Way::Seven ? "seven passes" : "passes",
                    glp.dg.way_why().empty() ? "" : " (", glp.dg.way_why().c_str(), glp.dg.way_why().empty() ? "" : ")");
        std::fflush(stdout);
    }

    ember::lt_event("model_ready");
    // (The lane filters are machine code made at build time: an instance of each is made on a thread of its own early on, AudioWarm.)
    AudioSynth synth;
    synth.warm = &audio_warm;
    if (!opt.no_audio) {
        if (synth.init(opt.quiet)) {
            if (!opt.quiet) {
                // rate= is the scheduler's (what the synth renders at), have= what SDL reports, hw= the ALSA hardware
                // stream's own rate (0 = not known): all three equal means nothing resamples. buffer= is the callback size.
                std::printf("AUDIO driver=%s rate=%d requested=%d have=%d hw=%d source=%s buffer=%d format=%s out=%s\n", synth.direct ? "alsa" : SDL_GetCurrentAudioDriver(),
                            synth.scheduler_rate(), synth.requested, synth.have.freq, synth.hw_rate, synth.rate_source,
                            int(synth.have.samples), synth.s32 ? "s32x2" : "f32", synth.direct ? "direct" : "sdl");
                std::fflush(stdout);
                if (synth.hw_rate != 0 && synth.hw_rate != synth.scheduler_rate()) {
                    if (synth.hw_own) {   // the game's own stream (a forced EMBER_POCKET_AUDIO_RATE, or a hardware rate outside the synth's range)
                        std::fprintf(stderr,
                                     "warning: the ALSA hardware stream runs at %d Hz but the synth renders at %d Hz: "
                                     "ALSA's plug layer resamples. Set EMBER_POCKET_AUDIO_RATE=%d or auto.\n",
                                     synth.hw_rate, synth.scheduler_rate(), synth.hw_rate);
                    } else {
                        std::fprintf(stderr,
                                     "warning: a hardware stream runs at %d Hz (it may be another program's) and the synth renders at %d Hz: "
                                     "if it is this game's, ALSA's plug layer resamples. Set EMBER_POCKET_AUDIO_RATE=%d to match.\n",
                                     synth.hw_rate, synth.scheduler_rate(), synth.hw_rate);
                    }
                }
            }
        } else if (!opt.quiet) {
            std::fprintf(stderr, "warning: SDL audio unavailable (%s); continuing muted\n", SDL_GetError());
        }
    }

    if (synth.sched) synth.sched->user_gain.store(ember::pocket::volume_gain(volume_now), std::memory_order_relaxed);
    if (!opt.quiet) {   // what the window starts with, after the command line, the environment and the file (tests read it)
        std::printf("SETTINGS volume=%d look=%s border=%s calm=%d speed=%d\n", volume_now, ember::display::look_name(look_now),
                    border_now == ember::shell::Border::Handheld ? "handheld" : "full", calm_now ? 1 : 0, speed_now ? 1 : 0);
        std::fflush(stdout);
    }
    ember::lt_event("audio_done");
    InputState input;
    input.init_from_env();
    input.quiet = opt.quiet;
    input.open_first_pad();

    std::vector<uint32_t> rgba(size_t(fb_w) * size_t(fb_h));

    // ---- Border: a window-sized streaming texture (re-rasterised on relayout, controls band only on a pressed change) ----
    namespace sh = ember::shell;
    sh::ShellLayout lay;
    int lay_w = -1, lay_h = -1;
    std::vector<uint32_t> border_buf;
    SDL_Texture* tex_border = nullptr;
    sh::State border_state;
    int last_buttons = 0;
    bool warned_border_tex = false;
    sh::PointerSet ps;  // mouse (id -1) and fingers; acts in full mode only
    bool hints_on = (SDL_GetNumTouchDevices() == 0);
    border_state.hints_on = hints_on;
    struct LifeEvent { int tick; Uint32 type; int win = 0; };   // win: the SDL_WINDOWEVENT_* of a focus event, the scancode of a key
    std::vector<LifeEvent> life_events;   // --lifecycle-script "t:bg|fg|term;..."
    {
        const std::string& ls = opt.lifecycle_script;
        size_t i = 0;
        while (i < ls.size()) {
            size_t e = ls.find(';', i);
            if (e == std::string::npos) e = ls.size();
            const std::string item = ls.substr(i, e - i);
            i = e + 1;
            const size_t c = item.find(':');
            if (c == std::string::npos) continue;
            const std::string w = item.substr(c + 1);
            const int at = std::atoi(item.substr(0, c).c_str());
            if (w == "f2" || w == "f3") {   // tests: the settings key and the look key, as a key press
                life_events.push_back({at, Uint32(SDL_KEYDOWN), w == "f2" ? int(SDL_SCANCODE_F2) : int(SDL_SCANCODE_F3)});
                continue;
            }
            if (w == "blur" || w == "focus") {   // the window loses / gets the focus (tests: with older SDLs the dummy and offscreen drivers never send it)
                life_events.push_back({at, Uint32(SDL_WINDOWEVENT), w == "blur" ? int(SDL_WINDOWEVENT_FOCUS_LOST) : int(SDL_WINDOWEVENT_FOCUS_GAINED)});
                continue;
            }
            life_events.push_back({at, w == "bg" ? Uint32(SDL_APP_WILLENTERBACKGROUND) : w == "fg" ? Uint32(SDL_APP_DIDENTERFOREGROUND) : Uint32(SDL_APP_TERMINATING)});
        }
    }
    size_t next_life_event = 0;
    std::vector<PointerEvent> pointer_events;
    if (!parse_pointer_script(opt.pointer_script, pointer_events)) {
        std::fprintf(stderr, "error: invalid --pointer-script specification '%s'\n", opt.pointer_script.c_str());
        input.close_pad();
        synth.shutdown();
        if (use_gl) glp.close();
        else { SDL_DestroyTexture(tex); SDL_DestroyRenderer(ren); SDL_DestroyWindow(win); }
        SDL_Quit();
        return 2;
    }
    size_t next_pointer_event = 0;

    auto update_cursor = [&]() {
        SDL_ShowCursor((is_fullscreen && lay.mode != sh::Mode::Full) ? SDL_DISABLE : SDL_ENABLE);
    };
    // The handheld status bar: a worker thread that reads the battery, Wi-Fi and clock and keeps the row drawn (pocket_status.hpp).
    std::unique_ptr<ember::pocket::StatusBar> status;
    const char* trace_env = std::getenv("EMBER_POCKET_STATUS_TRACE");   // tests: one STATUS line on stderr per row upload
    const bool status_trace = trace_env && std::strcmp(trace_env, "1") == 0;
    auto ensure_status = [&]() {   // also when the settings screen changes the border to handheld
        if (status || !opt.status || border_now != sh::Border::Handheld) return;
        status.reset(new ember::pocket::StatusBar(ember::pocket::status_root_from_env(), market.enabled(), calm_now));
        if (market.enabled()) status->set_busy_source([&market]() { return market.busy(); });   // else the worker never needs to look at the Market
        status->set_title(ember::pocket::cart_display_title(current));
        if (!opt.dump_window_ppm.empty()) status->freeze_busy();
        status->start();
    };
    ensure_status();
    bool border_changed = false;   // the border pixels changed since the loop last presented (GL)
    bool relaid = false;           // a relayout happened since the loop last presented (GL)
    auto has_border = [&]() { return use_gl ? glp.dg.has_border() : tex_border != nullptr; };
    auto warn_border = [&](const char* why) {
        if (!warned_border_tex && !opt.quiet) {
            std::fprintf(stderr, "warning: border texture unavailable (%s); drawing the bare screen\n", why);
        }
        warned_border_tex = true;
    };
    auto relayout = [&](int w, int h) {
        lay_w = w; lay_h = h;
        ps.clear();
        relaid = true;
        if (tex_border) { SDL_DestroyTexture(tex_border); tex_border = nullptr; }
        if (use_gl) glp.dg.clear_border();
        lay = sh::layout_shell(border_now, w, h, opt.fit_scale, opt.status, shell_now);
        if (lay.mode != sh::Mode::Bare) {
            bool got = false;
            if (use_gl) {
                // Rasterise first (the CPU border), then one RGBA texture of window size.
                border_buf.assign(size_t(w) * size_t(h), 0u);
                sh::Canvas cv = sh::make_canvas(border_buf.data(), w, h);
                border_state.pressed_bits = last_buttons;
                border_state.hints_on = hints_on;
                border_state.menu_down = ps.menu_held();
                ps.stick_axes_out(border_state.axes);
                sh::draw_border(lay, sh::spec::kPaletteDark, border_state, cv);
                if (status) { status->configure(lay, sh::spec::kPaletteDark, w, h); status->render_into(cv); }
                got = glp.dg.set_border(border_buf.data(), w, h);
                if (!got) warn_border("window larger than the GL texture limit or the upload failed");
            } else {
                tex_border = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, w, h);
                if (tex_border) SDL_SetTextureBlendMode(tex_border, SDL_BLENDMODE_NONE);
                if (!tex_border) {
                    warn_border(SDL_GetError());
                } else {
                    got = true;
                    border_buf.assign(size_t(w) * size_t(h), 0u);
                    sh::Canvas cv = sh::make_canvas(border_buf.data(), w, h);
                    border_state.pressed_bits = last_buttons;
                    border_state.hints_on = hints_on;
                    border_state.menu_down = ps.menu_held();
                    ps.stick_axes_out(border_state.axes);
                    sh::draw_border(lay, sh::spec::kPaletteDark, border_state, cv);
                    if (status) { status->configure(lay, sh::spec::kPaletteDark, w, h); status->render_into(cv); }
                    SDL_UpdateTexture(tex_border, nullptr, border_buf.data(), w * int(sizeof(uint32_t)));
                }
            }
            if (!got) lay = sh::layout_bare(border_now, w, h, opt.fit_scale, shell_now);  // Bare (same viewport as without a border) until the next relayout
        }
        if (status && !lay.bar) status->configure(lay, sh::spec::kPaletteDark, w, h);   // no bar in this layout: the worker idles
        if (use_gl) {
            const ScreenFit f = fit_screen(lay);
            model.resize(f.s, lay.screen.w, lay.screen.h);
        }
        update_cursor();
    };
    auto render_frame = [&](bool present) {
        SDL_SetRenderDrawColor(ren, 11, 14, 20, 255);
        SDL_RenderClear(ren);
        if (tex_border && lay.mode != sh::Mode::Bare) SDL_RenderCopy(ren, tex_border, nullptr, nullptr);
        SDL_Rect dst{lay.screen.x, lay.screen.y, lay.screen.w, lay.screen.h};
        SDL_RenderCopy(ren, tex, nullptr, &dst);
        if (present) SDL_RenderPresent(ren);
    };
    // GL: the border strips and the picture into the window; swap only when asked (the dump reads the back buffer).
    // Tick while the GPU draws (plan_ARM_SPEED round two, item 1). A game that cannot hold 60 frames a second spends its frame as tick + draw + the wait
    // for the GPU in the swap, one after the other. With this on, the GPU is told to begin (DisplayGl::begin_now; a plain flush leaves the window's pass for the swap), the next tick runs on this
    // same thread while it works, and the swap comes after it. EMBER_OVERLAP=0 never, =1 always, unset: from the second second in a row in which the game
    // showed under 98.8 percent of the panel's own rate (pocket_overlap.hpp; it goes off again after ten good seconds with room to spare, at most twice a minute). The price: the buttons are read one tick earlier relative to what the picture shows.
    ember::pocket::OverlapSwitch overlap(ember::pocket::OverlapSwitch::mode_from(std::getenv("EMBER_OVERLAP")));
    bool overlap_pending = false;   // a frame is drawn and flushed, not swapped yet
    const double pc_hz = SDL_GetPerformanceFrequency() > 0 ? double(SDL_GetPerformanceFrequency()) : 1000000.0;
    double turn_wait_s = 0.0;       // the time of this turn spent waiting (the buffer swap, the sleep for the next tick): what is left of the turn is its work
    double turn_top_s = 0.0;        // when this turn began
    uint64_t begun_at = 0;          // when the chip was told to begin (overlap)
    double turn_chip_s = 0.0;       // the chip's rest behind the draw calls that this turn hid beside the tick (OverlapSwitch::chip_rest_s): without the overlap the turn would be longer by it
    bool panel_logged = false;      // the panel's rate is printed once, when a quiet stretch of swaps has measured it
    { SDL_DisplayMode dm; if (win && SDL_GetWindowDisplayMode(win, &dm) == 0 && dm.refresh_rate > 0) overlap.set_named_hz(double(dm.refresh_rate)); }   // the rate the system names; the swaps measure the real one
    void (*gl_flush)() = nullptr;
    // EMBER_GL_COUNTS=1: what a picture costs in GL work (draws, framebuffer switches, texture uploads and their bytes). The median of the first pictures after a tick with shader
    // calls, from the third on, is printed once at the end as a GLCOUNT line (a median: a picture that sends the world's rows once must not decide it). The count
    // is of calls, not of time: console/linux/test_gl_counts.sh keeps a list of it per game.
    const bool gl_counts_on = std::getenv("EMBER_GL_COUNTS") != nullptr;
    ember::display::gl::GlCounts gl_counts_before = ember::display::gl::g_counts;
    std::vector<long long> gl_counts_d[4];
    long long gl_counts_pictures = 0, gl_counts_renders = 0;
    static const int kNoTick = 0;
    const int* gl_counts_ticks = &kNoTick;   // (the tick count, set where it is made)
    int gl_counts_last_tick = -1;
    auto present_gl = [&](bool swap) {
        const ScreenFit f = fit_screen(lay);
        glp.dg.present(0, lay_w, lay_h, lay.screen.x, lay.screen.y, lay.screen.w, lay.screen.h, f.nearest);
        if (gl_counts_on) {
            const auto& n = ember::display::gl::g_counts;
            const long long rn = glp.sg.renders();
            const int tk = *gl_counts_ticks;
            // the first picture after a tick: it carries the tick's own work too (the walk pass, the grid fills, the arrays that changed); a picture drawn again for the same tick, or a plain one, is not counted
            const bool shaded = rn != gl_counts_renders && tk != gl_counts_last_tick;
            gl_counts_renders = rn; gl_counts_last_tick = tk;
            if (shaded && ++gl_counts_pictures >= 3) {
                gl_counts_d[0].push_back(n.draws - gl_counts_before.draws);
                gl_counts_d[1].push_back(n.switches - gl_counts_before.switches);
                gl_counts_d[2].push_back(n.uploads - gl_counts_before.uploads);
                gl_counts_d[3].push_back(n.bytes - gl_counts_before.bytes);
            }
            gl_counts_before = n;
        }
        if (swap && overlap.on()) {
            begun_at = SDL_GetPerformanceCounter();
            if (glp.dg.begin_now()) { overlap_pending = true; glp.sg.pace_leave(); return; }   // (a tick comes next: its time is not the chip's)
            if (!gl_flush) gl_flush = reinterpret_cast<void (*)()>(SDL_GL_GetProcAddress("glFlush"));   // (a context without sync objects)
            if (gl_flush) { gl_flush(); overlap_pending = true; glp.sg.pace_leave(); return; }
        }
        if (swap) {
            const uint64_t sw0 = SDL_GetPerformanceCounter();
            glp.swap();
            { static bool once = false; ember::lt_event_once("first_swap", once); }
            glp.sg.pace_leave();
            const uint64_t sw1 = SDL_GetPerformanceCounter();
            overlap.swapped(double(sw1) / pc_hz, double(sw1 - sw0) / pc_hz);
            turn_wait_s += double(sw1 - sw0) / pc_hz;
        }
    };
    // The cart's @shader functions on the GPU. Returns true when it drew the frame (the display then reads the shader textures),
    // false when the CPU picture is to be used: no shader on the screen, an ES 2.0 context, a program that did not compile.
    // Once a shader fails the core is told to draw it itself again (ec_shade_host(0)) for the rest of the run.
    bool shade_off = false, shade_active = false, shade_on_logged = false;
    std::string shade_pace_key;
    std::vector<int> shade_prog;           // shader k -> program number in glp.sg, -1 not yet, -2 failed
    std::vector<uint64_t> shade_hash;      // the hash of the shader k the number above belongs to (a new cart reuses 0, 1, ...)
    // The programs the chip had to build for the cart that runs (not those it has already). A picture in which one is built is not judged by the run time limit, and every build may write a
    // file, so a cart that had more than 64 built in one run is drawn by the processor for the rest of it (plan_GPU_SHADERS 10.1). A cart may have 32 shaders, each with a second text for an
    // endless world: none of them comes this far. EMBER_SHADER_BUILDS: another number (tests).
    int run_builds = 0;
    const int max_run_builds = [] { const char* e = std::getenv("EMBER_SHADER_BUILDS"); return e && *e ? std::atoi(e) : 64; }();
    auto cart_program = [&](int k, std::string& err) -> int {   // the program of the cart's shader k, built when the chip does not have it; -1 with the reason
        const uint64_t h = uint64_t(uint32_t(ec_shader_info(k, 2))) | (uint64_t(uint32_t(ec_shader_info(k, 3))) << 32);
        if (!glp.sg.has_program(h) && ++run_builds > max_run_builds) { err = "the chip was to build more than " + std::to_string(max_run_builds) + " programs in one run"; return -1; }
        std::vector<std::string> names, anames;   // its globals, and the arrays it reads
        std::vector<int> kinds;
        for (int a = 0; a < ec_shader_array_count(k); ++a) anames.push_back(ec_shader_array_name(k, a));
        const int nu = ec_shader_info(k, 0);
        for (int u = 0; u < nu; ++u) { names.push_back(ec_shader_uniform_name(k, u)); kinds.push_back(ec_shader_uniform_kind(k, u) == 0 ? 0 : 1); }
        return glp.sg.add_program(h, std::string(ec_shader_glsl(k), size_t(ec_shader_glsl_len(k))), names, kinds, err, anames);
    };
    std::vector<uint8_t> shade_idx(160 * 144), shade_lvl(160 * 144);
    // A lost graphics context (a GPU reset, a driver that dropped it; plan_GPU_SHADERS 10.12, step 3): a new context for the same window, the display, the
    // shader programs (they are made again from their files or text on the next frame), the grids, the picture before and the block world's copies sent again.
    // The core draws the shaders itself (ec_shade_host(0)) until the new context is up, and forgets what only the chip held, the way the web host does.
    // No context at all: the program ends with a message and the code 3 (nothing can be shown; the window has no other way to draw).
    bool gl_dead = false;
    std::string lost_cart;                 // the cart that ran when the context was lost, and how often that happened to it: the second time its shaders go to
    int lost_n = 0;
    int lost_total = 0;                    // losses in this run, whatever the cart: after the fourth every cart's shaders stay on the processor (a driver that keeps dropping its context)
    const int kMaxLosses = 4;                        // the processor (as the web host's pace does), so a cart whose shader makes the driver drop the context cannot do it over and over
    auto recover_gl = [&](const char* why) {
        if (!use_gl || gl_dead) return;
        if (lost_cart != current.id) { lost_cart = current.id; lost_n = 0; }
        ++lost_n; ++lost_total;
        if (!opt.quiet) { std::printf("DISPLAY context lost (%s): making a new one\n", why); std::fflush(stdout); }
        glp.sg.pace_stop();
        ec_shade_host(0);
        ec_shade_forget();
        ec_vox_gpu_reset();
        std::string stage, reason;
        bool up = false;
        for (int attempt = 0; attempt < 3 && !up; ++attempt) {
            up = glp.recover(stage, reason);
            if (!up) SDL_Delay(200);
        }
        if (!up) {
            std::fprintf(stderr, "error: the graphics context was lost and a new one could not be made (%s: %s)\n", stage.c_str(), reason.c_str());
            gl_dead = true;
            return;
        }
        if (glp.sg.ready()) {
            if (std::getenv("EMBER_SEE_CLEAR") && std::string(std::getenv("EMBER_SEE_CLEAR")) == "0") glp.sg.set_see_clear(false);
            if (std::getenv("EMBER_SEE_SKIP") && std::string(std::getenv("EMBER_SEE_SKIP")) == "0") glp.sg.set_see_skip(false);
            // (the saved programs of the display and of the shader pipeline: loaded again from their files by bring_up, which recover() runs)
        }
        std::fill(shade_prog.begin(), shade_prog.end(), -1);
        std::fill(shade_hash.begin(), shade_hash.end(), uint64_t(0));
        shade_off = lost_n >= 2 || lost_total > kMaxLosses; shade_active = false; shade_pace_key.clear(); shade_on_logged = false;
        if (shade_off && ec_shader_count() > 0) { std::printf("DISPLAY context lost %d times (%d in this run): the CPU draws the shaders\n", lost_n, lost_total); std::fflush(stdout); }
        overlap_pending = false;
        glp.dg.set_override(0, 0);
        { std::string st2, r2; const ScreenFit f = fit_screen(lay); glp.finish(f.s, f.nearest, st2, r2); }
        relayout(lay_w, lay_h);
        model.invalidate();
        if (glp.sg.ready() && !shade_off && !mscreen.active() && ec_shader_count() > 0) ec_shade_host(1);
        if (!opt.quiet) { std::printf("DISPLAY context back (%s, shaders %s)\n", glp.dg.info().version.c_str(), glp.sg.ready() ? "on the chip" : "on the processor"); std::fflush(stdout); }
    };
    // Has the driver dropped the context? glGetGraphicsResetStatus (ES 3.2 / KHR_robustness) says so; a context lost the plain way answers GL_CONTEXT_LOST to glGetError.
    auto gl_lost = [&]() -> bool {
        static unsigned (*reset_status)() = nullptr; static bool looked = false; static unsigned (*get_error)() = nullptr;
        if (!looked) {
            looked = true;
            for (const char* n : {"glGetGraphicsResetStatus", "glGetGraphicsResetStatusKHR", "glGetGraphicsResetStatusEXT"})
                if (!reset_status) reset_status = reinterpret_cast<unsigned (*)()>(SDL_GL_GetProcAddress(n));
            get_error = reinterpret_cast<unsigned (*)()>(SDL_GL_GetProcAddress("glGetError"));
        }
        if (reset_status && reset_status() != 0) return true;
        return get_error && get_error() == 0x0507;
    };
    std::vector<int> test_lose_ticks;   // EMBER_TEST_LOSE_CONTEXT=N or N,M,...
    if (const char* e = std::getenv("EMBER_TEST_LOSE_CONTEXT")) for (const char* q = e; *q;) { test_lose_ticks.push_back(std::atoi(q)); while (*q && *q != ',') ++q; if (*q) ++q; }   // tests: lose the context at this tick (the CPU run forgets what the chip would have lost)
    int vox_budget = 512 * 1024;           // bytes of the block world a frame may send to the GPU (the planner in the core spreads a big change over frames)
    if (const char* vb = std::getenv("EMBER_VOX_BUDGET")) vox_budget = std::max(2048, std::atoi(vb));
    // EMBER_DRAW_TRACE=1: where the CPU time of a frame goes (printed once per 120 frames to stderr as DRAWTRACE, mean ms per frame)
    static const bool draw_trace = std::getenv("EMBER_DRAW_TRACE") != nullptr;
    struct DrawTrace { double tick = 0, tick_max = 0, frame_max = 0, vox_max = 0, render_max = 0; int ticks = 0; double vox = 0, render = 0, shade = 0, model = 0, calls = 0, pre = 0, post = 0, mdraw = 0, fbp = 0; long up_calls = 0, up_bytes = 0; int frames = 0; } dtr;
    auto tnow = []() { return double(SDL_GetPerformanceCounter()) * 1000.0 / double(SDL_GetPerformanceFrequency()); };
    // The block world for @shader functions that read `vox`: the core plans which rows go to which copy, this carries the plan out (ShaderGl::vox_frame).
    bool vox_sent = false;   // done already for the picture that comes next (world_early)
    auto vox_gpu_frame = [&]() {
        if (!ec_vox_info(0)) return;
        const double tv0 = draw_trace ? tnow() : 0.0;
        static const bool parts = [] { const char* e = std::getenv("EMBER_VOX_RECTS"); return !(e && std::string(e) == "0"); }();   // (measuring: 0 sends whole pieces, as before)
        ec_vox_rects(parts ? 1 : 0);
        const int nops = ec_vox_plan(vox_budget);
        if (draw_trace) { dtr.up_calls += ec_vox_stat(0); dtr.up_bytes += ec_vox_stat(1); }
        std::vector<ember::display::ShaderGl::VoxOp> ops(static_cast<size_t>(nops));
        for (int i = 0; i < nops; ++i) ops[size_t(i)] = {ec_vox_op(i, 0), ec_vox_op(i, 1), ec_vox_op(i, 2), ec_vox_op(i, 3)};
        ember::display::ShaderGl::VoxFrame vf;
        vf.ops = ops.data(); vf.n_ops = nops; vf.cells = ec_vox_cells(); vf.heights = ec_vox_heights(); vf.display = ec_vox_info(7);
        vf.look = ec_vox_look(); vf.look_ver = ec_vox_info(6); vf.look_h = ec_vox_info(12);
        for (int k = 0; k < 3; ++k) vf.dims[k] = ec_vox_info(1 + k);
        vf.dims[3] = ec_vox_info(4);
        if (ec_far_info(0)) { vf.far_data = ec_far_data(); vf.far_stamp = uint32_t(ec_far_info(1)); vf.far_n = ec_far_rects(int(glp.sg.far_seen())); vf.far_rects = ec_far_rect_data(); }
        glp.sg.vox_frame(vf);
        if (!glp.sg.sun_has()) ec_sun_resend();   // the textures are new (the first picture, or a lost context): every row is owed
        for (int b = 0; b < 3; ++b) { const int n = ec_sun_rows(b, 1); if (n > 0) { glp.sg.sun_upload(b, ec_sun_data(b), ec_sun_rows(b, 0), n); ec_sun_sent(b); } }
        if (draw_trace) dtr.vox += tnow() - tv0;
    };
    // The same, straight after the tick, while the chip still draws the picture before (the tick beside the chip, `overlap`): the chip can only begin the next picture when the world is
    // sent, and on the handheld the plan and the uploads are 2.5 ms of a picture that is made while walking. Only uploads into copies nothing draws from; the passes come after the swap.
    // what the walk of call i needs (vox_see): the camera, the sun, the texts of its passes
    auto see_fields = [](ember::display::ShaderGl::CallDesc& c, int i) {
        c.vcam = ec_shade_vcam(i); c.sun = ec_shade_sun(i); c.sun_buf = ec_shade_info(i, 17); c.vend = ec_shade_vend(i); c.aim = ec_shade_aim(i); const int sr = ec_shader_see_info(ec_shade_info(i, 0)); if (sr) { { const int sk = ec_shader_info(ec_shade_info(i, 0), 9); c.see_endless = sk >= 1; c.see_far = sk == 2; c.see = sk == 2 ? ec_see_glsl_far() : (sk == 1 ? ec_see_glsl_endless() : ec_see_glsl()); { const int bx = ec_vox_boxes(); const char* cl = bx && ec_vox_clear() ? ec_see_glsl_clear(sk) : nullptr; if (cl && !*cl) cl = nullptr; c.see_boxes = cl ? cl : (bx ? ec_see_glsl_boxes(sk) : nullptr); c.see_clear = cl != nullptr; c.see_alone = bx == 2; } } c.see_reach = 176.0f; if (sr > 1) std::memcpy(&c.see_reach, ec_shade_uniforms(i) + (sr - 2), 4); }
    };
    auto world_early = [&]() {
        if (use_gl) glp.sg.pace_poll();
        if (!use_gl || gl_dead || mscreen.active() || shade_off || !shade_active || !glp.sg.ready() || ec_shade_count() <= 0) return;
        for (int k = 0, ns = ec_shader_count(); k < ns; ++k)
            if ((ec_shader_info(k, 1) & 16) != 0) {
                vox_gpu_frame(); vox_sent = true;
                // and the walk of the next picture, which needs nothing but the world and the camera: the chip goes on to it from the picture before without a rest (it stood idle for two of the
                // 19 ms of a picture before a greenhouse). render() finds the walk drawn and leaves it out. One call only, and only with programs that are built.
                static const bool ahead = [] { const char* e = std::getenv("EMBER_SEE_AHEAD"); return !(e && std::string(e) == "0"); }();   // (measuring)
                const int s0 = ec_shade_info(0, 0);
                if (ahead && ec_shade_count() == 1 && s0 >= 0 && size_t(s0) < shade_prog.size() && shade_prog[size_t(s0)] >= 0) {
                    ember::display::ShaderGl::CallDesc c;
                    c.cam_x = ec_shade_info(0, 5); c.cam_y = ec_shade_info(0, 6);
                    see_fields(c, 0);
                    if (c.see && glp.sg.see_ahead(c)) {
                        static void (*flush)() = reinterpret_cast<void (*)()>(SDL_GL_GetProcAddress("glFlush"));
                        if (flush) flush();
                    }
                }
                return;
            }
    };
    if (use_gl && glp.sg.ready()) ec_shade_host(1);   // gpu() answers 1 from the cart's first tick on
    // The shader guard's news for the player (the same words go to stderr as before): once for each start of a cart, never again over the
    // running game. kind 0: the graphics stopped the machine last time (TRY AGAIN lifts the lock); 1: too slow here; 2: they could not be built (by the chip or by us).
    std::string notice_key;
    auto shader_notice = [&](int kind, const std::string& key) {
        if (key == notice_key) return;
        notice_key = key;
        Message m;
        m.title = "NO GRAPHICS";
        m.add(kind == 0 ? "This game is drawn without its graphics, because they stopped the device last time."
              : kind == 1 ? "This game is drawn without its graphics, because they ran too slowly on this device."
                          : "This game is drawn without its graphics, because they could not be built here.");
        if (kind == 0) m.add("Try again to switch them on, or carry on without them.", Tone::Dim);
        else m.add("The game itself plays as before.", Tone::Dim);
        if (kind == 0) m.choices.push_back({"TRY AGAIN", kMsgUserBase});
        m.choices.push_back({"CARRY ON", kMsgUserBase + 1});
        m.cancel_id = kMsgUserBase + 1;
        post_message(m, [&, key](int id) {
            if (id != kMsgUserBase) return;
            glp.sg.guard().try_again(glp.sg.pace_key());   // the guard's own way back: the record is forgotten...
            shade_pace_key.clear();                        // ...and the next frame starts the cart's shaders afresh (marker and all)
            shade_off = lost_total > kMaxLosses;
        });
    };
    auto shade_gpu_frame = [&](const uint8_t* d, bool offscreen = false) -> bool {   // offscreen: a tick that no picture of its own is shown for (a catch-up tick of a cart that reads before()): drawn, kept, not presented
        glp.sg.pace_poll();   // the host is back from its tick: what follows (uploads, fills, the picture) may wait for the chip
        const double tf0 = draw_trace ? tnow() : 0.0;
        glp.dg.set_force_bloom(ec_shader_count() > 0);   // the same halo test for the GPU's picture and the CPU's (see DisplayGl::set_force_bloom)
        // The run time limit (plan_GPU_SHADERS 10.1): one record for each cart on this driver and build. A new cart starts again (also after a run that
        // switched the shaders off); EMBER_SHADER_PACE=off turns it off (tests). A cart whose key is locked draws its CPU version.
        if (glp.sg.ready() && ec_shader_count() > 0) {
            static const bool pace_env_off = [] { const char* e = std::getenv("EMBER_SHADER_PACE"); return e && std::string(e) == "off"; }();
            // the key is a sha256 of the whole cart (380 KB for Cairnlight): worked out when the cart changes, not every frame (measured: +12 ms a frame on the handheld)
            static std::string pk_cached; static std::string pk_id; static size_t pk_len = 0; static const char* pk_ptr = nullptr; static uint64_t pk_gen = 0;
            if (pk_cached.empty() || pk_id != current.id || pk_len != current.src.size() || pk_ptr != current.src.data() || pk_gen != current.src_gen) {
                pk_cached = ember::pocket::jit_key(current.id, current.src); pk_id = current.id; pk_len = current.src.size(); pk_ptr = current.src.data(); pk_gen = current.src_gen;
            }
            const std::string& pk = pk_cached;
            if (pk != shade_pace_key) {
                glp.sg.pace_stop();
                shade_pace_key = pk;
                run_builds = 0;   // (a changed cart is another run)
                shade_off = (lost_n >= 2 && lost_cart == current.id) || lost_total > kMaxLosses;   // (a cart that lost the context twice, or any cart after the fourth loss of the run, stays on the processor)
                const std::string cache_root = !opt.cache_dir.empty() ? opt.cache_dir
                    : (!opt.saves_dir.empty() ? std::filesystem::path(opt.saves_dir).parent_path().string() : std::string());
                if (!pace_env_off && !cache_root.empty()) {
                    ember::display::ShaderPace::Limits lim;   // EMBER_SHADER_PACE_SLOW_MS / _BAD_MS: tests make the limits small, so a slow machine is not needed
                    if (const char* e = std::getenv("EMBER_SHADER_PACE_SLOW_MS")) lim.slow_ms = std::atof(e);
                    if (const char* e = std::getenv("EMBER_SHADER_PACE_BAD_MS")) lim.bad_ms = std::atof(e);
                    glp.sg.pace_start((std::filesystem::path(cache_root) / "shader_pace").string(), pk, lim);
                    if (glp.sg.pace().state() == ember::display::ShaderPace::kLocked && !opt.quiet)
                        std::fprintf(stderr, "shader: THE GRAPHICS OF THIS CART STOPPED THE MACHINE LAST TIME: DRAWN WITHOUT THEM\n");
                    if (glp.sg.pace().state() == ember::display::ShaderPace::kLocked) shader_notice(0, pk);
                }
            }
        }
        if (shade_off || !glp.sg.ready()) { if (ec_shader_count() > 0) ec_shade_host(0); return false; }
        ec_shade_host(1);
        const int n = ec_shade_count();
        glp.sg.last_frame(ec_shade_reads_before() != 0, ec_shade_epoch());   // before(): the picture of the tick before is kept while a shader of the cart reads it
        // the program numbers belong to the shaders of the cart that runs now: checked before the fills use them (another cart, or the same one after a change,
        // can have as many shaders as the one before)
        const int ns = ec_shader_count();
        if (int(shade_prog.size()) != ns) { shade_prog.assign(size_t(ns), -1); shade_hash.assign(size_t(ns), 0); }
        for (int k = 0; k < ns; ++k) {
            const uint64_t h = uint64_t(uint32_t(ec_shader_info(k, 2))) | (uint64_t(uint32_t(ec_shader_info(k, 3))) << 32);
            if (shade_hash[size_t(k)] != h) { shade_hash[size_t(k)] = h; shade_prog[size_t(k)] = -1; }
        }
        {   // plan 10.12: the grids shaders fill. The fills of the tick(s) since the last frame are drawn in order before the picture's calls (the core hands them over once)
            const int ng = ec_shade_grid_count();
            if (ng == 0) { std::string e0; glp.sg.grid_frame(ec_shade_epoch(), 0, nullptr, nullptr, e0); }   // a cart without grids holds no grid textures (the last cart's are freed)
            if (ng > 0) {
                std::string gerr;
                int gw[ember::display::ShaderGl::kMaxGrids] = {}, gh[ember::display::ShaderGl::kMaxGrids] = {};
                for (int g = 0; g < ng && g < ember::display::ShaderGl::kMaxGrids; ++g) { gw[g] = ec_shade_grid_info(g, 0); gh[g] = ec_shade_grid_info(g, 1); }
                bool gok = glp.sg.grid_frame(ec_shade_epoch(), ng, gw, gh, gerr);
                const int nf = ec_shade_fill_count();
                const int ns0 = ns;
                for (int f = 0; f < nf && gok; ++f) {
                    const int fi = (1 << 20) + f, k = ec_shade_info(fi, 0);
                    if (k < 0 || k >= ns0 || ec_shader_info(k, 10) < 0) { gerr = "bad fill"; gok = false; break; }
                    if (shade_prog[size_t(k)] < 0) {
                        shade_hash[size_t(k)] = uint64_t(uint32_t(ec_shader_info(k, 2))) | (uint64_t(uint32_t(ec_shader_info(k, 3))) << 32);
                        shade_prog[size_t(k)] = cart_program(k, gerr);
                        if (shade_prog[size_t(k)] < 0) { shade_prog[size_t(k)] = -2; gok = false; break; }
                    }
                    ember::display::ShaderGl::CallDesc fc;
                    fc.prog = shade_prog[size_t(k)];
                    fc.frame = ec_shade_info(fi, 7);
                    fc.uniforms = ec_shade_uniforms(fi); fc.n_uniforms = ec_shade_info(fi, 13);
                    fc.n_arrays = std::min(ec_shader_array_count(k), int(ember::display::ShaderGl::CallDesc::kMaxArrays));
                    for (int a = 0; a < fc.n_arrays; ++a) { fc.arr_id[a] = ec_shader_array_id(k, a); fc.arr_data[a] = ec_shader_array_data(k, a); fc.arr_len[a] = ec_shader_array_len(k, a); }
                    gok = glp.sg.fill_grid(ec_shader_info(k, 10), fc, gerr);
                }
                if (gok) ec_shade_fills_done();
                else {   // the chip cannot make or fill a grid: the core works the grids out itself (from zero) for the rest of the run
                    std::fprintf(stderr, "shader: the GPU path is off (%s); the CPU draws the shaders\n", gerr.c_str());
                    shade_off = true;
                    ec_shade_host(0);
                    if (shade_active) { shade_active = false; glp.dg.set_override(0, 0); }
                    model.invalidate();
                    return false;
                }
            }
        }
        if (n <= 0) {
            if (ec_shade_reads_before() && ec_shade_has_last()) glp.sg.keep_plain(ec_framebuffer(), ec_light_plane(), d && d[2]);   // nothing shaded: the cart's own picture is the one shown
            if (shade_active) { shade_active = false; glp.dg.set_override(0, 0); model.invalidate(); }
            return false;
        }
        std::vector<ember::display::ShaderGl::CallDesc> calls(static_cast<size_t>(n));
        std::string err;
        for (int i = 0; i < n; ++i) {
            const int k = ec_shade_info(i, 0);
            if (k < 0 || k >= ns) { err = "bad shader number"; break; }
            if (shade_prog[size_t(k)] == -1) {
                const double t0 = double(SDL_GetPerformanceCounter()) * 1000.0 / double(SDL_GetPerformanceFrequency());
                const int loaded0 = glp.sg.cache_stats().loaded;
                shade_prog[size_t(k)] = cart_program(k, err);
                ember::lt_event("shader_program_added");
                if (shade_prog[size_t(k)] < 0) { shade_prog[size_t(k)] = -2; break; }
                if (!opt.quiet) std::printf("SHADER %d %s in %.1f ms (%d bytes of GLSL)\n", k, glp.sg.cache_stats().loaded > loaded0 ? "loaded from its saved program" : "compiled on the GPU", double(SDL_GetPerformanceCounter()) * 1000.0 / double(SDL_GetPerformanceFrequency()) - t0, ec_shader_glsl_len(k));
            }
            if (shade_prog[size_t(k)] < 0) { err = "shader did not compile"; break; }
            auto& c = calls[size_t(i)];
            c.prog = shade_prog[size_t(k)];
            c.x0 = ec_shade_info(i, 1); c.y0 = ec_shade_info(i, 2); c.x1 = ec_shade_info(i, 3); c.y1 = ec_shade_info(i, 4);
            c.cam_x = ec_shade_info(i, 5); c.cam_y = ec_shade_info(i, 6); c.frame = ec_shade_info(i, 7); c.dl = ec_shade_info(i, 8);
            c.plane = ec_shade_info(i, 9) != 0; c.pal0 = ec_shade_info(i, 11); c.pal1 = ec_shade_info(i, 12);
            c.uniforms = ec_shade_uniforms(i); c.n_uniforms = ec_shade_info(i, 13);
            c.snap_fb = ec_shade_snap_fb(i); c.snap_lp = ec_shade_snap_lp(i);
            c.serial = ec_shade_info(i, 16); c.reads_last = (ec_shader_info(k, 1) & 64) != 0;
            c.fuse_ok = ((ec_shader_info(k, 1) & 3) == 0 || c.snap_fb) && !(c.snap_fb && std::getenv("EMBER_NO_FUSE_SNAP")) && !calm_now && !std::getenv("EMBER_SHADER_READBACK");   // Calm reads the merged picture back before it knows the level
            c.n_arrays = std::min(ec_shader_array_count(k), int(ember::display::ShaderGl::CallDesc::kMaxArrays));
            for (int a = 0; a < c.n_arrays; ++a) { c.arr_id[a] = ec_shader_array_id(k, a); c.arr_data[a] = ec_shader_array_data(k, a); c.arr_len[a] = ec_shader_array_len(k, a); }
        }
        const bool plane = d && d[2];
        bool uses_vox = false;
        for (int k = 0; k < ns; ++k) uses_vox = uses_vox || (ec_shader_info(k, 1) & 16) != 0;
        if (uses_vox && !vox_sent) vox_gpu_frame();
        vox_sent = false;
        for (int i = 0; i < n; ++i) see_fields(calls[size_t(i)], i);
        glp.sg.set_away(ec_away_hu(), ec_away_dist());
        const double tr0 = draw_trace ? tnow() : 0.0;
        if (draw_trace) dtr.pre += tr0 - tf0;
        if (err.empty() && !glp.sg.render(ec_framebuffer(), plane ? ec_light_plane() : nullptr, plane, calls.data(), n, err)) {}
        if (draw_trace) dtr.render += tnow() - tr0;
        if (!err.empty()) {
            std::fprintf(stderr, "shader: the GPU path is off (%s); the CPU draws the shaders\n", err.c_str());
            shader_notice(err.compare(0, 7, "locked:") == 0 ? 0 : err.compare(0, 4, "off:") == 0 ? 1 : 2, shade_pace_key);
            shade_off = true;
            ec_shade_host(0);
            if (shade_active) { shade_active = false; glp.dg.set_override(0, 0); }
            model.invalidate();
            return false;
        }
        glp.sg.pace_frame_end();
        {   // the run time limit took a step: a line, so that a log that counts pictures says when every other one is the one before again
            static int shown = 0;
            const int lv = glp.sg.pace_active() ? glp.sg.pace().level() : 0;
            if (lv != shown && !opt.quiet) { if (lv) std::printf("SHADER pace: every other picture (the slowest took %.0f ms)\n", glp.sg.pace().max_ms()); else std::printf("SHADER pace: every picture\n"); std::fflush(stdout); }
            shown = lv;
        }
        if (offscreen) { glp.sg.pace_leave(); return true; }   // (the next tick follows)
        if (!shade_on_logged && !opt.quiet) { shade_on_logged = true; std::printf("SHADER gpu on (%s)\n", glp.sg.version().c_str()); }
        glp.dg.set_override(glp.sg.idx_tex(), glp.sg.lvl_tex());
        shade_active = true;
        // A shader frame always draws. Only Calm reads the picture's bytes (its limiter and slew), so only then is the merged picture
        // read back: a synchronous glReadPixels makes the CPU wait for the GPU to finish the shaders, which on the Mali cost
        // a third of the frame (plasma 39 fps with it, 2026-12-22). Without Calm the model gets the core's raw picture, which it only
        // compares to see that something changed; the display draws the shader textures set above.
        static const bool readback = std::getenv("EMBER_SHADER_READBACK") != nullptr;   // the old behaviour, to measure against
        const double tp0 = draw_trace ? tnow() : 0.0;
        if (calm_now || readback) {
            glp.sg.read_back(shade_idx.data(), shade_lvl.data());
            const double tp1 = draw_trace ? tnow() : 0.0;                              // DRAWTRACE: [ec_framebuffer=] is the read-back (the wait for the GPU), [model.draw=] the model
            model.mark_dirty();
            model.draw(shade_idx.data(), d ? int(d[1]) : 100, plane ? shade_lvl.data() : nullptr);
            if (draw_trace) { dtr.fbp += tp1 - tp0; dtr.mdraw += tnow() - tp1; }
        } else {
            model.mark_dirty();   // not invalidate(): that draws the display's passes at once, and draw() below draws them again
            const uint8_t* fbq = ec_framebuffer();
            const uint8_t* lpq = plane ? ec_light_plane() : nullptr;
            const double tp1 = draw_trace ? tnow() : 0.0;
            model.draw(fbq, d ? int(d[1]) : 100, lpq);
            if (draw_trace) { dtr.fbp += tp1 - tp0; dtr.mdraw += tnow() - tp1; }
        }
        if (draw_trace) dtr.post += tnow() - tp0;
        return true;
    };
    // The flat presenter's pixels. Calm off: today's bytes. Calm on: the model's shown level and flash gain through its LUT
    // (render.js draw2d).
    auto fill_flat = [&](uint32_t* dst) {
        if (mscreen.active()) { mscreen.render_rgba(dst); return; }
        auto stamp_flat = [&]() {   // the speed counter on the flat picture: white digits on black, from the same bitmap the GL path uses
            if (!speed_now || fb_w != kMsgW || fb_h != kMsgH) return;
            std::array<uint8_t, size_t(kMsgW) * size_t(kMsgH)> tmp{};
            ember::pocket::stamp_text(tmp.data(), 1, 1, speed_text, 1, 0);
            const int bw = std::min(kMsgW, int(speed_text.size()) * 4 + 2);
            for (int y = 1; y < 8; ++y)
                for (int x = 1; x < 1 + bw; ++x) dst[y * kMsgW + x] = tmp[size_t(y * kMsgW + x)] == 1 ? 0xFFFFFFFFu : 0xFF000000u;
        };
        if (!calm_now) { render_fb_rgba(dst, fb_w, fb_h); stamp_flat(); return; }
        // The last picture the model adopted: the colour guard may be holding back the live one (before the first draw, the live one).
        const uint8_t* fbp = model.shown_fb() ? model.shown_fb() : ec_framebuffer();
        const uint8_t* d = ec_display();
        if (!fbp || !d) return;
        const uint8_t* plane = model.shown_fb() ? model.shown_plane() : (d[2] ? ec_light_plane() : nullptr);
        const int shown = model.shown();
        const double gain = model.gain();
        static thread_local uint32_t row_px[101][16];
        bool have[101] = {};
        auto row = [&](int level) -> const uint32_t* {
            if (!have[level]) {
                uint8_t c[64];
                model.cpu_lut(level, gain, c);
                for (int i = 0; i < 16; ++i)
                    row_px[level][i] = uint32_t(c[i * 4]) | (uint32_t(c[i * 4 + 1]) << 8) | (uint32_t(c[i * 4 + 2]) << 16) | 0xFF000000u;
                have[level] = true;
            }
            return row_px[level];
        };
        for (int i = 0; i < fb_w * fb_h; ++i) {
            int l = shown;
            if (plane && plane[i] <= 100) l = plane[i];
            dst[i] = row(l)[fbp[i] & 15];
        }
        stamp_flat();
    };
    ember::lt_event("loop_begin");
    bool running = true;
    int chord_ticks = 0;
    bool wait_chord_release = false;
    int total_ticks = 0;
    constexpr int kFocusSettleTicks = 12;   // a focus loss before this tick belongs to the opening of the window
    gl_counts_ticks = &total_ticks;
    int launch_count = 0;
    ember::console::ScriptFrame scripted;
    int exit_code = 0;

    const double tick_sec = 1.0 / double(kTargetFps);
    constexpr int kFixedTurnsPerTick = 16;   // a machine with no vertical sync shows many pictures per tick, and the Calm slew moves by picture, not by tick
    int fixed_turn = 0;
    const bool fixed_step = opt.explicit_ticks && [] { const char* e = std::getenv("EMBER_POCKET_FIXED_STEP"); return e && std::string(e) == "1"; }();
    const uint64_t raw_freq = SDL_GetPerformanceFrequency();
    const double freq = (raw_freq > 0) ? double(raw_freq) : 1000000.0;
    uint64_t prev_counter = SDL_GetPerformanceCounter();
    double accum = 0.0;

    bool select_was_down = false, select_with_start = false;   // the pause screen's SELECT: a lone press opens the settings
    bool request_menu_return = false;
    bool request_pause = false;    // the pause key, a tap of the menu chord or the system: consumed by the tick loop
    bool exposed = false;          // an EXPOSED / SIZE_CHANGED / SHOWN / RESTORED window event: GL re-presents
    bool was_hidden = false;
    bool warned_look = false;
    LookChord look_chord;
    // F3 / L1+R1: off -> crisp -> soft -> glow -> off. The flat presenter cannot show looks: it says so once.
    auto cycle_look = [&]() {
        if (use_gl) {
            const int n = ember::display::next_look(model.look());
            model.set_screen(n);
            look_now = n;   // the settings screen's row shows and steps from the look the keys chose
            if (!opt.quiet) { std::printf("DISPLAY look=%s\n", ember::display::look_name(n)); std::fflush(stdout); }
        } else if (!warned_look) {
            warned_look = true;
            std::fprintf(stderr, gl_failed ? "display: screen looks need OpenGL ES 2.0; drawing the flat screen\n"
                                           : "display: screen looks need a restart without --display off\n");
        }
    };
    // EMBER_HALO_AB=1: F4 or the pad's L2 switches the halo between the processor and the GPU passes while the game runs (to look at the two ways side by
    // side on the device; the look gate, plan_ARM_SPEED.md step 2). It says nothing on the screen, only DISPLAY halo=... on stdout.
    static const bool halo_ab = std::getenv("EMBER_HALO_AB") != nullptr;
    int halo_prev_l2 = 0;
    auto toggle_halo = [&]() {
        if (!use_gl) return;
        glp.dg.set_halo_cpu(!glp.dg.halo_cpu());
        model.invalidate();
        if (!opt.quiet) { std::printf("DISPLAY halo=%s\n", glp.dg.halo_cpu() ? "cpu" : "gpu"); std::fflush(stdout); }
    };
    // A cart was loaded (launch, menu return, bootloader reload, trap fallback): the ladder may try again after giving up.
    // A cart load can take a while: drop the time it took instead of running it as catch-up ticks.
    int last_start_tick = 0, quick_stops = 0;   // the tick the game was loaded at; how many times in a row it stopped within seconds
    auto cart_loaded = [&]() {
        last_start_tick = total_ticks;
        if (status) status->set_title(ember::pocket::cart_display_title(current));
        const sh::ShellKind next_shell = active_shell_for_cart(opt, current);
        if (next_shell != shell_now) {
            shell_now = next_shell;
            if (lay_w > 0 && lay_h > 0) relayout(lay_w, lay_h);
        }
        shade_prog.clear();
        shade_hash.clear();
        run_builds = 0;
        shade_pace_key.clear();
        shade_on_logged = false;
        notice_key.clear();
        shade_off = (lost_n >= 2 && lost_cart == current.id) || lost_total > kMaxLosses;
        if (use_gl && glp.sg.ready()) {
            glp.sg.pace_stop();
            glp.sg.clear_programs();
            if (shade_active) {
                shade_active = false;
                glp.dg.set_override(0, 0);
            }
            ec_shade_host(!shade_off && !mscreen.active() ? 1 : 0);
        }
        model.forgive("cart");
        prev_counter = SDL_GetPerformanceCounter();
        accum = 0.0;
        overlap.reset();   // each cart starts at today's timing
    };
    // A cart would not start. The core already holds its saves (load_cart_into_core dropped what was waiting), so going on with
    // `current` would write them under the wrong name: start the launcher afresh instead, and end the program when that fails too.
    auto back_to_launcher = [&](const CartSource& failed) {
        std::fprintf(stderr, "error: cart '%s' did not start; back to the launcher\n", failed.id.c_str());
        const std::string why = diag_in_files(failed);   // the launcher's load clears it
        CartSource boot;
        synth.clear_voices();
        if (resolve_bootloader_cart(opt.scripts_dir, market.install_dir(), boot, opt.quiet) && boot.is_bootloader &&
            load_cart_with_watchdog(boot, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
            current = std::move(boot);
            cart_loaded();
            post_message(start_failed_message(failed.id, why.data(), int(why.size())), nullptr);   // the player is told, over the launcher
        } else {
            exit_code = 2;
            running = false;
        }
    };
    // ---- the program's own message screens (pocket_message.hpp) ----
    // show_message(m, cb, kind) puts a screen over the game's last picture, stops the game's ticks and the sound, and calls cb(id) with the
    // choice (the screen is closed first, so cb may show the next one). This is the one door for every message of the program: the stop and
    // pause screens below use it, and so can the shader system ("drawn without its graphics", "try again": ids from kMsgUserBase up).
    int msg_kind = 0;                     // 0 none, 1 the stop screen, 2 the pause screen, 3 any other, 4 the settings, 5 --watch's NOT SWAPPED
    std::function<void(int)> msg_cb;
    int64_t overlay_ticks = 0;            // ticks that passed with a screen up: the audio clock does not count them
    std::string quick_id;
    bool bg_audio_paused = false;
    int held_mask = 0;                    // buttons that were down when a screen answered: the game (or the launcher) does not see them until they are up
    auto save_now = [&]() {   // no blob_host().leave(): that closes the game (it runs up to 30 ticks with leaving() set), and these screens only wait
        ember::linux_save::blob_host().save_now();   // the blobs are polled, and the changes of an endless block world are written
        if (saves_to_write(true)) { save_cart_saves(opt.saves_dir, current); if (status) status->note_save(); }
    };
    auto show_message = [&](const Message& m, std::function<void(int)> cb, int kind) {
        const uint8_t* fb = ec_framebuffer();
        if (use_gl && shade_active) {   // the GPU's picture is the one the player saw; the display must stop reading the shader textures
            if (glp.sg.read_back(shade_idx.data(), shade_lvl.data())) fb = shade_idx.data();
            ec_shade_host(0);
            glp.dg.set_override(0, 0);
            shade_active = false;
        }
        mscreen.open(m, fb, ec_palette_rgba(), last_buttons);
        msg_kind = kind;
        msg_cb = std::move(cb);
        synth.pause(true);
        model.mark_dirty();
    };
    auto hide_message = [&]() {
        if (!mscreen.active()) return;
        mscreen.close();
        msg_kind = 0;
        msg_cb = nullptr;
        pal_build = -1;   // the game's own colours snap back
        if (!bg_audio_paused) synth.pause(false);
        if (use_gl && !shade_off && glp.sg.ready()) ec_shade_host(1);
        model.mark_dirty();
        model.forgive("message");
        prev_counter = SDL_GetPerformanceCounter();   // no catch-up for the time the screen was up
        accum = 0.0;
        overlap.reset();
    };
    auto answer_message = [&](int id) {
        std::function<void(int)> cb = std::move(msg_cb);
        held_mask = last_buttons;
        hide_message();
        if (cb) cb(id);
    };
    // Start again: the game is loaded afresh (its saves are kept: they are written first and read by the load).
    auto start_again = [&]() {
        save_now();
        CartSource again = current;
        synth.clear_voices();
        if (load_cart_with_watchdog(again, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
            current = std::move(again);
            cart_loaded();
            last_start_tick = total_ticks;
        } else {
            back_to_launcher(again);
        }
    };
    auto show_stop = [&]() {
        const std::string why = diag_in_files(current);
        const TrapInfo ti = parse_trap(why.data(), int(why.size()), ec_stat(11));
        if (current.id != quick_id) { quick_id = current.id; quick_stops = 0; }
        if (total_ticks - last_start_tick < 180) ++quick_stops; else quick_stops = 1;   // stopped within 3 seconds of starting: again and again
        StopOptions so;
        so.can_menu = !current.is_bootloader;
        so.quick_stops = quick_stops;
        jit_guard().disarm();   // a trap is a mistake of the game, not a crash of the program
        synth.clear_voices();
        save_now();
        show_message(stop_message(ti, so), [&](int id) {
            if (id == kMsgAgain) start_again();
            else if (id == kMsgMenu) request_menu_return = true;
            else if (id == kMsgQuit) running = false;
        }, 1);
    };
    auto show_pause = [&]() {
        if (!messages_on || current.is_bootloader || mscreen.active()) return;
        save_now();
        show_message(pause_message(true), [&](int id) {
            if (id == kMsgAgain) start_again();
            else if (id == kMsgMenu) request_menu_return = true;
        }, 2);
    };
    // ---- --watch: a changed game file is swapped into the running game ----
    ember::pocket::FileWatch watcher;
    if (opt.watch && current.from_direct_file && !current.script_path.empty() && !current.is_bootloader) watcher.start(current.script_path, &current.src);
    else if (opt.watch) std::fprintf(stderr, "watch: %s is not a game file; nothing is watched\n", opt.watch_path.c_str());
    const bool watch_cold = std::getenv("EMBER_POCKET_WATCH_COLD") != nullptr;   // tests only: restart instead of swapping (the control that must fail)
    // A change is also taken while the stop screen or the NOT SWAPPED screen is up: the author who mends the mistake those screens name and saves
    // sees the mended game, without a press (START AGAIN would load the text that stopped once more).
    auto do_swap = [&]() {
        const bool over_stop = mscreen.active() && msg_kind == 1;
        std::string diag;
        const int rc = hot_swap_cart(current, diag, opt.saves_dir, watch_cold);
        if (!opt.quiet) {
            std::printf("SWAP rc=%d kept=%d added=%d reset=%d\n", rc, ec_stat(7), ec_stat(8), ec_stat(9));
            if (rc < 0 || !diag.empty()) std::fwrite(diag.data(), 1, diag.size(), stdout);
            std::fflush(stdout);
        }
        if (rc == -1 || rc == -3) {   // the old game runs on, untouched; the player reads why
            if (over_stop) {   // the old game is still the stopped one: its stop screen stays, the reason is on the terminal
                std::fprintf(stderr, "watch: not swapped, the stopped game stays: %s\n", diag.c_str());
                return;
            }
            if (mscreen.active()) { held_mask = last_buttons; hide_message(); }
            if (messages_on) show_message(swap_failed_message(diag.data(), int(diag.size())), nullptr, 5);
            else std::fprintf(stderr, "watch: not swapped: %s\n", diag.c_str());
            return;
        }
        if (mscreen.active()) { held_mask = last_buttons; hide_message(); }
        quick_stops = 0;   // a new text is a new try: a second stop does not put the cursor on MENU
        if (rc == -2) {   // loaded, but @on_reload (or a cold @entry) stopped: a trap shows the stop screen, a plain refusal the swap message
            if (ec_stat(12) != 0) show_stop();
            else if (messages_on) show_message(swap_failed_message(diag.data(), int(diag.size())), nullptr, 5);
            else std::fprintf(stderr, "watch: the new version declined to start: %s\n", diag.c_str());
        }
    };
    // ---- the settings screen (opened from the pause screen with SELECT, or F2) ----
    // The trial of the display (plan_DISPLAY 19.2): what it says now is how many steps the glow takes; what is asked for here begins with the next start. The chip that was measured has nothing to
    // ask for, and where EMBER_HALO says the way the file has no voice.
    std::string glow_next;
    const char* glow_word = std::getenv("EMBER_HALO");
    const bool glow_asks = !(glow_word && *glow_word && std::strcmp(glow_word, "try") != 0) && !(use_gl && glp.dg.known());
    const bool glow_on = opt.glow == "try" || opt.glow == "again" || (glow_word && std::strcmp(glow_word, "try") == 0);
    auto settings_view = [&]() {
        SettingsView v;
        v.volume = volume_now;
        v.look = ember::display::look_name(look_now);
        v.border = border_now == sh::Border::Handheld ? "handheld" : "full";
        v.calm = calm_now;
        v.speed = speed_now;
        v.glow_steps = !use_gl ? 0 : glp.dg.halo_by_processor() ? -1 : glp.dg.way() == ember::display::Way::Dispatch ? 1 : glp.dg.way() == ember::display::Way::Three ? 3 : 7;
        v.glow_next = glow_next;
        return v;
    };
    auto persist_settings = [&](int row) {   // only the row that changed: a start script's one-off choice (--calm, an environment variable) is not stored by touching another row
        const std::string path = ember::pocket::settings_path(opt.saves_dir);
        ember::pocket::SettingsFile f;
        ember::pocket::load_settings(path, &f);   // read again first: lines of other programs or newer versions stay
        ember::pocket::StoredSettings st;
        switch (row) {
            case kSetVolume: st.volume = volume_now; break;
            case kSetLook: st.look = ember::display::look_name(look_now); break;
            case kSetBorder: st.border = border_now == sh::Border::Handheld ? "handheld" : "full"; break;
            case kSetCalm: st.calm = calm_now; break;
            case kSetSpeed: st.speed = speed_now; break;
            case kSetGlow: st.glow = glow_next == "again" ? "again" : glow_next == "old" || (opt.glow != "try" && opt.glow != "again") ? "old" : "try"; break;
            default: return;
        }
        std::error_code mk;
        std::filesystem::create_directories(opt.saves_dir, mk);
        if (!ember::pocket::save_settings(path, st, f) && !opt.quiet) std::fprintf(stderr, "warning: the settings could not be written to %s\n", path.c_str());
    };
    // One change of row `row` by `delta` (-1 or +1); every change shows at once and is kept in the file.
    auto apply_setting = [&](int row, int delta) {
        switch (row) {
            case kSetVolume:
                volume_now = std::clamp(volume_now + delta, 0, ember::pocket::kVolumeMax);
                if (synth.sched) synth.sched->user_gain.store(ember::pocket::volume_gain(volume_now), std::memory_order_relaxed);
                break;
            case kSetLook: {
                int n = look_now;
                for (int k = 0; k < (delta > 0 ? 1 : 3); ++k) n = ember::display::next_look(n);   // off -> crisp -> soft -> glow -> off; left is three steps on
                look_now = n;
                if (use_gl) model.set_screen(n);
                else if (!warned_look) {
                    warned_look = true;
                    std::fprintf(stderr, gl_failed ? "display: screen looks need OpenGL ES 2.0; drawing the flat screen\n"
                                                   : "display: screen looks need a restart without --display off\n");
                }
                break;
            }
            case kSetBorder:
                border_now = border_now == sh::Border::Handheld ? sh::Border::Full : sh::Border::Handheld;
                ensure_status();
                if (lay_w > 0) relayout(lay_w, lay_h);
                break;
            case kSetCalm:
                calm_now = !calm_now;
                model.set_calm(calm_now);
                model.mark_dirty();
                break;
            case kSetSpeed:
                speed_now = !speed_now;
                model.mark_dirty();
                break;
            case kSetGlow: {   // as it is, a new trial, and, when the trial is on by the file, the old way again
                if (!glow_asks) return;
                const int n = glow_on && !(glow_word && *glow_word) ? 3 : 2, at = glow_next.empty() ? 0 : glow_next == "again" ? 1 : 2;
                const int to = (at + (delta > 0 ? 1 : n - 1)) % n;
                glow_next = to == 0 ? "" : to == 1 ? "again" : "old";
                if (!opt.quiet) { std::printf("SETTING glow next=%s\n", glow_next.empty() ? "as it is" : glow_next.c_str()); std::fflush(stdout); }
                persist_settings(row);
                return;
            }
            default: return;
        }
        if (!opt.quiet) { std::printf("SETTING row=%d volume=%d look=%s border=%s calm=%d speed=%d\n", row, volume_now, ember::display::look_name(look_now),
                                      border_now == sh::Border::Handheld ? "handheld" : "full", calm_now ? 1 : 0, speed_now ? 1 : 0); std::fflush(stdout); }
        persist_settings(row);
    };
    std::function<void(int)> show_settings;
    show_settings = [&](int first) {
        if (!messages_on || mscreen.active()) return;
        const ember::pocket::SettingsView view = settings_view();
        if (!opt.quiet) {   // (what the row of the glow says, for a log that is sent in and for the tests)
            std::string label, value;
            ember::pocket::settings_row_text(view, kSetGlow, label, value);
            std::printf("SETTING %s: %s\n", label.c_str(), value.c_str());
            std::fflush(stdout);
        }
        Message m = settings_message(view);
        m.first = std::clamp(first, 0, kSetRows - 1);
        show_message(m, [&](int id) {
            const int row = id - kSetRowBase;
            if (row == kSetBack || row < 0) { show_pause(); return; }
            apply_setting(row, 1);   // A changes the row too: a pad that has no Left and Right to hand still works
            show_settings(row);
        }, 4);
    };
    // The system's own events (SDL_APP_*: a phone's home button, a closed lid on a platform that tells us): the save is written, the sound
    // stops, and on return the game waits on its pause screen (no jump in time: the clock restarts when the screen closes).
    auto lifecycle_background = [&]() {
        save_now();
        if (messages_on && !current.is_bootloader && !mscreen.active()) show_pause();
        else if (!mscreen.active()) { synth.pause(true); bg_audio_paused = true; }
    };
    auto lifecycle_foreground = [&]() {
        if (bg_audio_paused) { synth.pause(false); bg_audio_paused = false; }
        prev_counter = SDL_GetPerformanceCounter();
        accum = 0.0;
        model.forgive("foreground");
    };

    // One handler serves the poll loop and --pointer-script (which feeds it synthetic mouse events).
    auto handle_event = [&](const SDL_Event& ev) {
        // Window pixels -> renderer output pixels (HiDPI-safe).
        auto out_pos = [&](int wx, int wy, int& ox, int& oy) {
            int ww = 0, wh = 0, ow = 0, oh = 0;
            SDL_GetWindowSize(win, &ww, &wh);
            output_size(ow, oh);
            ox = sh::window_to_output(wx, ww, ow);
            oy = sh::window_to_output(wy, wh, oh);
        };
        auto pointer_down = [&](int64_t id, int ox, int oy) {
            if (lay.mode != sh::Mode::Full) return;
            if (ps.down(lay, id, ox, oy)) hints_on = !hints_on;
        };
        auto pointer_move = [&](int64_t id, int ox, int oy) {
            if (lay.mode == sh::Mode::Full) ps.move(lay, id, ox, oy);
        };
        switch (ev.type) {
            case SDL_QUIT:
                running = false;
                break;
            case SDL_APP_WILLENTERBACKGROUND:
                lifecycle_background();
                break;
            case SDL_APP_DIDENTERFOREGROUND:
                lifecycle_foreground();
                break;
            case SDL_APP_TERMINATING:
                save_now();
                running = false;
                break;
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                    input.key_bits = 0;
                    input.k_lx_neg = input.k_lx_pos = input.k_ly_neg = input.k_ly_pos = false;
                    input.k_rx_neg = input.k_rx_pos = input.k_ry_neg = input.k_ry_pos = false;
                    ps.clear();
                    // A lost focus pauses the game and writes the save (coming back does not resume: the player does). Only where there is a window
                    // system to lose it to: on the handhelds' own video drivers a focus event is false, and a pause by it would stop a game for nothing.
                    // While the window opens the focus comes and goes (SDL 2.32 reports a loss before the first tick, also with its dummy driver): the
                    // first fifth of a second does not count, else a game could stand paused before it has begun.
                    if (focus_pause && total_ticks >= kFocusSettleTicks && messages_on && !current.is_bootloader && !mscreen.active()) show_pause();
                }
                switch (ev.window.event) {
                    case SDL_WINDOWEVENT_HIDDEN:
                    case SDL_WINDOWEVENT_MINIMIZED:
                        was_hidden = true;
                        break;
                    case SDL_WINDOWEVENT_SHOWN:
                    case SDL_WINDOWEVENT_RESTORED:
                        if (was_hidden) model.forgive("visible");
                        was_hidden = false;
                        exposed = true;
                        break;
                    case SDL_WINDOWEVENT_EXPOSED:
                    case SDL_WINDOWEVENT_SIZE_CHANGED:
                        exposed = true;
                        break;
                    default:
                        break;
                }
                break;
            case SDL_KEYDOWN:
                if (!ev.key.repeat) {
                    if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
                        running = false;
                    } else if (ev.key.keysym.scancode == SDL_SCANCODE_F1) {
                        request_menu_return = true;
                    } else if (ev.key.keysym.scancode == SDL_SCANCODE_P) {
                        request_pause = true;
                    } else if (ev.key.keysym.scancode == SDL_SCANCODE_F2) {
                        if (msg_kind == 2) { hide_message(); show_settings(0); }
                        else if (msg_kind == 0) { show_settings(0); }
                    } else if (ev.key.keysym.scancode == SDL_SCANCODE_F11) {
                        Uint32 f = SDL_GetWindowFlags(win);
                        const bool now_fs = (f & SDL_WINDOW_FULLSCREEN_DESKTOP) == 0;
                        SDL_SetWindowFullscreen(win, now_fs ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                        is_fullscreen = now_fs;
                        update_cursor();
                    } else if (ev.key.keysym.scancode == SDL_SCANCODE_F3) {
                        cycle_look();
                    } else if (halo_ab && ev.key.keysym.scancode == SDL_SCANCODE_F4) {
                        toggle_halo();
                    } else if (ev.key.keysym.scancode == SDL_SCANCODE_M) {
                        if (synth.sched) {
                            synth.sched->muted.store(!synth.sched->muted.load(std::memory_order_relaxed),
                                                     std::memory_order_relaxed);
                        }
                    } else {
                        input.handle_key(ev.key.keysym.scancode, true);
                    }
                }
                break;
            case SDL_KEYUP:
                input.handle_key(ev.key.keysym.scancode, false);
                break;
            case SDL_CONTROLLERDEVICEADDED:
                if (!input.controller) input.open_first_pad();
                break;
            case SDL_JOYDEVICEADDED:
                if (!input.controller && !input.joystick) input.open_first_pad();
                break;
            case SDL_CONTROLLERDEVICEREMOVED: {
                SDL_Joystick* cur = input.controller ? SDL_GameControllerGetJoystick(input.controller) : input.joystick;
                if (!cur || ev.cdevice.which == SDL_JoystickInstanceID(cur)) input.open_first_pad();
                break;
            }
            case SDL_JOYDEVICEREMOVED: {
                SDL_Joystick* cur = input.controller ? SDL_GameControllerGetJoystick(input.controller) : input.joystick;
                if (!cur || ev.jdevice.which == SDL_JoystickInstanceID(cur)) input.open_first_pad();
                break;
            }
            case SDL_MOUSEBUTTONDOWN:
                if (ev.button.which != SDL_TOUCH_MOUSEID && ev.button.button == SDL_BUTTON_LEFT) {
                    int ox, oy;
                    out_pos(ev.button.x, ev.button.y, ox, oy);
                    pointer_down(-1, ox, oy);
                }
                break;
            case SDL_MOUSEBUTTONUP:
                if (ev.button.which != SDL_TOUCH_MOUSEID && ev.button.button == SDL_BUTTON_LEFT) ps.up(-1);
                break;
            case SDL_MOUSEMOTION:
                if (ev.motion.which != SDL_TOUCH_MOUSEID) {
                    input.saw_mouse = true;
                    if ((ev.motion.state & SDL_BUTTON_LMASK) == 0) {
                        ps.up(-1);  // the button went up outside the window; motion alone never presses
                    } else {
                        int ox, oy;
                        out_pos(ev.motion.x, ev.motion.y, ox, oy);
                        pointer_move(-1, ox, oy);
                    }
                }
                break;
            case SDL_FINGERDOWN:
            case SDL_FINGERMOTION:
            case SDL_FINGERUP: {
                input.saw_touch = true;
#if SDL_VERSION_ATLEAST(2, 0, 10)
                // Only direct touch screens: a laptop trackpad reports indirect fingers with pad-normalised coordinates.
                if (SDL_GetTouchDeviceType(ev.tfinger.touchId) != SDL_TOUCH_DEVICE_DIRECT) break;
#endif
                const int64_t id = int64_t(ev.tfinger.fingerId);
                if (ev.type == SDL_FINGERUP) {
                    ps.up(id);
                    break;
                }
                int ow = 0, oh = 0;
                output_size(ow, oh);
                if (ow <= 0 || oh <= 0) break;
                const int ox = std::clamp(int(ev.tfinger.x * float(ow)), 0, ow - 1);
                const int oy = std::clamp(int(ev.tfinger.y * float(oh)), 0, oh - 1);
                if (ev.type == SDL_FINGERDOWN) pointer_down(id, ox, oy);
                else pointer_move(id, ox, oy);
                break;
            }
            default:
                break;
        }
    };

    // Lay the window out before the first tick so scripted pointer events at tick 0 hit the real controls.
    {
        int ow = 0, oh = 0;
        output_size(ow, oh);
        if (ow > 0 && oh > 0) relayout(ow, oh);
    }

    ember::lt_event("relayout_done");
    int shown_ladder_level = 0;
    // EMBER_POCKET_PERF=1: PERF per wall second and PERF_SUMMARY per minute and at exit, on stderr.
    const char* perf_env = std::getenv("EMBER_POCKET_PERF");
    const bool perf_on = perf_env && std::strcmp(perf_env, "1") == 0;
    PerfStats perf;
    int perf_sec = 0;
    auto perf_now_ms = []() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    double perf_last_ms = perf_on ? perf_now_ms() : 0.0, f_draw_ms = 0.0, f_present_ms = 0.0;
    double backlog_peak_ms = 0.0;   // the largest backlog seen this second, measured BEFORE the D7 clamp drops it
    int perf_skips = 0;             // the pictures the shaders' run time limit left out (ShaderGl counts them from the start of the cart)
    auto perf_frame = [&](int steps) {
        if (!perf_on) return;
        perf.add_frame(steps, f_draw_ms, f_present_ms);
        { const int now = use_gl ? glp.sg.pace_skipped() : 0; perf.skipped += now >= perf_skips ? now - perf_skips : now; perf_skips = now; }
        const double t = perf_now_ms();
        if (t - perf_last_ms < 1000.0) return;
        perf_last_ms = t;
        ++perf_sec;
        std::fprintf(stderr, "%s\n", perf.take_second(perf_sec, backlog_peak_ms, perf_backend_name(ec_stat(16), ec_stat(19)).c_str()).c_str());
        if (ec_vox_info(13)) std::fprintf(stderr, "FLOW t=%d looks=%d waves=%d wrote=%d states=%d basins=%d ticks=%d all_ms=%.2f worst_ms=%.2f\n", perf_sec, ec_vox_info(14), ec_vox_info(15), ec_vox_info(16), ec_vox_info(17), ec_vox_info(18), ec_vox_info(19), ec_vox_info(20) / 1000.0, ec_vox_info(21) / 1000.0);   // the liquids that run
        std::fprintf(stderr, "LAND t=%d worst_step_ms=%.2f\n", perf_sec, ec_vox_info(10) / 1000.0);   // the land work of the worst tick of this second (making pieces, apart from the cart and the upload)
        if (ec_far_info(0)) std::fprintf(stderr, "FAR t=%d ok_coarse=%d ok_exact=%d worst_step_ms=%.2f\n", perf_sec, ec_far_info(2), ec_far_info(3), ec_far_info(6) / 1000.0);   // the far map: how far it is filled (cells round the eye) and the far work of the worst tick of this second
        backlog_peak_ms = 0.0;
        if (perf_sec % 60 == 0) std::fprintf(stderr, "%s\n", perf.take_summary(perf_sec, perf_backend_name(ec_stat(16), ec_stat(19)).c_str()).c_str());
    };
    while (running && !g_quit_requested) {
        if (opt.explicit_ticks && total_ticks >= opt.ticks) break;
        { static bool once = false; ember::lt_event_once("loop_top", once); }

        // The loop time the ladder sees: taken at the top of the iteration (rAF's timestamp).
        const double t_top_ms = double(SDL_GetPerformanceCounter()) * 1000.0 / freq;
        turn_top_s = t_top_ms / 1000.0;
        turn_wait_s = turn_chip_s = 0.0;
        msink.drew = false;
        border_changed = false;
        relaid = false;
        exposed = false;
        request_menu_return = false;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) handle_event(ev);
        if (use_gl && !gl_dead && gl_lost()) recover_gl("the driver reported it");
        if (gl_dead) { exit_code = 3; break; }

        const uint64_t now = SDL_GetPerformanceCounter();
        double dt = double(now - prev_counter) / freq;
        prev_counter = now;
        if (fixed_step) dt = (++fixed_turn % kFixedTurnsPerTick == 0) ? tick_sec : 0.0;   // tests (EMBER_POCKET_FIXED_STEP=1 with --ticks): a tick in every 16th turn of the loop and none in between, whatever the machine's load
        else if (dt > 0.5) { dt = 0.0; model.forgive("gap"); overlap.reset(); }   // the system slept (a closed lid, SIGSTOP) or the program stood still: the game goes on from where it was, no catch-up
        if (dt > 0.1) dt = 0.1;
        accum += dt;

        int steps = 0;
        bool borrowed = false;
        if (overlap_pending && accum < tick_sec) {   // the GPU is drawing the last frame: run the next tick now instead of waiting for it
            accum += tick_sec;
            borrowed = true;
        }
        while (accum >= tick_sec && steps < 4 && running && !g_quit_requested) {
            if (opt.explicit_ticks && total_ticks >= opt.ticks) {
                running = false;
                break;
            }
            accum -= tick_sec;
            ++steps;

            auto sit = script.find(total_ticks);
            if (sit != script.end()) scripted = sit->second;

            // --pointer-script: synthetic left-mouse events through the same handler, before this tick's buttons.
            for (; next_pointer_event < pointer_events.size() && pointer_events[next_pointer_event].tick <= total_ticks;
                 ++next_pointer_event) {
                const PointerEvent& pe = pointer_events[next_pointer_event];
                SDL_Event se;
                std::memset(&se, 0, sizeof(se));
                if (pe.kind == 'm') {
                    se.type = SDL_MOUSEMOTION;
                    se.motion.state = SDL_BUTTON_LMASK;
                    se.motion.x = pe.x;
                    se.motion.y = pe.y;
                } else {
                    se.type = pe.kind == 'd' ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
                    se.button.button = SDL_BUTTON_LEFT;
                    se.button.state = pe.kind == 'd' ? SDL_PRESSED : SDL_RELEASED;
                    se.button.x = pe.x;
                    se.button.y = pe.y;
                }
                handle_event(se);
            }

            for (; next_life_event < life_events.size() && life_events[next_life_event].tick <= total_ticks; ++next_life_event) {
                SDL_Event le;
                std::memset(&le, 0, sizeof(le));
                le.type = life_events[next_life_event].type;
                if (le.type == SDL_KEYDOWN) le.key.keysym.scancode = SDL_Scancode(life_events[next_life_event].win);
                if (le.type == SDL_WINDOWEVENT) { le.window.event = Uint8(life_events[next_life_event].win); le.window.windowID = SDL_GetWindowID(win); }
                handle_event(le);
            }

            if (watcher.active() && (!mscreen.active() || msg_kind == 1 || msg_kind == 5) && current.script_path == watcher.path() &&
                watcher.poll(int64_t(SDL_GetTicks()), opt.watch_ms)) do_swap();
            if (pending_msg.set && !mscreen.active()) {
                pending_msg.set = false;
                show_message(pending_msg.m, std::move(pending_msg.cb), 3);
            }
            if (std::find(test_lose_ticks.begin(), test_lose_ticks.end(), int(total_ticks)) != test_lose_ticks.end()) { if (use_gl) recover_gl("test"); else ec_shade_forget(); }
            if (opt.test_message_tick >= 0 && total_ticks == opt.test_message_tick) {
                // The example of the interface (the shader system's message): ids from kMsgUserBase up come back to the caller's function.
                Message m;
                m.title = "NO GRAPHICS";
                m.add("This game is drawn without its graphics.");
                m.add("Try again with the graphics on?", Tone::Dim);
                m.choices = {{"TRY AGAIN", kMsgUserBase}, {"CARRY ON", kMsgUserBase + 1}};
                m.cancel_id = kMsgUserBase + 1;
                post_message(m, [&](int id) { std::printf("MESSAGE choice=%d\n", id); std::fflush(stdout); });
            }

            // Raw buttons (what the pressed art shows) vs the cart's buttons, which add MENU's chord outside the bootloader.
            input.log_tick();
            const PadFrame padf = input.poll_pad();
            const PadFrame keyf = input.poll_keys();
            PadFrame frame;
            frame.bits = padf.bits | keyf.bits | scripted.mask;
            for (int i = 0; i < 4; ++i) frame.axes[i] = std::clamp(padf.axes[i] + keyf.axes[i] + scripted.axes[i], -127, 127);
            const int raw_buttons = frame.bits | ps.game_bits() | ps.take_latched();
            const int buttons = raw_buttons | ((ps.menu_held() && !current.is_bootloader) ? kBtnMenuChord : 0);
            if (lay.kind == sh::ShellKind::Plus) {
                for (int i = 0; i < 4; ++i) frame.axes[i] = std::clamp(frame.axes[i] + ps.axis(i), -127, 127);
            }
            last_buttons = raw_buttons & (lay.kind == sh::ShellKind::Plus ? 0xFFFFF : 0xFF);
            held_mask &= raw_buttons;
            const bool chord_held = ((buttons & kBtnMenuChord) == kBtnMenuChord) || input.poll_guide();
            if (wait_chord_release) {
                if (!chord_held && (buttons & kBtnMenuChord) == 0) {
                    wait_chord_release = false;
                }
                chord_ticks = 0;
            } else if (chord_held) {
                ++chord_ticks;
                if (chord_ticks == kChordHoldTicks) request_menu_return = true;
            } else {
                // let go before the hold was complete: a tap of the chord (Select+Start, Guide or the MENU button) is the pause
                if (chord_ticks > 0 && chord_ticks < kChordHoldTicks) request_pause = true;
                chord_ticks = 0;
            }

            // A message screen is up: the game does not tick, the pad works the screen. A tap of the chord or the pause key while
            // the pause screen shows is "resume".
            if (request_pause) {
                request_pause = false;
                if (msg_kind == 2) answer_message(kMsgResume);
                else show_pause();
            }
            // SELECT alone, let go, on the pause screen opens the settings (a press that was part of the Select+Start chord does not: the chord is
            // the pause key, and thumbs rarely land together).
            {
                const bool sel = (raw_buttons & kBtnSelect) != 0;
                if (sel && (raw_buttons & kBtnStart)) select_with_start = true;
                if (!sel && select_was_down) {
                    const bool clean = !select_with_start;
                    select_with_start = false;
                    if (clean && msg_kind == 2 && !request_menu_return && !request_pause) { hide_message(); show_settings(0); }
                }
                select_was_down = sel;
            }
            if (mscreen.active() && !request_menu_return) {
                const int id = mscreen.step(raw_buttons & 0xFF & ~kBtnMenuChord);
                if (msg_kind == 4 && mscreen.active()) {   // Left and Right change the row at once
                    int row = 0;
                    if (const int d = mscreen.take_adjust(&row)) {
                        apply_setting(row, d);
                        std::string label, value;
                        ember::pocket::settings_row_text(settings_view(), row, label, value);
                        mscreen.set_row(row, label, value);
                    }
                }
                if (id != kMsgNone) answer_message(id);
                if (mscreen.take_changed()) model.mark_dirty();
                if (!request_menu_return) {
                    ++total_ticks;
                    ++overlay_ticks;
                    continue;
                }
            }

            if (request_menu_return) {
                request_menu_return = false;
                hide_message();
                chord_ticks = 0;
                wait_chord_release = true;
                { ember::linux_save::blob_host().leave([] { ec_tick_ex(0, 0, 0, 0, 0); }); }
                if (saves_to_write(true)) { save_cart_saves(opt.saves_dir, current); if (status) status->note_save(); }
                if (current.is_bootloader) {
                    running = false;
                    break;
                }
                CartSource boot;
                if (resolve_bootloader_cart(opt.scripts_dir, market.install_dir(), boot, opt.quiet) && boot.is_bootloader) {
                    synth.clear_voices();
                    if (load_cart_with_watchdog(boot, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
                        current = std::move(boot);
                        cart_loaded();
                    } else {
                        exit_code = 2;
                        running = false;
                    }
                } else {
                    running = false;
                }
                ++total_ticks;
                break;
            }

            // Mask the reserved Select+Start chord (and any held chord buttons right after a
            // bootloader return) so holding Select+Start never triggers START/launch in the menu.
            int cart_buttons = (wait_chord_release || chord_held)
                ? (buttons & ~kBtnMenuChord)
                : buttons;
            cart_buttons &= ~held_mask;
            {   // L1 + R1 on the pad: the screen-look chord (5.4); the cart does not see the shoulders once it fires
                bool cycle = false;
                cart_buttons = look_chord.filter(padf.bits, cart_buttons, &cycle);
                if (cycle) cycle_look();
            }
            if (halo_ab) {
                const int l2 = (padf.bits & kPadL2) != 0;
                if (l2 && !halo_prev_l2) toggle_halo();
                halo_prev_l2 = l2;
            }

            const double perf_t0 = perf_on ? perf_now_ms() : 0.0;
            ec_set_pad_caps(input.pad_caps());
            const double tk0 = draw_trace ? tnow() : 0.0;
            if (use_gl && !mscreen.active() && glp.sg.ready() && !shade_off && ec_shader_count() > 0) ec_shade_host(1);   // before() keeps its picture on the chip: the core must not work it out
            const int trc = ec_tick_ex(cart_buttons & 0xFFFFF, frame.axes[0], frame.axes[1], frame.axes[2], frame.axes[3]);
            { static bool once = false; ember::lt_event_once("first_tick_done", once); }
            if (draw_trace) { const double tk = tnow() - tk0; dtr.tick += tk; dtr.tick_max = std::max(dtr.tick_max, tk); ++dtr.ticks; }
            ember::linux_save::blob_host().poll();
            if (perf_on) { perf.add_tick(perf_now_ms() - perf_t0, ec_stat(1)); perf.add_vox(ec_stat(18) / 1000.0); }
            flush_console_log(opt.quiet);
            // a cart that reads before() needs the picture of EVERY tick on the chip: a tick that is followed by another before the frame is drawn is drawn now
            if (trc == 0 && use_gl && !mscreen.active() && ec_shade_each_tick() != 0 && accum >= tick_sec && steps < 4 && !shade_off) shade_gpu_frame(ec_display(), true);
            // the fills of ticks wait for a drawn frame (the cap is 8): a window that nobody looks at (hidden, minimised, a driver that does not pace) must not change the simulation, so
            // half a cap of fills waiting is made now, picture or not
            else if (trc == 0 && use_gl && !mscreen.active() && !shade_off && glp.sg.ready() && ec_shade_fill_count() >= 4) shade_gpu_frame(ec_display(), true);
            if (!opt.no_audio) {
                synth.queue_events(ec_audio_ptr(), ec_audio_count(), ec_audio_music(), total_ticks - overlay_ticks,
                                   int(std::clamp(accum / tick_sec, 0.0, 8.0)));
            }
            if (saves_to_write(trc != 0)) {
                { save_cart_saves(opt.saves_dir, current); if (status) status->note_save(); }
            }
            if (trc != 0) {
                if (watchdog_armed && current.is_bootloader && current.from_disk_override) {
                    quarantine_bootloader_override(current.override_dir, current.override_path, opt.quiet);
                    watchdog_armed = false;
                    CartSource fallback;
                    if (find_embedded_cart("launcher", fallback) || find_embedded_cart("bootloader", fallback)) {
                        synth.clear_voices();
                        if (load_cart_into_core(fallback, opt.saves_dir, opt.quiet, &market)) {
                            current = std::move(fallback);
                            cart_loaded();
                            ++total_ticks;
                            continue;
                        }
                    }
                }
                if (trap_report_due(std::string(ec_diag_ptr() ? ec_diag_ptr() : "", size_t(std::max(0, ec_diag_len())))))
                    std::fprintf(stderr, "trap in cart '%s': %s\n", current.id.c_str(), diag_in_files(current).c_str());
                if (opt.explicit_ticks && !messages_on) {
                    exit_code = 70;
                    running = false;
                    break;
                }
                if (messages_on && trc == 1 && ec_stat(12) != 0) show_stop();   // a real trap (not a cart without a tick function): the player is told
            } else {
                jit_guard().tick_clean();   // only a tick that returned 0 counts toward the 300 clean ticks
                if (watchdog_armed) clear_bootloader_watchdog(current, watchdog_armed);
            }

            market.poll();
            if (market.take_bootloader_reload()) {
                CartSource next_boot;
                if (resolve_bootloader_cart(opt.scripts_dir, market.install_dir(), next_boot, opt.quiet)) {
                    synth.clear_voices();
                    if (load_cart_with_watchdog(next_boot, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
                        current = std::move(next_boot);
                        cart_loaded();
                    } else {
                        back_to_launcher(next_boot);
                    }
                }
            }

            if (ec_has_pending_launch() && cart_launch_due(current.is_bootloader, total_ticks)) {
                char name_buf[128] = {};
                const int idx = ec_take_pending_launch(name_buf, int(sizeof(name_buf)));
                if (idx >= 0) {
                    { ember::linux_save::blob_host().leave([] { ec_tick_ex(0, 0, 0, 0, 0); }); }
                if (saves_to_write(true)) { save_cart_saves(opt.saves_dir, current); if (status) status->note_save(); }
                    CartSource next;
                    if (find_scripts_dir_file(opt.scripts_dir, name_buf, next) ||
                        (!market.install_dir().empty() && market.install_dir() != opt.scripts_dir &&
                         find_scripts_dir_file(market.install_dir(), name_buf, next)) ||
                        find_catalog_cart_by_index(idx, next) ||
                        resolve_cart_request(name_buf, opt.scripts_dir, market.install_dir(), next, opt.quiet)) {
                        ++launch_count;
                        if (!opt.quiet) {
                            std::printf("LAUNCH t=%d target=%s idx=%d\n", total_ticks, next.id.c_str(), idx);
                        }
                        synth.clear_voices();
                        if (load_cart_with_watchdog(next, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
                            current = std::move(next);
                            cart_loaded();
                        } else {
                            back_to_launcher(next);
                        }
                    }
                }
                cart_launch_over();
            }
            ++total_ticks;
        }
        if (borrowed) accum -= tick_sec;   // paid back below: the swap's wait (or a sleep) brings the clock level again
        double swap_ms = 0.0;
        vox_sent = false;
        if (overlap_pending && steps > 0) world_early();
        if (overlap_pending) {   // show the frame the GPU was working on (this waits for it)
            overlap_pending = false;
            const uint64_t s0 = SDL_GetPerformanceCounter();
            // The chip's rest: waited for here (the swap would wait for it anyway), so that it is known how long it was. Asked without a wait, a light game whose tick is
            // shorter than the chip's few milliseconds never looked as if it had room, and the overlap, once on, stayed on with its tick of input delay (measured on the handheld).
            glp.sg.pace_poll();   // from here the host waits for the chip
            const bool chip_done = glp.dg.begun_done(ember::pocket::OverlapSwitch::kChipWaitSeconds);
            turn_chip_s = ember::pocket::OverlapSwitch::chip_rest_s(chip_done, double(SDL_GetPerformanceCounter() - begun_at) / freq);
            glp.swap();
            { static bool once = false; ember::lt_event_once("first_swap_overlap", once); }
            glp.sg.pace_leave();
            const uint64_t s1 = SDL_GetPerformanceCounter();
            overlap.swapped(double(s1) / freq, double(s1 - s0) / freq);
            turn_wait_s += double(s1 - s0) / freq;
            swap_ms = double(s1 - s0) * 1000.0 / freq;
            double dd = double(s1 - prev_counter) / freq;
            if (dd > 0.1) dd = 0.1;
            prev_counter = s1;
            accum += dd;
            if (accum < -tick_sec) accum = -tick_sec;
            if (accum < -0.0002) { std::this_thread::sleep_for(std::chrono::duration<double>(-accum)); turn_wait_s += -accum; }   // ahead of the clock: wait for the tick's own time
        }
        // D7: drop the catch-up backlog beyond one tick. At most 4 ticks run per frame and dt is capped at 0.1 s, but the rest of a
        // long frame's time stayed in `accum` and replayed (with audio queued for it) as fast-forward ticks after the cart recovered.
        backlog_peak_ms = std::max(backlog_peak_ms, accum * 1000.0);
        clamp_backlog(accum, tick_sec);
        model.clock(steps);   // the cart frames run this turn (also 0): the clock of Calm's colour guard, before any draw() below
        const double perf_draw0 = perf_on ? perf_now_ms() : 0.0;
        if (steps > 0) ++speed_pics;
        {   // once a second: the number of pictures; the line on stdout says it where the corner cannot
            const uint64_t tn = SDL_GetPerformanceCounter();
            if (double(tn - speed_t0) / freq >= 1.0) {
                const double secs = double(tn - speed_t0) / freq;
                const int fps = int(double(speed_pics) / secs + 0.5);
                speed_t0 = tn;
                speed_pics = 0;
                if (speed_now) {
                    const std::string t = std::to_string(fps) + " FPS";
                    if (t != speed_text) { speed_text = t; model.mark_dirty(); }
                    if (!opt.quiet) { std::printf("SPEED pictures=%d\n", fps); std::fflush(stdout); }
                }
            }
        }
        f_draw_ms = f_present_ms = 0.0;

        int out_w = init_w, out_h = init_h;
        output_size(out_w, out_h);
        if (out_w <= 0 || out_h <= 0) {  // minimised: skip the frame
            if (steps == 0) SDL_Delay(1);
            continue;
        }
        if (!use_gl) {
            if (calm_now) {   // Calm: the model slews the shown level and limits flashes; the flat picture follows it
                sync_palette();
                const uint8_t* d = ec_display();
                if (cur_fb()) model.draw(cur_fb(), cur_level(d), cur_plane(d));
            }
            fill_flat(rgba.data());
            SDL_UpdateTexture(tex, nullptr, rgba.data(), fb_w * int(sizeof(uint32_t)));
        }
        if (out_w != lay_w || out_h != lay_h) relayout(out_w, out_h);
        const bool menu_now = ps.menu_held();
        bool axes_changed = false;
        if (lay.kind == sh::ShellKind::Plus) {
            for (int i = 0; i < 4; ++i) if (border_state.axes[i] != ps.axis(i)) axes_changed = true;
        }
        if (has_border() && lay.mode == sh::Mode::Full &&
            (border_state.pressed_bits != last_buttons || border_state.menu_down != menu_now || border_state.hints_on != hints_on || axes_changed)) {
            border_state.pressed_bits = last_buttons;
            border_state.menu_down = menu_now;
            border_state.hints_on = hints_on;
            if (lay.kind == sh::ShellKind::Plus) ps.stick_axes_out(border_state.axes);
            sh::Canvas cv = sh::make_canvas(border_buf.data(), lay_w, lay_h);
            sh::draw_border_region(lay, sh::spec::kPaletteDark, border_state, cv, lay.controls);
            const sh::IRect& c = lay.controls;
            if (c.x0 < c.x1 && c.y0 < c.y1) {
                if (use_gl) {
                    glp.dg.update_border_rect(border_buf.data(), lay_w, c.x0, c.y0, c.x1, c.y1);
                    border_changed = true;
                } else {
                    SDL_Rect r{c.x0, c.y0, c.x1 - c.x0, c.y1 - c.y0};
                    SDL_UpdateTexture(tex_border, &r, border_buf.data() + size_t(c.y0) * size_t(lay_w) + size_t(c.x0),
                                      lay_w * int(sizeof(uint32_t)));
                }
            }
        }
        if (status && lay.bar && has_border()) {   // one atomic load; a small copy and upload only when the worker redrew the row
            sh::IRect d;
            if (status->take(border_buf.data(), lay_w, lay_h, d)) {
                if (status_trace) std::fprintf(stderr, "STATUS upload %d,%d,%d,%d\n", d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0);
                if (use_gl) {
                    glp.dg.update_border_rect(border_buf.data(), lay_w, d.x0, d.y0, d.x1, d.y1);
                    border_changed = true;
                } else {
                    SDL_Rect r{d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0};
                    SDL_UpdateTexture(tex_border, &r, border_buf.data() + size_t(d.y0) * size_t(lay_w) + size_t(d.x0), lay_w * int(sizeof(uint32_t)));
                }
            }
        }
        if (!use_gl) {
            const double perf_p0 = perf_on ? perf_now_ms() : 0.0;
            f_draw_ms = perf_on ? perf_p0 - perf_draw0 : 0.0;
            render_frame(true);
            if (perf_on) f_present_ms = perf_now_ms() - perf_p0;
            perf_frame(steps);
            if (steps == 0) SDL_Delay(1);
            continue;
        }

        // ---- GL: draw the model's frame when something changed, present when anything did ----
        sync_palette();
        {
            const uint8_t* d = ec_display();
            const double ts0 = draw_trace ? tnow() : 0.0;
            const bool shaded = use_gl && !mscreen.active() && shade_gpu_frame(d);
            const double ts1 = draw_trace ? tnow() : 0.0;
            if (!shaded) {
                const uint8_t* fbp = cur_fb();
                // F1b: only a tick changes the game's picture, so a turn without one has nothing new to compare (the palette, look, size and the like mark the model)
                if (fbp && !(steps == 0 && model.idle_ok())) model.draw(fbp, cur_level(d), cur_plane(d));
            }
            if (draw_trace) {
                dtr.shade += ts1 - ts0; dtr.model += tnow() - ts1; ++dtr.frames;
                static double last_frame_t = 0; const double nowt = tnow();
                if (last_frame_t > 0) dtr.frame_max = std::max(dtr.frame_max, nowt - last_frame_t);
                last_frame_t = nowt;
                // EMBER_DRAW_TRACE=2: a line every 15 frames, for the first 1500 frames of a cart (the dip after loading); the cart's tick, the picture's parts, the frame gap
                static const bool fine = std::getenv("EMBER_DRAW_TRACE") && std::getenv("EMBER_DRAW_TRACE")[0] == '2';
                static int fine_frames = 0;
                if (fine && fine_frames < 1500 && dtr.frames >= 15) {
                    const double n = double(dtr.frames);
                    std::fprintf(stderr, "DRAWFINE f=%d tick=%.2f/%.2f vox_frame=%.2f render=%.2f model_draw=%.2f post=%.2f gap_max=%.1f upload_calls=%.1f upload_bytes=%.0f copy_ready=%d fused=%lld\n", fine_frames + dtr.frames,
                                 dtr.ticks ? dtr.tick / dtr.ticks : 0.0, dtr.tick_max, dtr.vox / n, dtr.render / n, dtr.model / n, dtr.post / n, dtr.frame_max, double(dtr.up_calls) / n, double(dtr.up_bytes) / n, ec_vox_info(0) ? ec_vox_info(8) : -1, glp.sg.fused_frames());
                    fine_frames += dtr.frames;
                    dtr = DrawTrace();
                }
                if (dtr.frames >= 120) {
                    const double n = double(dtr.frames);
                    std::fprintf(stderr, "DRAWTRACE tick=%.2f/%.2f gap_max=%.1f shade_frame=%.2f (pre=%.2f vox_frame=%.2f render=%.2f post=%.2f [ec_framebuffer=%.2f model.draw=%.2f]) model_draw=%.2f upload_calls=%.2f upload_bytes=%.0f per frame fused=%lld\n", dtr.ticks ? dtr.tick / dtr.ticks : 0.0, dtr.tick_max, dtr.frame_max, dtr.shade / n, dtr.pre / n, dtr.vox / n, dtr.render / n, dtr.post / n, dtr.fbp / n, dtr.mdraw / n, dtr.model / n, double(dtr.up_calls) / n, double(dtr.up_bytes) / n, glp.sg.fused_frames());
                    dtr = DrawTrace();
                }
            }
        }
        bool present_now = msink.drew || border_changed || relaid || exposed;
        // The ladder's frame interval: only iterations that ran a tick, so it is a frame period as rAF's is.
        // EMBER_DISPLAY_LADDER=off (tests that compare two windows): a busy machine must not get a simpler glow in one of them.
        static const bool ladder_off = [] { const char* e = std::getenv("EMBER_DISPLAY_LADDER"); return e && std::string(e) == "off"; }();
        if (steps > 0 && !ladder_off && held_display_level < 0) model.frame(t_top_ms, present_now);
        present_now = present_now || msink.drew;   // a ladder step redraws the picture
        if (perf_on) f_draw_ms = perf_now_ms() - perf_draw0;
        if (present_now) {
            const double perf_p0 = perf_on ? perf_now_ms() : 0.0;
            present_gl(true);
            if (perf_on) f_present_ms = perf_now_ms() - perf_p0;
        }
        if (perf_on) f_present_ms += swap_ms;
        {
            const double now_s = double(SDL_GetPerformanceCounter()) / freq;
            if (!panel_logged && !opt.quiet && overlap.measured()) {
                panel_logged = true;
                std::printf("DISPLAY panel named_hz=%.1f measured_hz=%.2f\n", overlap.named_hz(), overlap.panel_hz());
                std::fflush(stdout);
            }
            if (overlap.turn(steps, now_s, std::max(0.0, now_s - turn_top_s - turn_wait_s) + turn_chip_s) && !opt.quiet) {
                std::printf("DISPLAY overlap=%s panel_hz=%.2f\n", overlap.on() ? "on" : "off", overlap.panel_hz());
                std::fflush(stdout);
            }
        }
        perf_frame(steps);
        {
            const int lv = model.ladder_level();
            if (lv != shown_ladder_level) {
                shown_ladder_level = lv;
                if (!opt.quiet) {
                    const ember::display::LadderStatus st = model.ladder_status();
                    std::printf("DISPLAY ladder level=%d state=%s mean=%.2f F=%.2f\n", st.level, st.state.c_str(), st.mean, st.F);
                    std::fflush(stdout);
                }
            }
        }
        if (steps == 0 && !present_now) {
            // Nothing ticked and nothing to show: sleep to the next tick deadline instead of polling.
            // Sleep to the deadline of the next tick in one go (it was 1 to 8 ms at a time, about 3.5 turns a tick): the turns in between draw nothing and
            // tick nothing, and events are read at the top of the turn that ticks. 0.1 to 0.2 ms a frame (plan_ARM_SPEED.md open question 3).
            const double rest = tick_sec - accum;
            if (rest > 0.0002) std::this_thread::sleep_for(std::chrono::duration<double>(rest));
        } else if (!overlap_pending && !fixed_step && running) {
            // The picture is out (or needed none) and the next tick is not due: wait for it here. The turn that would find this out first asks the system for events, the pads for their
            // state and the driver for its health, and the turn that ticks asks it all again: on the handheld 0.1 ms of the processor for each picture.
            const double rest = tick_sec - accum - double(SDL_GetPerformanceCounter() - prev_counter) / freq;
            if (rest > 0.0002) std::this_thread::sleep_for(std::chrono::duration<double>(rest));
        }
    }

    // What the GPU drew in the last frame (the dumps below are the core's CPU picture, which for a shader the CPU cannot draw is not it): its
    // colour and light plane are read back once and summarised on one line; EMBER_DUMP_SHADER_PPM=file also writes the colours as a PPM (160x144).
    if (use_gl && shade_active && !opt.quiet) {
        std::vector<uint8_t> gi(160 * 144), gl(160 * 144);
        if (glp.sg.read_back(gi.data(), gl.data())) {
            uint32_t h = 2166136261u; double ls = 0; int hist[16] = {0};
            for (size_t i = 0; i < gi.size(); ++i) { h = (h ^ gi[i]) * 16777619u; ls += std::min<int>(100, gl[i]); ++hist[gi[i] & 15]; }
            std::printf("SHADER_FRAME colour_fnv=%08x light_mean=%.1f hist=", h, ls / double(gi.size()));
            for (int c = 0; c < 16; ++c) std::printf("%s%d", c ? "," : "", hist[c]);
            std::printf("\n");
            if (const char* dp = std::getenv("EMBER_DUMP_SHADER_PPM")) {
                if (std::FILE* f = std::fopen(dp, "wb")) {
                    if (const uint8_t* pal = ec_palette_rgba()) {
                        std::fprintf(f, "P6\n160 144\n255\n");
                        for (size_t i = 0; i < gi.size(); ++i) { const int c = gi[i] & 15; std::fputc(pal[c * 4], f); std::fputc(pal[c * 4 + 1], f); std::fputc(pal[c * 4 + 2], f); }
                    }
                    std::fclose(f);
                }
            }
        }
    }
    // From here the dumps and the DONE hash read the core's own (CPU) picture, which is the same picture the GPU drew.
    // EMBER_DUMP_WINDOW_GPU=1 keeps the GPU's shader pictures for --dump-window-ppm (a cart the CPU cannot draw, the block world, is then seen).
    if (use_gl && shade_active && !std::getenv("EMBER_DUMP_WINDOW_GPU")) { ec_shade_host(0); glp.dg.set_override(0, 0); shade_active = false; model.invalidate(); }
    if (perf_on) std::fprintf(stderr, "%s\n", perf.take_summary(perf_sec, perf_backend_name(ec_stat(16), ec_stat(19)).c_str()).c_str());
    if (perf_on) std::fprintf(stderr, "SUN_MS mean=%.3f\n", ec_sun_ms());
    { ember::linux_save::blob_host().leave([] { ec_tick_ex(0, 0, 0, 0, 0); }); }
                if (saves_to_write(true)) { save_cart_saves(opt.saves_dir, current); if (status) status->note_save(); }
    if (!opt.dump_ppm.empty() && !write_lit_ppm_3x(opt.dump_ppm)) {
        std::fprintf(stderr, "error: failed to write PPM '%s'\n", opt.dump_ppm.c_str());
        exit_code = 1;
    }

    if (gl_counts_on) {
        long long med[4] = {0, 0, 0, 0}, mx[4] = {0, 0, 0, 0};
        for (int i = 0; i < 4; ++i) if (!gl_counts_d[i].empty()) {
            auto& v = gl_counts_d[i];
            mx[i] = *std::max_element(v.begin(), v.end());
            std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
            med[i] = v[v.size() / 2];
        }
        if (std::getenv("EMBER_GL_COUNTS_HIST")) { std::map<long long, int> h; for (long long v : gl_counts_d[0]) ++h[v]; for (auto& kv : h) std::fprintf(stderr, "GLHIST passes=%lld x%d\n", kv.first, kv.second); }
        std::printf("GLCOUNT pictures=%lld shader_pictures=%lld fused=%lld passes=%lld switches=%lld uploads=%lld bytes=%lld\n", gl_counts_pictures, glp.sg.renders(), glp.sg.fused_frames(), med[0], med[1], med[2], med[3]);
        std::printf("GLCOUNT_MAX passes=%lld switches=%lld uploads=%lld bytes=%lld\n", mx[0], mx[1], mx[2], mx[3]);
    }
    if (opt.explicit_ticks && !opt.quiet) {
        const uint8_t* fb = ec_framebuffer();
        const uint32_t fb_hash = fb ? fnv1a_32(fb, size_t(fb_w) * size_t(fb_h)) : 0u;
        std::printf("DONE cart=%s ticks=%d launches=%d catalog=%d fb_fnv=%08x\n",
                    current.id.c_str(), total_ticks, launch_count, ec_catalog_count(), fb_hash);
    }

    // --dump-window-ppm: re-render the last frame without presenting and read the pixels back.
    if (!opt.dump_window_ppm.empty()) {
        int out_w = init_w, out_h = init_h;
        output_size(out_w, out_h);
        if (out_w <= 0 || out_h <= 0) {
            std::fprintf(stderr, "error: window has no drawable area for --dump-window-ppm\n");
            exit_code = 1;
        } else {
            if (out_w != lay_w || out_h != lay_h) relayout(out_w, out_h);
            if (status && lay.bar && has_border()) {   // the worker's row for the dump (deterministic: it waits for the first sample)
                sh::IRect d;
                if (status->sync(border_buf.data(), lay_w, lay_h, d)) {
                    if (use_gl) glp.dg.update_border_rect(border_buf.data(), lay_w, d.x0, d.y0, d.x1, d.y1);
                    else {
                        SDL_Rect r{d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0};
                        SDL_UpdateTexture(tex_border, &r, border_buf.data() + size_t(d.y0) * size_t(lay_w) + size_t(d.x0), lay_w * int(sizeof(uint32_t)));
                    }
                }
            }
            std::vector<uint8_t> rgb(size_t(out_w) * size_t(out_h) * 3);
            bool read_ok = false;
            const char* renderer_name = "unknown";
            if (use_gl) {
                // The final state through the real shaders: draw it again, present without a swap, read the back buffer.
                sync_palette(true);
                if (const uint8_t* fbp = cur_fb()) {
                    const uint8_t* d = ec_display();
                    model.draw(fbp, cur_level(d), cur_plane(d));
                }
                model.invalidate();
                present_gl(false);
                std::vector<uint8_t> px;
                read_ok = glp.dg.read_pixels(0, 0, 0, out_w, out_h, px);
                if (read_ok) {
                    for (size_t i = 0; i < size_t(out_w) * size_t(out_h); ++i) {
                        rgb[i * 3] = px[i * 4]; rgb[i * 3 + 1] = px[i * 4 + 1]; rgb[i * 3 + 2] = px[i * 4 + 2];
                    }
                } else {
                    std::fprintf(stderr, "error: glReadPixels failed\n");
                }
                renderer_name = "gles2";
            } else {
                fill_flat(rgba.data());
                SDL_UpdateTexture(tex, nullptr, rgba.data(), fb_w * int(sizeof(uint32_t)));
                render_frame(false);
                read_ok = SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_RGB24, rgb.data(), out_w * 3) == 0;
                if (!read_ok) std::fprintf(stderr, "error: SDL_RenderReadPixels failed: %s\n", SDL_GetError());
                SDL_RendererInfo info{};
                SDL_GetRendererInfo(ren, &info);
                renderer_name = info.name ? info.name : "unknown";
            }
            if (!read_ok) {
                exit_code = 1;
            } else if (!write_window_ppm(opt.dump_window_ppm, out_w, out_h, rgb.data())) {
                std::fprintf(stderr, "error: failed to write PPM '%s'\n", opt.dump_window_ppm.c_str());
                exit_code = 1;
            } else if (!opt.quiet) {
                Options shown = opt;
                shown.look = model.look();   // the look it ended with (F3 may have changed it)
                shown.console_shell = shell_now;
                print_window_line(shown, lay, renderer_name, sh::fnv_rgb_bytes(rgb.data(), rgb.size()));
            }
        }
    }

    if (!opt.dump_screen_state.empty()) {
        const uint8_t* d = ec_display();
        const int shown_level = (use_gl || calm_now) ? model.shown() : (d ? int(d[1]) : 100);
        if (!write_screen_state(opt.dump_screen_state, model.look(), model.ladder_level(), calm_now, float(model.gain()), shown_level)) {
            std::fprintf(stderr, "error: failed to write screen state '%s'\n", opt.dump_screen_state.c_str());
            exit_code = 1;
        }
    }

    input.close_pad();
    synth.shutdown();
    if (!opt.quiet && synth.direct) std::printf("SOUND blocks=%lld sleeps=%lld underruns=%lld\n", (long long)synth.direct->blocks(), (long long)synth.direct->sleeps(), (long long)synth.direct->underruns());
    if (!opt.quiet && synth.sched) {   // whether the notes came when the game asked for them: late and moves are 0 in a game that holds its 60 ticks
        const auto st = synth.sched->starts();
        if (st.ticks > 0) std::printf("NOTES ticks=%lld late=%lld moves=%lld delay_ms=%.1f posted=%lld\n", (long long)st.ticks, (long long)st.late, (long long)st.moves, st.delay_ms, (long long)synth.sched->posted());
    }
    if (!opt.quiet && synth.sched && synth.sched->dropped() > 0) {
        std::fprintf(stderr, "audio: dropped %d note starts (pending queue full)\n", synth.sched->dropped());
    }
    if (!opt.quiet && synth.filters && synth.sched && synth.sched->filter_ns_total() > 0) {
        std::printf("FILTERS quality=%d compile_ms=%.0f dead=%d cut=%d trips=%d first_trip_s=%.1f\n", synth.filters->quality(), synth.filters->init_ms(),
                    synth.filters->dead_count(), synth.sched->filters_cut() ? 1 : 0, synth.sched->filter_trips(), synth.sched->first_trip_seconds());
    }
    if (use_gl) {
        glp.sg.pace_stop();   // a clean end: the marker goes (before the context does)
        glp.close();   // DisplayGl::destroy, the context, the window: before SDL_Quit (radeonsi crashed at exit without it)
    } else {
        if (tex_border) SDL_DestroyTexture(tex_border);
        SDL_DestroyTexture(tex);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
    }
    SDL_Quit();
    return exit_code;
}

}  // namespace ember::pocket
