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

struct Device {
    uint8_t fb[kFbBytes];
    int pen = 7;
    int64_t cam_x = 0, cam_y = 0;
    int64_t cur_x = 0, cur_y = 0, cur_x0 = 0;
    int tscale = 1;
    uint8_t palmap[kPaletteSize];
    Sprite bank[kMaxSprites];
    uint32_t btn_now = 0, btn_prev = 0;
    int32_t aq[kMaxAudioEvents * kAudioFields];
    int aq_n = 0;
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
// empty, input 0, voice (0, 8), frame 0, rng = seed (or 0x12345678), depth state cleared (zm 0, pen depth 0,
// buffer 0, counter 0, every depth map gone), display block {1, 100, 0, ...}, light plane off
// (lp all 255, draw light 255). Saves, log and audio are untouched.
void device_reset(uint32_t seed);
void device_clear_audio();
// Latch one tick of input and advance the frame counter (2.4, 2.12).
void device_begin_tick(uint32_t buttons);
// The interpreter context natives charge their pixel work to; set only while an interpreter call runs.
void device_set_active_ctx(context_t* ctx);
// Empties the log buffer and re-arms the "[log full]" marker (ec_log_clear).
void device_log_clear();

// Registers the 41 console natives into `m` (every name must be new; aborts otherwise).
void register_console_natives(std::unordered_map<std::string, NativeSig>& m);
// The sandbox's native table: ext_math, then the console natives.
void build_native_table(std::unordered_map<std::string, NativeSig>& m);

// ---- implemented by console_runtime.cpp ----
// Runs `src` through the load algorithm of 2.13. flags bit 0 = FORCE_COLD.
int runtime_load(const char* src, size_t len, int flags);
int runtime_load_bad_length();
int runtime_tick(int buttons);
int runtime_resume();
int runtime_reset();
void runtime_set_limits(int tick_budget, int setup_budget, int max_depth);
const std::string& runtime_diag();
int runtime_stat(int which);

}  // namespace ember::console
