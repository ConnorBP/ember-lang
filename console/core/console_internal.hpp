// console_internal.hpp - state shared by console_device.cpp (the virtual device and its natives) and
// console_runtime.cpp (compile, lifecycle, diagnostics). Not part of the public ABI.
#pragma once
#include "ember_console.hpp"
#include "context.hpp"   // context_t
#include "sema.hpp"      // NativeSig

#include <cstdint>
#include <string>
#include <unordered_map>

namespace ember::console {

struct Sprite {
    int w = 0, h = 0;               // 0 = empty slot
    uint8_t px[kMaxSpriteDim * kMaxSpriteDim];   // palette index 0..15, or 255 = transparent
};

// Music (plan_MUSIC_KIT 2.3): one tune, copied out of the cart's string (a hot swap frees the string), and the
// sequencer's position. The whole struct is value-reset by device_reset.
constexpr int kMaxTuneBars = 8;
constexpr int kTuneRow = kMaxTuneBars * 17 - 1;   // 135
constexpr int kMaxAltSections = 4;
constexpr int kMaxTuneSections = 5;   // 0 ("main") + up to 4 named sections
constexpr int kMaxTuneOrder = 16;
struct VaryRule {
    uint8_t every = 0;      // 0 = inactive, 1..64 bars
    uint8_t for_bars = 0;   // 0 = perpetual variation every X bars; 1..64 = vary for Y bars then return
    uint8_t mode = 0;       // 0=scramble, 1=motif, 2=ornament, 3=fill, 4=drift
    uint8_t has_seed = 0;   // 1 if explicit seed was given
    uint16_t seed = 0;      // 0..9999 (resolved from FNV-1a(name) % 10000 when !has_seed)
};
// One lane's filter line (plan_FILTER_LAB 6.1). type 0 = none.
struct FilterSpec {
    uint8_t type = 0;      // 0 off, 1..8 howl howl_hp howl_late cascade cascade12 prism prism_bp squelch
    uint16_t cut = 1000;   // Hz 20..20000
    uint8_t res = 0, env = 0, drive = 0, key = 0;   // 0..15
    uint16_t dec = 200;    // ms 1..5000
    bool operator==(const FilterSpec& o) const {
        return type == o.type && cut == o.cut && res == o.res && env == o.env && drive == o.drive && key == o.key && dec == o.dec;
    }
};
// Shared music-bus mix settings (plan_MUSIC_MIX S4/S5). All defaults are off.
struct MixSpec {
    bool has_reverb = false;
    uint8_t rev_size = 7, rev_damp = 7, rev_mix = 0;       // 0..15 (mix 0 = off)
    uint8_t send[5] = {0, 0, 0, 0, 0};                     // lead, bass, arp, pad, drums (0..15)
    uint8_t glue_preset = 0;                               // 0 off, 1 gentle, 2 warm, 3 punch
    uint8_t glue_mix = 15;                                 // 0..15
    uint8_t duck_amt = 0;                                  // 0..15 (0 = off)
    uint16_t duck_rel = 140;                               // 20..500 ms
    bool active() const { return (has_reverb && rev_mix > 0) || glue_preset > 0 || duck_amt > 0; }
    bool operator==(const MixSpec& o) const {
        return has_reverb == o.has_reverb && rev_size == o.rev_size && rev_damp == o.rev_damp &&
               rev_mix == o.rev_mix && send[0] == o.send[0] && send[1] == o.send[1] &&
               send[2] == o.send[2] && send[3] == o.send[3] && send[4] == o.send[4] &&
               glue_preset == o.glue_preset && glue_mix == o.glue_mix &&
               duck_amt == o.duck_amt && duck_rel == o.duck_rel;
    }
};
struct TuneSection {
    char name[16] = {};
    int name_len = 0;
    int tps = 8, key = 0, mode = 0, lw = 0, lv = 8, bars = 1;
    int glide = 60;   // ms a "~" slide takes (plan_MUSIC_SLIDE 3.2)
    int bw = 2, bv = 10;   // the bass wave (0..3) and volume: triangle 10 unless the text says `bass <wave> [vol]`
    int dw = 2, dv = 10;   // the bass while its filter is not running (`fallback <wave> [vol]`): triangle 10, what the bass was before filters
    int pw = 2, pv = 6;    // the pad wave (0..3) and volume: triangle 6 unless `pad <wave> [vol]`
    FilterSpec flt[3];
    MixSpec mix;
    uint8_t row[5][kTuneRow] = {};
    int len[5] = {0, 0, 0, 0, 0};
    uint8_t chords[kMaxTuneBars] = {};
    VaryRule vary[4];
    bool has_vary = false;
};
struct OrderEntry {
    uint8_t sec = 0;    // 0 = main, 1..4 = alt[sec - 1]
    uint8_t bars = 0;   // 0 = section's own bars, 1..64 = override bars
};
struct Tune {
    char name[24];
    int name_len = 0;
    int tps = 8, key = 0, mode = 0, lw = 0, lv = 8, bars = 1;
    int glide = 60;
    int bw = 2, bv = 10;
    int dw = 2, dv = 10;
    int pw = 2, pv = 6;
    FilterSpec flt[3];
    MixSpec mix;
    uint8_t row[5][kTuneRow] = {};   // lead, bass, arp, drums, pad (the raw row bytes)
    int len[5] = {0, 0, 0, 0, 0};    // 0 = the lane is absent and plays as '-'
    uint8_t chords[kMaxTuneBars];
    VaryRule vary[4];           // optional per-lane variation rules (lead, bass, arp, drums)
    bool has_vary = false;
    TuneSection alt[kMaxAltSections];
    int alt_n = 0;
    OrderEntry order[kMaxTuneOrder];
    int order_n = 0;
};
struct Music {
    bool on = false, paused = false;
    Tune t;
    int s = 0, k = 0, q = 0, mv = 15, ar = 0, a0 = 0, a1 = 0, a2 = 0, last = -1;   // q: ticks the arpeggio and drums rest
    int ls_f = 0;                         // the last lead frequency sequenced (plan_MUSIC_SLIDE 4.1)
    bool ls_tie = false;                  // the last lead onset carried HOLD
    bool ls_slur = false;                 // the lead step just played was "~"
    uint32_t bar_count = 0;               // 0-based bar index incremented on bar boundaries (reset on new tune)
    uint32_t vary_bar = ~0u;              // bar_count for which vary_buf was generated (~0u = needs refresh)
    int vary_b = -1;                      // bar-in-loop index (0..7) for which vary_buf was generated
    uint8_t vary_buf[4][16] = {};         // active 16-step variation buffer for the current bar
    bool vary_active[4] = {false, false, false, false};
    int lane_vol[5] = {15, 15, 15, 15, 15};   // per-lane gain 0..15 (lead, bass, arp, drums, pad; 15 = full)
    bool fo_set[3] = {false, false, false};   // music_filter(lane, cut, res) is in force on the lane
    FilterSpec fo[3];                         // ... and what it set: type 0 = off, else only cut and res count (mu_refresh_filters)
    FilterSpec cur[3];                        // the filter each lane has now (the sequenced line or the override)
    MixSpec cur_mix;                          // active section's mix settings (reverb, sends, glue, duck)
    bool mix_active = false;                  // true when cur_mix has reverb/glue/duck active
    uint32_t kick_trig = 0;                   // monotonic 1..8388608 counter incremented on drum kicks while mix is active
    int tps_ovr = 0;                      // 0 = section default; 2..30 = live tempo override
    int key_shift = 0;                    // -24..+24 semitone transpose
    int mode_ovr = -1;                    // -1 = section default; 0..7 = live mode remap
    VaryRule vary_ovr[4];
    bool vary_ovr_set[4] = {false, false, false, false};
    int cur_sec = 0;                      // 0 = main, 1..alt_n = alt[cur_sec - 1]
    int pending_sec = -1;                 // bar-quantized target section index (-1 = none)
    bool manual_sec = false;              // true when music_section selected an explicit section
    int order_idx = 0;
    int sec_bars_done = 0;
    bool has_queued = false;
    Tune queued_tune;
    bool cue_active = false, cue_pending = false, cue_had_main = false, cue_done = false;
    Tune cue_tune;
    int cue_s = 0, cue_k = 0, cue_ar = 0, cue_a0 = 0, cue_a1 = 0, cue_a2 = 0;
    uint32_t ring_h[4] = {0, 0, 0, 0};    // the bad-text ring: FNV-1a 32 and length of the last 4 rejected texts
    int32_t ring_len[4] = {0, 0, 0, 0};
    int ring_fill = 0;                    // filled entries, 0..4
    uint32_t ring_n = 0;                  // texts pushed so far, wrapping (2^32 is a multiple of 4); entry i % 4 is the oldest once it is full
};

struct Device {
    uint8_t fb[kFbBytes];
    // Sprites in front of a shader's land (plan_GPU_SHADERS stage 5): a draw made while away(d) is on keeps the shader call it covered
    // (hu: 16 + the call, 0 none) and its own distance (dz, 1/128 block of view depth). The picture then shows the sprite only where it is
    // nearer than what the shader drew (deep()); the CPU never reads the GPU's depth. Written only once a cart has used away().
    uint8_t hu[kFbBytes];
    uint16_t dz[kFbBytes];
    int away = -1;            // the distance (1/256 block) that draws carry now, -1 none
    bool away_used = false;
    int64_t draw_us = 0;   // wall microseconds spent inside vox_draw since the host last read ec_stat(18) (the picture, apart from the tick)
    int pen = 7;
    int64_t cam_x = 0, cam_y = 0;
    int64_t cur_x = 0, cur_y = 0, cur_x0 = 0;
    int tscale = 1;
    uint8_t palmap[kPaletteSize];
    // The 16 colours (plan_CART_PALETTES): what the host shows, and the base that palette_fade mixes from. pal_rgba is the
    // shown set (RGBA, ec_palette_rgba); pal_glow is 16 glow values (0..96, sixteen per mark) then 16 warmth values
    // (0..255, how much of the look's orange halo filter the light takes), ec_palette_glow. pal_base* is the last
    // palette() text, which palette_set and palette_fade never move.
    uint8_t pal_rgba[64];
    uint8_t pal_glow[32];
    uint8_t pal_base_rgb[48];
    uint8_t pal_base_glow[16], pal_base_warm[16];
    Sprite bank[kMaxSprites];
    uint32_t btn_now = 0, btn_prev = 0;
    int8_t axes[4] = {0, 0, 0, 0};   // lx, ly, rx, ry, -127..127, latched per tick (ec_tick_ex)
    int32_t aq[(kMaxAudioEvents + kMusicEvents) * kAudioFields];
    int32_t fltab[kFilterLanes * kFilterFields] = {};   // ec_audio_filters()
    int32_t mixtab[kMixFields] = {};                    // ec_audio_mix()
    int aq_n = 0;
    int aq_music = kMaxAudioEvents + kMusicEvents;   // index of the first sequencer record in this window (past the end: none)
    Music mu;
    int vwave = 0, vvol = 8;
    int32_t saves[kSaveSlots] = {};
    int save_dirty = 0;
    uint32_t rng = 0x12345678u;
    int64_t frame_no = 0;
    uint32_t host_seed = kDefaultSeed;
    std::string log;
    bool log_full = false;
    // Depth buffer (2.5, "Depth"): opt-in per-pixel depth, off by default (zm == 0 draws never touch it).
    // zm bit flags: 1 WRITE, 2 FRONT (pass where z >= zb), 4 BEHIND (pass where z < zb), 8 NOCOLOR.
    // The pen depth is zz at draw column zax, falling by zkl/16 per pixel to the left and zkr/16 to the right.
    // zmap holds each sprite's depth map in the sprite's own 32-wide layout (digit 0..15, or 255 = '.').
    uint8_t zb[kFbBytes];
    int zm = 0, zz = 0, zkl = 0, zkr = 0;
    int64_t zax = 0, zhid = 0;
    uint8_t zmap[kMaxSprites][kMaxSpriteDim * kMaxSpriteDim];
    bool zmap_on[kMaxSprites];
    // Display state (docs/planning/plan_DISPLAY.md 1.1, 2): the ec_display() block. The host applies it when the
    // frame is shown, never to fb. [0] layout 1, [1] backlight 0..100, [2] light plane on, the rest 0.
    uint8_t disp[16];
    // The light plane (plan_DISPLAY.md 1.2): 0..100 or 255 = ambient, one byte per framebuffer pixel, written at the
    // 4 framebuffer store sites only while disp[2] == 1. dl is the draw light that light(level) latches.
    uint8_t lp[kFbBytes];
    uint8_t dl = 255;
};

Device& device();
// Cold-start reset (2.13): fb 0, pen 7, camera 0, cursor 0, text scale 1, identity palette map, all sprites
// empty, input 0 (buttons and stick axes), voice (0, 8), frame 0, rng = seed (or 0x12345678), depth state cleared (zm 0, pen depth 0,
// buffer 0, counter 0, every depth map gone), display block {1, 100, 0, ...}, light plane off
// (lp all 255, draw light 255). Saves, log and audio are untouched.
void device_reset(uint32_t seed);
void device_clear_audio();
// Latch one tick of input and advance the frame counter (2.4, 2.12).
void device_begin_tick(uint32_t buttons, const int axes[4]);
// One sequencer run, after a tick's @on_tick returned without a trap: appends 0..6 records after the cart's.
void device_music_tick();
// Hot swap, after migrate and before @on_reload: empties the bad-text ring and stops music whose tune the new
// source no longer names (the ghost rule, plan_MUSIC_KIT 2.3).
void device_music_hot_swap(const char* src, size_t len);
// The interpreter context natives charge their pixel work to; set only while an interpreter call runs.
void device_set_active_ctx(context_t* ctx);
// Charges `units` to the running call's budget (saturating at 0), for natives outside console_device.cpp (shade).
void device_charge(int64_t units);
// Writes a line of text (the console's 3x5 font, on a dark strip) straight into a finished picture: index and light buffers of the screen's size.
void device_label(uint8_t* idx, uint8_t* lvl, const char* text, int x, int y);
// Empties the log buffer and re-arms the "[log full]" marker (ec_log_clear).
void device_log_clear();
// The sprite sheet for the shaders' sget: 64 x 1,024 bytes (id * 1024 + y * 32 + x), 255 where clear; sprite_touch() says a sprite changed.
void sprite_touch();
const uint8_t* device_sprite_sheet();
// Appends one line to the cart's log (for the host's own messages, as vox natives do for misuse).
void device_log_text(const std::string& s);

// Single source of truth for the 16-color Ember Pocket palette (RGBA, 64 bytes): the CONSOLE palette. It never changes;
// the colours on screen are Device::pal_rgba, which start as this and which a cart may replace (palette()).
extern const uint8_t kPaletteRGBA[64];
// The console palette's glow marks (slots 9..14 are *1..*6, as the look tables had them) and warmth, in the pal_glow layout.
extern const uint8_t kPaletteGlow[32];
// Hot swap, after migrate and before @on_reload: when the new source no longer calls palette(), palette_fade( or
// palette_set(, the console palette comes back (the rule music follows for a tune the source no longer names).
void device_palette_hot_swap(const char* src, size_t len);
// True for the natives added after the published runtime 1.2.0 (stick, the palette natives, ...). A cart that defines a
// top-level function of the same name keeps its own: compile_inner drops these natives from that cart's table.
bool native_is_overridable(const std::string& name);

// Registers the 128 console natives into `m` (every name must be new; aborts otherwise).
void register_console_natives(std::unordered_map<std::string, NativeSig>& m);
// The sandbox's native table: ext_math, then the console natives.
void build_native_table(std::unordered_map<std::string, NativeSig>& m);

// ---- implemented by console_runtime.cpp ----
// Runs `src` through the load algorithm of 2.13. flags bit 0 = FORCE_COLD.
int runtime_load(const char* src, size_t len, int flags);
// Non-destructive dry-run compile validation (used by market download verification).
bool runtime_validate_source(const char* src, size_t len);
int runtime_load_bad_length();
int runtime_tick(int buttons, const int axes[4]);
int runtime_resume();
int runtime_reset();
void runtime_hold_start(bool on);   // a cold start waits before @entry for runtime_begin(): the host hands the big saves over first (ec_hold_start)
int runtime_begin();
void runtime_set_limits(int tick_budget, int setup_budget, int max_depth);
const std::string& runtime_diag();
int runtime_stat(int which);
void runtime_set_backend(int backend);
void runtime_set_codegen_level(int level);
bool runtime_set_codegen_spec(const char* spec, std::string* err);
const char* runtime_backend_reason();
int runtime_wasm_step(int max_ms);
int runtime_wasm_stat(int which);
const std::string& runtime_wasm_check(const char* out_path);

}  // namespace ember::console
