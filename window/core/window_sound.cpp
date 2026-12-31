// window_sound.cpp - sound and music of a run. The console's sequencer (console/core/console_music.inc) is compiled a second time here,
// with its "device" being the sound state of the run that is being called: two runs, one with a tune, one silent, never mix (plan 2.1).
// Everything here only fills a queue for the host; nothing of it comes back to the game, and a replay has no sound at all.
#include "window_internal.hpp"

#include "console_internal.hpp"

#include <cstdio>

namespace ember::window {

struct Snd {
    int32_t aq[(console::kMaxAudioEvents + console::kMusicEvents) * console::kAudioFields] = {};
    int32_t fltab[console::kFilterLanes * console::kFilterFields] = {};
    int32_t mixtab[console::kMixFields] = {};
    int aq_n = 0;
    int aq_music = console::kMaxAudioEvents + console::kMusicEvents;
    console::Music mu;
    int vwave = 0, vvol = 8;
};
void SndDelete::operator()(Snd* s) const { delete s; }

namespace seq {
using namespace ember::console;
using Dev = ember::window::Snd;
using Device = Dev;
inline Dev& cur_dev() { return *current()->snd; }
inline int64_t clampi(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline void log_str(const std::string& s) { current()->diag.add("warn", 0, 0, s); }
// What the sequencer would charge for its own work on the console. Here it charges nothing: it runs only while sound is attached, and a run must use the same
// units with sound (a page) and without (a server), or one of the two could reach a limit that the other does not. The natives below charge for both alike.
struct Work {
    int64_t extra = 0;
    ~Work() { if (faults().sound_charges) charge(extra); }
};
#define g_dev (cur_dev())
#include "console_music.inc"
#undef g_dev

// the voice and the tones of the cart's own calls (console_device.cpp: n_voice, n_tone)
void n_voice(int64_t wave, int64_t vol) {
    cur_dev().vwave = int(clampi(wave, 0, 4));
    cur_dev().vvol = int(clampi(vol, 0, 15));
}
void n_tone(int64_t f0, int64_t f1, int64_t ms) {
    Dev& d = cur_dev();
    if (d.aq_n >= kMaxAudioEvents) return;
    int32_t* e = d.aq + d.aq_n * kAudioFields;
    e[0] = d.vwave;
    e[1] = int32_t(clampi(f0, 20, 20000));
    e[2] = int32_t(clampi(f1, 20, 20000));
    e[3] = int32_t(clampi(ms, 1, 2000));
    e[4] = d.vvol;
    ++d.aq_n;
}
}  // namespace seq

namespace {
#define GATE(n) if (!enter(n)) return
EwRun& R() { return *current(); }
// the sound state, made when it is first needed; null when the run has no sound attached
Snd* S() {
    EwRun& r = R();
    if (!r.sound_on) return nullptr;
    if (!r.snd) r.snd.reset(new Snd);
    return r.snd.get();
}
inline void cost(int64_t len) { charge(len > 0 ? len >> 3 : 0); }

void w_voice(int64_t w, int64_t v) { GATE(N_voice); if (S()) seq::n_voice(w, v); }
void w_tone(int64_t a, int64_t b, int64_t ms) { GATE(N_tone); if (S()) seq::n_tone(a, b, ms); }
void w_beep(int64_t f, int64_t ms) { GATE(N_beep); if (S()) seq::n_tone(f, f, ms); }
void w_music(uint8_t* p, int64_t len) { GATE(N_music); cost(len); if (S()) { Snd* s = S(); (void)s; seq::n_music(p, len); } }
void w_music_stop() { GATE(N_music_stop); if (S()) seq::n_music_stop(); }
void w_music_pause(int64_t on) { GATE(N_music_pause); if (S()) seq::n_music_pause(on); }
void w_music_volume(int64_t v) { GATE(N_music_volume); if (S()) seq::n_music_volume(v); }
void w_music_duck(int64_t ms) { GATE(N_music_duck); if (S()) seq::n_music_duck(ms); }
void w_music_lane(int64_t l, int64_t v) { GATE(N_music_lane); if (S()) seq::n_music_lane(l, v); }
void w_music_filter(int64_t l, int64_t c, int64_t r) { GATE(N_music_filter); if (S()) seq::n_music_filter(l, c, r); }
void w_music_tempo(int64_t t) { GATE(N_music_tempo); if (S()) seq::n_music_tempo(t); }
void w_music_transpose(int64_t a, int64_t b) { GATE(N_music_transpose); if (S()) seq::n_music_transpose(a, b); }
void w_music_vary(int64_t a, int64_t b, int64_t c, int64_t d) { GATE(N_music_vary); if (S()) seq::n_music_vary(a, b, c, d); }
void w_music_section(uint8_t* p, int64_t len, int64_t q) { GATE(N_music_section); cost(len); if (S()) seq::n_music_section(p, len, q); }
void w_music_queue(uint8_t* p, int64_t len) { GATE(N_music_queue); cost(len); if (S()) seq::n_music_queue(p, len); }
void w_music_cue(uint8_t* p, int64_t len, int64_t q) { GATE(N_music_cue); cost(len); if (S()) seq::n_music_cue(p, len, q); }
}  // namespace

void register_sound_natives(std::unordered_map<std::string, NativeSig>& m) {
    add_native(m, N_voice, (void*)&w_voice); add_native(m, N_tone, (void*)&w_tone); add_native(m, N_beep, (void*)&w_beep);
    add_native(m, N_music, (void*)&w_music); add_native(m, N_music_stop, (void*)&w_music_stop); add_native(m, N_music_pause, (void*)&w_music_pause);
    add_native(m, N_music_volume, (void*)&w_music_volume); add_native(m, N_music_duck, (void*)&w_music_duck);
    add_native(m, N_music_lane, (void*)&w_music_lane); add_native(m, N_music_filter, (void*)&w_music_filter);
    add_native(m, N_music_tempo, (void*)&w_music_tempo); add_native(m, N_music_transpose, (void*)&w_music_transpose);
    add_native(m, N_music_vary, (void*)&w_music_vary); add_native(m, N_music_section, (void*)&w_music_section);
    add_native(m, N_music_queue, (void*)&w_music_queue); add_native(m, N_music_cue, (void*)&w_music_cue);
}

void sound_begin_step(EwRun& r) {
    if (!r.snd || r.steps <= 1) return;       // the sound of @entry and of step 1 are heard together
    r.snd->aq_n = 0;
    r.snd->aq_music = console::kMaxAudioEvents + console::kMusicEvents;
}
void sound_end_step(EwRun& r) {
    if (!r.snd) return;
    RunScope scope(&r);
    seq::device_music_tick();
}
void sound_reset(EwRun& r) { r.snd.reset(); }

}  // namespace ember::window

// ---- C interface -------------------------------------------------------------------------------------------------------------
using namespace ember::window;
static const int32_t kNoSound[(ember::console::kMaxAudioEvents + ember::console::kMusicEvents) * ember::console::kAudioFields] = {};
static const int32_t kNoFilters[ember::console::kFilterLanes * ember::console::kFilterFields] = {};
static const int32_t kNoMix[ember::console::kMixFields] = {};
EW_API const int32_t* ew_sounds(const EwRun* run, uint32_t out[2]) {
    if (!run || !run->snd) { out[0] = 0; out[1] = 0; return kNoSound; }
    out[0] = uint32_t(run->snd->aq_n);
    out[1] = uint32_t(run->snd->aq_music);
    return run->snd->aq;
}
EW_API const int32_t* ew_sound_filters(const EwRun* run) { return run && run->snd ? run->snd->fltab : kNoFilters; }
EW_API const int32_t* ew_sound_mix(const EwRun* run) { return run && run->snd ? run->snd->mixtab : kNoMix; }
