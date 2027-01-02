// console_device.cpp - the Ember Pocket virtual device: framebuffer, pen/camera/cursor/palette-map state,
// sprites, the 3x5 font, input latch, audio queue, RNG, save slots, log, the depth buffer, the 47 natives and the native
// shape validator. Contract: docs/planning/plan_RETRO_CONSOLE.md sections 2.2 to 2.11.
//
// Every native takes only int64_t (or a uint8_t* immediately followed by an int64_t length for a u8[]) and
// returns int64_t or void: under WASM a native declared with int/bool traps with a signature mismatch, so
// natives are registered only through reg(), which static_asserts that. Every draw is clamped before any
// arithmetic, clipped to the framebuffer, and charged to the running call's budget (px >> 4 + extras, where px
// counts the on-screen pixels a draw touches).
#include "console_catalog.hpp"
#include "console_leaderboard.hpp"
#include "console_market.hpp"
#include "console_internal.hpp"
#include "console_vox.hpp"
#include "console_vox_sun.hpp"
#include "console_vox_region.hpp"
#include "console_vox_far.hpp"
#include "console_vox_gpu.hpp"
#include "console_vox_body.hpp"
#include "console_vox_flow.hpp"
#include "console_body.hpp"
#include "console_blob.hpp"
#include "console_shader.hpp"
#include "console_land.hpp"
#include "list_store.hpp"
#include "thin_interp.hpp"
#include "ember_console.hpp"

#include "ast.hpp"
#include "kern.hpp"
#include "../../extensions/math/ext_math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <exception>
#include <new>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_set>

namespace ember::console {

#include "console_font.inc"

// 2.2, in index order (hex -> r, g, b, 255).
const uint8_t kPaletteRGBA[64] = {
    0x0b, 0x0e, 0x14, 255, 0x15, 0x1b, 0x27, 255, 0x21, 0x2a, 0x3a, 255, 0x32, 0x3e, 0x53, 255,
    0x4b, 0x5a, 0x70, 255, 0x71, 0x81, 0x9a, 255, 0xa5, 0xb2, 0xc4, 255, 0xdd, 0xe5, 0xee, 255,
    0x3e, 0x13, 0x16, 255, 0x8e, 0x1d, 0x19, 255, 0xd4, 0x40, 0x1c, 255, 0xf4, 0x7b, 0x1b, 255,
    0xff, 0xb5, 0x3d, 255, 0xff, 0xe3, 0x8b, 255, 0xff, 0xf8, 0xe7, 255, 0x4b, 0x9b, 0xc9, 255,
};

// The console palette's glow, in the Device::pal_glow layout: sixteen values per mark (0..96) for slots 9..14 (the fire
// ramp EMBER .. SPARK, *1 .. *6: the weights the looks have always given those slots), then the warmth of each slot (255 when
// R >= G >= B: the fire colours the look's orange halo filter has always applied to, else 0).
const uint8_t kPaletteGlow[32] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 32, 48, 64, 80, 96, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 255, 255, 0,
};

// ------------------------------------------------------------------ device state
static Device g_dev;
static context_t* g_active_ctx = nullptr;
static int64_t g_px = 0;   // on-screen pixels touched by the native that is running
static int g_zax = 0;      // the depth anchor in screen columns (zax - camera), set per native call while zm != 0

Device& device() { return g_dev; }

static inline uint8_t warmth_of(int r, int g, int b) { return (r >= g && g >= b) ? 255 : 0; }

// The console palette: shown, base and glow all back to the table above.
static void palette_install_console() {
    Device& d = g_dev;
    std::memcpy(d.pal_rgba, kPaletteRGBA, sizeof d.pal_rgba);
    std::memcpy(d.pal_glow, kPaletteGlow, sizeof d.pal_glow);
    for (int i = 0; i < kPaletteSize; ++i) {
        for (int c = 0; c < 3; ++c) d.pal_base_rgb[i * 3 + c] = kPaletteRGBA[i * 4 + c];
        d.pal_base_glow[i] = kPaletteGlow[i];
        d.pal_base_warm[i] = kPaletteGlow[16 + i];
    }
    vox::set_base_palette(nullptr, nullptr);
}

void device_reset(uint32_t seed) {
    Device& d = g_dev;
    palette_install_console();
    std::memset(d.fb, 0, sizeof d.fb);
    std::memset(d.hu, 0, sizeof d.hu);
    std::memset(d.dz, 0xFF, sizeof d.dz);
    d.away = -1;
    d.away_used = false;
    d.pen = 7;
    d.cam_x = d.cam_y = 0;
    d.cur_x = d.cur_y = d.cur_x0 = 0;
    d.tscale = 1;
    for (int i = 0; i < kPaletteSize; ++i) d.palmap[i] = uint8_t(i);
    for (Sprite& s : d.bank) s.w = s.h = 0;
    sprite_touch();
    d.btn_now = d.btn_prev = 0;
    for (int8_t& a : d.axes) a = 0;
    d.aq_n = 0;
    d.aq_music = kMaxAudioEvents + kMusicEvents;
    d.mu = Music{};   // stopped, unpaused, music volume 15, no duck, empty bad-text ring
    std::memset(d.fltab, 0, sizeof d.fltab);
    std::memset(d.mixtab, 0, sizeof d.mixtab);
    d.vwave = 0;
    d.vvol = 8;
    d.rng = seed ? seed : 0x12345678u;
    d.frame_no = 0;
    std::memset(d.zb, 0, sizeof d.zb);
    d.zm = d.zz = d.zkl = d.zkr = 0;
    d.zax = d.zhid = 0;
    for (bool& on : d.zmap_on) on = false;
    std::memset(d.disp, 0, sizeof d.disp);
    d.disp[0] = 1;
    d.disp[1] = 100;
    std::memset(d.lp, 255, sizeof d.lp);
    d.dl = 255;
    catalog_clear_pending_launch();
    vox::reset();
    body::reset();
    blob::reset();
    shade_clear();
}

void device_palette_hot_swap(const char* src, size_t len) {
    const std::string_view v(src ? src : "", src ? len : 0);
    if (v.find("palette(") == std::string_view::npos && v.find("palette_fade(") == std::string_view::npos &&
        v.find("palette_set(") == std::string_view::npos)
        palette_install_console();
}

// What a draw leaves in the away planes (see Device::hu). `old` is the framebuffer value the draw would replace. Returns true when the draw is to be dropped:
// among the draws that carry a distance (away, vox_spr over a shader) the nearer one stays, whatever the order they were made in, so a far sprite that
// the land hides cannot wipe out a near one that was drawn before it.
static inline bool away_skip(int i, int old) {
    Device& d = g_dev;
    if (d.away >= 0) {
        const uint16_t z = uint16_t(std::min(d.away >> 1, 0xFFFE));
        if (old < 16 && d.hu[i] >= 16 && d.dz[i] <= z) return true;
        if (old >= 16) d.hu[i] = uint8_t(old);
        d.dz[i] = z;
    } else {
        d.hu[i] = 0;
    }
    return false;
}

// The sprite sheet as one array for the shaders (sget): 64 sprites of 32 x 32 bytes, 255 where clear or outside the sprite's own size. Packed again only when a
// sprite changed (every write of the bank counts), so a host that compares rows sends nothing for a sheet that stays.
static uint8_t g_sheet[size_t(kMaxSprites) * kMaxSpriteDim * kMaxSpriteDim];
static uint64_t g_sprite_gen = 1, g_sheet_gen = 0;
void sprite_touch() { ++g_sprite_gen; }
const uint8_t* device_sprite_sheet() {
    if (g_sheet_gen != g_sprite_gen) {
        for (int id = 0; id < kMaxSprites; ++id) {
            const Sprite& sp = device().bank[id];
            uint8_t* o = g_sheet + size_t(id) * kMaxSpriteDim * kMaxSpriteDim;
            for (int y = 0; y < kMaxSpriteDim; ++y)
                for (int x = 0; x < kMaxSpriteDim; ++x) {
                    const uint8_t v = (x < sp.w && y < sp.h) ? sp.px[y * kMaxSpriteDim + x] : uint8_t(255);
                    o[y * kMaxSpriteDim + x] = v < 16 ? v : uint8_t(255);
                }
        }
        g_sheet_gen = g_sprite_gen;
    }
    return g_sheet;
}

static bool g_name_rule = true;
bool native_is_overridable(const std::string& name) {
    if (!g_name_rule) return false;
    // The natives added after the published runtime 1.2.0 (natives 0..89). A cart written before they existed may have a
    // function of the same name; it keeps it. Add each new native here, which console_headless_test checks.
    static const std::unordered_set<std::string> names = {
        "stick", "palette", "palette_fade", "palette_set", "palette_ui", "vox_new", "vox_get", "vox_set", "vox_box",
        "vox_ball", "vox_tex", "vox_block", "vox_cam", "vox_look", "vox_sky", "vox_mark", "vox_draw", "vox_pick",
        "vox_at", "vox_spr", "vox_icon", "body_set", "body_size", "body_vel", "body_step", "body_get", "vox_light",
        "vox_base", "vox_tidy", "vox_pack", "vox_unpack", "vox_path", "vox_toward", "vox_relight", "blob_save",
        "blob_load", "blob_info", "pad_caps", "leaving", "music_filter", "gpu", "away", "vox_view", "at", "vox_endless", "vox_ready",
        "vox_face", "far", "vox_saved", "vox_world", "vox_world_erase", "vox_sun", "thing_put", "thing_get", "thing_set", "thing_del",
        "thing_near", "thing_nth", "sget", "vox_world_count", "vox_world_nth", "spr_fit", "vox_model", "vox_body", "vox_flow", "vox_level", "flow_next", "flow_was", "vox_dip", "vox_land", "vox_unsaved"};
    return names.count(name) != 0;
}

void device_clear_audio() {
    g_dev.aq_n = 0;
    g_dev.aq_music = kMaxAudioEvents + kMusicEvents;   // load and reset windows hold no music records
}

void device_begin_tick(uint32_t buttons, const int axes[4]) {
    g_dev.btn_prev = g_dev.btn_now;
    g_dev.btn_now = buttons & 0xFFFFFu;   // 0..13 the original buttons, 14..17 the physical D-pad, 18 and 19 the stick clicks
    for (int i = 0; i < 4; ++i) g_dev.axes[i] = int8_t(axes[i] < -127 ? -127 : (axes[i] > 127 ? 127 : axes[i]));
    g_dev.aq_n = 0;
    g_dev.aq_music = kMaxAudioEvents + kMusicEvents;   // no sequencer record yet
    ++g_dev.frame_no;
    vox::begin_tick();
}

void device_set_active_ctx(context_t* ctx) { g_active_ctx = ctx; }

void device_charge(int64_t units) {
    if (!g_active_ctx || units <= 0) return;
    int64_t& b = g_active_ctx->budget_remaining;
    b = b > units ? b - units : 0;
}

// Static initialisation: the palette map starts as the identity before any cold start.
namespace {
struct DeviceInit {
    DeviceInit() { device_reset(kDefaultSeed); }
};
const DeviceInit g_device_init;
}  // namespace

// ------------------------------------------------------------------ helpers
static inline int64_t clampi(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Charges (px >> 4) + extra units to the running call's budget (saturating at 0). The interpreter traps
// right after the native returns once the budget reaches 0 (RC58 path in thin_interp.cpp).
struct Work {
    int64_t extra = 0;
    Work() {
        g_px = 0;
        if (g_dev.zm) g_zax = int(g_dev.zax - g_dev.cam_x);   // |zax|, |cam| <= 4096: fits int32
    }
    ~Work() {
        if (!g_active_ctx) return;
        const int64_t units = (g_px >> 4) + extra;
        if (units <= 0) return;
        int64_t& b = g_active_ctx->budget_remaining;
        b = b > units ? b - units : 0;
    }
};

// ---- depth (zm != 0 only; mode 0 never reaches this code) ----
constexpr int kZDot = 255;   // a depth-map '.': offset 0 and no depth write

// Depth test for the on-screen pixel (sx, sy). off = the sprite map's offset (0..15) or kZDot. Returns true when
// the colour is to be written. All int32: the pen depth is z - slope * distance, with the slope applied as
// sign * ((|d| * |k|) >> 4) so no negative value is ever right-shifted.
static bool zpass(int sx, int sy, int off) {
    Device& d = g_dev;
    const int dx = sx - g_zax;
    int m;
    int pen;
    if (dx < 0) {
        m = (-dx * (d.zkl < 0 ? -d.zkl : d.zkl)) >> 4;
        pen = d.zz - (d.zkl < 0 ? -m : m);
    } else {
        m = (dx * (d.zkr < 0 ? -d.zkr : d.zkr)) >> 4;
        pen = d.zz - (d.zkr < 0 ? -m : m);
    }
    if (off != kZDot) pen += off;
    const int z = pen < 0 ? 0 : (pen > 255 ? 255 : pen);
    const int i = sy * kScreenW + sx;
    if (d.zm & 6) {
        const bool behind = z < d.zb[i];
        if (behind) ++d.zhid;
        if (!(d.zm & (behind ? 4 : 2))) return false;
    }
    if ((d.zm & 1) && off != kZDot) d.zb[i] = uint8_t(z);
    return !(d.zm & 8);
}

// Filled rectangle in screen coordinates, clipped. Counts the pixels it touches (the whole clipped area).
static void fill_screen(int64_t x0, int64_t y0, int64_t x1, int64_t y1, uint8_t v, int off = 0) {
    x0 = std::max<int64_t>(x0, 0);
    y0 = std::max<int64_t>(y0, 0);
    x1 = std::min<int64_t>(x1, kScreenW);
    y1 = std::min<int64_t>(y1, kScreenH);
    if (x1 <= x0 || y1 <= y0) return;
    if (g_dev.away_used && g_dev.away < 0 && !g_dev.zm) {   // something was drawn with a distance this tick, this rectangle lies over everything: whole rows, and nothing waits there on a shader any more
        for (int64_t y = y0; y < y1; ++y) {
            const size_t at = size_t(y * kScreenW + x0), n = size_t(x1 - x0);
            std::memset(g_dev.fb + at, v, n);
            std::memset(g_dev.hu + at, 0, n);
            if (g_dev.disp[2]) std::memset(g_dev.lp + at, g_dev.dl, n);
        }
    } else if (g_dev.away_used) {
        const bool lit = g_dev.disp[2] != 0;
        for (int y = int(y0); y < int(y1); ++y)
            for (int x = int(x0); x < int(x1); ++x)
                if (!g_dev.zm || zpass(x, y, off)) {
                    const int i = y * kScreenW + x;
                    if (away_skip(i, g_dev.fb[i])) continue;
                    g_dev.fb[i] = v;
                    if (lit) g_dev.lp[i] = g_dev.dl;
                }
    } else if (!g_dev.zm) {
        for (int64_t y = y0; y < y1; ++y) std::memset(g_dev.fb + y * kScreenW + x0, v, size_t(x1 - x0));
        if (g_dev.disp[2])
            for (int64_t y = y0; y < y1; ++y) std::memset(g_dev.lp + y * kScreenW + x0, g_dev.dl, size_t(x1 - x0));
    } else {
        const bool lit = g_dev.disp[2] != 0;
        for (int y = int(y0); y < int(y1); ++y)
            for (int x = int(x0); x < int(x1); ++x)
                if (zpass(x, y, off)) {
                    g_dev.fb[y * kScreenW + x] = v;
                    if (lit) g_dev.lp[y * kScreenW + x] = g_dev.dl;
                }
    }
    g_px += (x1 - x0) * (y1 - y0);
}

// World-space filled rectangle. The caller has already clamped the native's own arguments (2.5: positions
// +-4096, sizes 0..4096); coordinates derived from them (edges, glyph cells, circle spans) are small
// multiples of those bounds, so only the camera is subtracted here before clipping.
static void fill_cam(int64_t x, int64_t y, int64_t w, int64_t h, int col, int off = 0) {
    if (w <= 0 || h <= 0) return;
    x -= g_dev.cam_x;
    y -= g_dev.cam_y;
    fill_screen(x, y, x + w, y + h, g_dev.palmap[col & 15], off);
}

static inline void plot_cam(int64_t x, int64_t y, int col, int off = 0) {
    x -= g_dev.cam_x;
    y -= g_dev.cam_y;
    if (uint64_t(x) >= uint64_t(kScreenW) || uint64_t(y) >= uint64_t(kScreenH)) return;
    ++g_px;
    if (g_dev.zm && !zpass(int(x), int(y), off)) return;
    if (g_dev.away_used && away_skip(int(y * kScreenW + x), g_dev.fb[y * kScreenW + x])) return;
    g_dev.fb[y * kScreenW + x] = g_dev.palmap[col & 15];
    if (g_dev.disp[2]) g_dev.lp[y * kScreenW + x] = g_dev.dl;
}

// Appends one line to the log (2.11): truncated to 200 bytes, control bytes and tabs/CR become spaces,
// bytes above 0x7e become '?'. A full buffer gets "[log full]\n" once; later lines are dropped.
static void log_line(const char* p, size_t n) {
    Device& d = g_dev;
    if (d.log_full) return;
    if (!p) n = 0;
    if (n > size_t(kLogLineMax)) n = size_t(kLogLineMax);
    static const char kFull[] = "[log full]\n";
    const size_t room = size_t(kLogCapacity) - (sizeof kFull - 1);
    if (d.log.size() + n + 1 > room) {
        d.log += kFull;
        d.log_full = true;
        return;
    }
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        d.log.push_back(c < 32 ? ' ' : (c > 126 ? '?' : char(c)));
    }
    d.log.push_back('\n');
}
static void log_str(const std::string& s) { log_line(s.data(), s.size()); }

}  // namespace ember::console

// Exposed to the runtime TU (ec_log_clear resets the full flag).
namespace ember::console {
void device_log_clear() {
    g_dev.log.clear();
    g_dev.log_full = false;
}
void device_log_text(const std::string& s) { log_str(s); }
}  // namespace ember::console

namespace ember::console {

// ------------------------------------------------------------------ natives
namespace {

// ---- drawing ----
void n_cls(int64_t c) {
    Work w;
    if (g_dev.away_used && g_dev.away < 0) std::memset(g_dev.hu, 0, sizeof g_dev.hu);   // over everything: the plain way below
    else if (g_dev.away_used) {
        for (int i = 0; i < kFbBytes; ++i) {
            if (away_skip(i, g_dev.fb[i])) continue;
            g_dev.fb[i] = g_dev.palmap[c & 15];
            if (g_dev.disp[2]) g_dev.lp[i] = g_dev.dl;
        }
        g_px = kFbBytes;
        return;
    }
    std::memset(g_dev.fb, g_dev.palmap[c & 15], sizeof g_dev.fb);
    if (g_dev.disp[2]) std::memset(g_dev.lp, g_dev.dl, sizeof g_dev.lp);
    g_px = kFbBytes;
}
void n_color(int64_t c) { g_dev.pen = int(c & 15); }
void n_pset(int64_t x, int64_t y, int64_t c) {
    Work w;
    plot_cam(clampi(x, -4096, 4096), clampi(y, -4096, 4096), int(c & 15));
}
int64_t n_pget(int64_t x, int64_t y) {
    x = clampi(x, -4096, 4096) - g_dev.cam_x;
    y = clampi(y, -4096, 4096) - g_dev.cam_y;
    if (uint64_t(x) >= uint64_t(kScreenW) || uint64_t(y) >= uint64_t(kScreenH)) return 0;
    const uint8_t v = g_dev.fb[y * kScreenW + x];
    return v >= 16 ? 0 : v;   // 16 and up: a pixel a shader draws; the game never sees what a shader drew (plan_GPU_SHADERS 5.2)
}
void n_rect(int64_t x, int64_t y, int64_t w, int64_t h) {
    Work wk;
    fill_cam(clampi(x, -4096, 4096), clampi(y, -4096, 4096), clampi(w, 0, 4096), clampi(h, 0, 4096), g_dev.pen);
}
void n_rectb(int64_t x, int64_t y, int64_t w, int64_t h) {
    Work wk;
    x = clampi(x, -4096, 4096);
    y = clampi(y, -4096, 4096);
    w = clampi(w, 0, 4096);
    h = clampi(h, 0, 4096);
    if (w <= 0 || h <= 0) return;
    const int c = g_dev.pen;
    fill_cam(x, y, w, 1, c);
    fill_cam(x, y + h - 1, w, 1, c);
    fill_cam(x, y, 1, h, c);
    fill_cam(x + w - 1, y, 1, h, c);
}
void n_line(int64_t x0, int64_t y0, int64_t x1, int64_t y1) {
    Work wk;
    x0 = clampi(x0, -1024, 1024);
    y0 = clampi(y0, -1024, 1024);
    x1 = clampi(x1, -1024, 1024);
    y1 = clampi(y1, -1024, 1024);
    const int64_t dx = x1 > x0 ? x1 - x0 : x0 - x1;
    const int64_t dy = -(y1 > y0 ? y1 - y0 : y0 - y1);
    const int64_t sx = x0 < x1 ? 1 : -1;
    const int64_t sy = y0 < y1 ? 1 : -1;
    int64_t err = dx + dy;
    int64_t steps = 0;
    const int c = g_dev.pen;
    for (;;) {
        plot_cam(x0, y0, c);
        ++steps;
        if (x0 == x1 && y0 == y1) break;
        const int64_t e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
        if (steps > 4200) break;   // unreachable for in-range endpoints; a hard stop all the same
    }
    wk.extra = steps >> 4;
}
void n_circ(int64_t cx, int64_t cy, int64_t r) {
    Work wk;
    cx = clampi(cx, -4096, 4096);
    cy = clampi(cy, -4096, 4096);
    r = clampi(r, 0, 200);
    const int c = g_dev.pen;
    for (int64_t dy = -r; dy <= r; ++dy) {
        const int64_t t = r * r + r - dy * dy;   // >= r >= 0 for |dy| <= r
        int64_t dx = int64_t(std::sqrt(double(t)));
        while (dx * dx > t) --dx;
        while ((dx + 1) * (dx + 1) <= t) ++dx;
        fill_cam(cx - dx, cy + dy, 2 * dx + 1, 1, c);
    }
    wk.extra = r >> 2;
}
void n_circb(int64_t cx, int64_t cy, int64_t r) {
    Work wk;
    cx = clampi(cx, -4096, 4096);
    cy = clampi(cy, -4096, 4096);
    r = clampi(r, 0, 200);
    const int c = g_dev.pen;
    int64_t x = r, y = 0, err = 1 - r;
    while (x >= y) {
        plot_cam(cx + x, cy + y, c); plot_cam(cx + y, cy + x, c);
        plot_cam(cx - y, cy + x, c); plot_cam(cx - x, cy + y, c);
        plot_cam(cx - x, cy - y, c); plot_cam(cx - y, cy - x, c);
        plot_cam(cx + y, cy - x, c); plot_cam(cx + x, cy - y, c);
        ++y;
        if (err < 0) err += 2 * y + 1;
        else { --x; err += 2 * (y - x) + 1; }
    }
    wk.extra = r >> 2;
}

// ---- sprites ----
int hexval(unsigned char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    if (ch == '.') return 255;
    return -1;
}
// Parses sprite hex art (2.6) into `s`; shared by sprite() and zsprite(), `prefix` names the native in every log
// line. Returns false after logging exactly one line. Digits 0-f are 0..15 and '.' is 255.
bool parse_art(const uint8_t* p, int64_t len, int sid, const char* prefix, Sprite& s) {
    char msg[160];
    if (!p || len <= 0) {
        std::snprintf(msg, sizeof msg, "%s %d: empty", prefix, sid);
        log_str(msg);
        return false;
    }
    if (len > 8192) {
        std::snprintf(msg, sizeof msg, "%s %d: source too large (max 8192 bytes)", prefix, sid);
        log_str(msg);
        return false;
    }
    s.w = s.h = 0;
    int x = 0, rows = 0, width = 0;
    auto end_row = [&]() -> bool {
        if (x == 0) return true;   // empty row: skipped
        if (rows == 0) width = x;
        else if (x != width) {
            std::snprintf(msg, sizeof msg, "%s %d: row %d has %d px, expected %d", prefix, sid, rows + 1, x, width);
            log_str(msg);
            return false;
        }
        ++rows;
        x = 0;
        return true;
    };
    for (int64_t i = 0; i < len; ++i) {
        const unsigned char ch = p[i];
        if (ch == '\n' || ch == '\r') {
            if (!end_row()) return false;
            continue;
        }
        if (ch == ' ' || ch == '\t') continue;
        const int v = hexval(ch);
        if (v < 0) {
            if (ch >= 32 && ch <= 126)
                std::snprintf(msg, sizeof msg, "%s %d: bad char '%c' (use 0-9 a-f or .)", prefix, sid, char(ch));
            else
                std::snprintf(msg, sizeof msg, "%s %d: bad byte 0x%02x (use 0-9 a-f or .)", prefix, sid, unsigned(ch));
            log_str(msg);
            return false;
        }
        if (x >= kMaxSpriteDim) {
            std::snprintf(msg, sizeof msg, "%s %d: row %d is wider than 32 px", prefix, sid, rows + 1);
            log_str(msg);
            return false;
        }
        if (rows >= kMaxSpriteDim) {
            std::snprintf(msg, sizeof msg, "%s %d: taller than 32 rows", prefix, sid);
            log_str(msg);
            return false;
        }
        s.px[rows * kMaxSpriteDim + x] = uint8_t(v);
        ++x;
    }
    if (!end_row()) return false;
    if (rows == 0) {
        std::snprintf(msg, sizeof msg, "%s %d: empty", prefix, sid);
        log_str(msg);
        return false;
    }
    s.w = width;
    s.h = rows;
    return true;
}
int64_t n_sprite(uint8_t* p, int64_t len, int64_t id) {
    Work wk;
    wk.extra = len > 0 ? (len >> 3) : 0;
    if (id < 0 || id >= kMaxSprites) {
        char msg[160];
        std::snprintf(msg, sizeof msg, "sprite: id %lld out of range 0..63", (long long)id);
        log_str(msg);
        return 0;
    }
    const int sid = int(id);
    Sprite s;
    if (!parse_art(p, len, sid, "sprite", s)) return 0;
    g_dev.bank[sid] = s;
    sprite_touch();
    g_dev.zmap_on[sid] = false;   // a new picture drops its depth map; a rejected one keeps both
    return 1;
}
// zsprite(data, id): the depth map for sprite `id`, in the sprite art format and the sprite's own size.
int64_t n_zsprite(uint8_t* p, int64_t len, int64_t id) {
    Work wk;
    wk.extra = len > 0 ? (len >> 3) : 0;
    char msg[160];
    if (id < 0 || id >= kMaxSprites) {
        std::snprintf(msg, sizeof msg, "zsprite: id %lld out of range 0..63", (long long)id);
        log_str(msg);
        return 0;
    }
    const int sid = int(id);
    Sprite m;
    if (!parse_art(p, len, sid, "zsprite", m)) return 0;
    const Sprite& sp = g_dev.bank[sid];
    if (sp.w <= 0 || sp.h <= 0) {
        std::snprintf(msg, sizeof msg, "zsprite %d: sprite %d is empty", sid, sid);
        log_str(msg);
        return 0;
    }
    if (m.w != sp.w || m.h != sp.h) {
        std::snprintf(msg, sizeof msg, "zsprite %d: map is %dx%d, sprite %d is %dx%d", sid, m.w, m.h, sid, sp.w, sp.h);
        log_str(msg);
        return 0;
    }
    for (int j = 0; j < m.h; ++j)
        std::memcpy(g_dev.zmap[sid] + j * kMaxSpriteDim, m.px + j * kMaxSpriteDim, size_t(m.w));
    g_dev.zmap_on[sid] = true;
    return 1;
}
// sget(id, x, y): the colour 0..15 of one pixel of sprite `id`, -1 where it is clear or outside the sprite (the same pixels `spr` draws, unflipped, before the palette map)
int64_t n_sget(int64_t id, int64_t x, int64_t y) {
    if (id < 0 || id >= kMaxSprites) return -1;
    const Sprite& s = g_dev.bank[id];
    if (x < 0 || y < 0 || x >= s.w || y >= s.h) return -1;
    const uint8_t v = s.px[y * kMaxSpriteDim + x];
    return v < 16 ? int64_t(v) : -1;
}
void n_spr(int64_t id, int64_t x, int64_t y, int64_t flags) {
    Work wk;
    if (id < 0 || id >= kMaxSprites) return;
    const Sprite& s = g_dev.bank[id];
    if (s.w <= 0 || s.h <= 0) return;
    x = clampi(x, -4096, 4096);
    y = clampi(y, -4096, 4096);
    const bool dbl = (flags & 4) != 0;
    // The depth map (when depth is on and the sprite has one) is read at the same flipped (sj, si) as the art.
    const uint8_t* zmp = (g_dev.zm && g_dev.zmap_on[id]) ? g_dev.zmap[id] : nullptr;
    // Visit only the source rows/columns whose destination cell touches the screen: clipped pixels are not
    // charged, so walking them would be unbudgeted work.
    const int64_t k = dbl ? 2 : 1;
    auto floor_div = [](int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    const int64_t dx = x - g_dev.cam_x, dy = y - g_dev.cam_y;
    const int j_lo = int(std::max<int64_t>(0, floor_div(-k - dy, k) + 1));
    const int j_hi = int(std::min<int64_t>(s.h, floor_div(kScreenH - dy + k - 1, k)));
    const int i_lo = int(std::max<int64_t>(0, floor_div(-k - dx, k) + 1));
    const int i_hi = int(std::min<int64_t>(s.w, floor_div(kScreenW - dx + k - 1, k)));
    if (!zmp && !g_dev.zm && (!g_dev.away_used || g_dev.away < 0)) {
        // Plain drawing, no depth and no pixel that waits on a shader: whole rows at a time (console/kern/kern.hpp, plan_ARM_SPEED.md P2). The result is the
        // one the pixel loop below gives, and so is the charge: each pixel that is not clear and lands on the screen counts one, the rows return that number.
        const bool rev = (flags & 1) != 0;
        uint8_t* const lpb = g_dev.disp[2] ? g_dev.lp : nullptr;
        // (after a draw with a distance: the pixels of this sprite, which has none, wait on no shader any more: the same rows once more over that plane, every colour 0)
        static const uint8_t kNothing[16] = {};
        uint8_t* const hub = g_dev.away_used ? g_dev.hu : nullptr;
        for (int j = j_lo; j < j_hi; ++j) {
            const uint8_t* const row = s.px + ((flags & 2) ? s.h - 1 - j : j) * kMaxSpriteDim;
            if (!dbl) {
                const int n = i_hi - i_lo;
                if (n <= 0) continue;
                const size_t at = size_t((dy + j) * kScreenW + dx + i_lo);   // in range: the loops' bounds keep every pixel on the screen
                g_px += kern::spr_row(g_dev.fb + at, lpb ? lpb + at : nullptr, row + (rev ? s.w - 1 - i_lo : i_lo), n, rev, g_dev.palmap, g_dev.dl);
                if (hub) kern::spr_row(hub + at, nullptr, row + (rev ? s.w - 1 - i_lo : i_lo), n, rev, kNothing, 0);
                continue;
            }
            // doubled: the cells that lie whole on the screen, a..b-1, go by rows; a cell cut by an edge of the screen takes the pixel way, which clips and charges it
            const int64_t yy = dy + 2 * j;
            int a = i_lo, b = i_hi;
            if (yy < 0 || yy + 2 > kScreenH) b = a;
            else {
                while (a < b && dx + 2 * a < 0) ++a;
                while (b > a && dx + 2 * b > kScreenW) --b;
            }
            for (int i = i_lo; i < i_hi; ++i) {
                if (i == a && a < b) {
                    const size_t at = size_t(yy * kScreenW + dx + 2 * a);
                    const uint8_t* const src = row + (rev ? s.w - 1 - a : a);
                    const int cells = kern::spr_row2(g_dev.fb + at, lpb ? lpb + at : nullptr, src, b - a, rev, g_dev.palmap, g_dev.dl);
                    kern::spr_row2(g_dev.fb + at + kScreenW, lpb ? lpb + at + kScreenW : nullptr, src, b - a, rev, g_dev.palmap, g_dev.dl);
                    if (hub) { kern::spr_row2(hub + at, nullptr, src, b - a, rev, kNothing, 0); kern::spr_row2(hub + at + kScreenW, nullptr, src, b - a, rev, kNothing, 0); }
                    g_px += 4 * int64_t(cells);
                    i = b - 1;
                    continue;
                }
                const uint8_t v = row[rev ? s.w - 1 - i : i];
                if (v != 255) fill_cam(x + 2 * i, y + 2 * j, 2, 2, v);
            }
        }
        return;
    }
    if (!zmp) {   // no depth map: the original loop, unchanged (mode 0 pays nothing for the map)
        for (int j = j_lo; j < j_hi; ++j) {
            const int sj = (flags & 2) ? s.h - 1 - j : j;
            for (int i = i_lo; i < i_hi; ++i) {
                const int si = (flags & 1) ? s.w - 1 - i : i;
                const uint8_t v = s.px[sj * kMaxSpriteDim + si];
                if (v == 255) continue;
                if (!dbl) plot_cam(x + i, y + j, v);
                else fill_cam(x + 2 * i, y + 2 * j, 2, 2, v);
            }
        }
        return;
    }
    for (int j = j_lo; j < j_hi; ++j) {
        const int sj = (flags & 2) ? s.h - 1 - j : j;
        for (int i = i_lo; i < i_hi; ++i) {
            const int si = (flags & 1) ? s.w - 1 - i : i;
            const uint8_t v = s.px[sj * kMaxSpriteDim + si];
            if (v == 255) continue;
            const int off = zmp[sj * kMaxSpriteDim + si];
            if (!dbl) plot_cam(x + i, y + j, v, off);
            else fill_cam(x + 2 * i, y + 2 * j, 2, 2, v, off);
        }
    }
}

// spr_fit(id, x, y, w, h, flags): sprite `id` drawn w pixels wide and h pixels high, its top left corner at (x, y): a picture that comes nearer grows a pixel at a time.
// Pixel (i, j) of the box takes the texel under its own middle, so a box of the sprite's own size gives spr's picture and a cut box shows exactly the pixels an uncut
// one shows there. Flags 1 and 2 mirror as in spr; 8 draws every second pixel only, like the black fields of a chessboard that lies still on the screen, so what is
// behind can be seen (a tree between the camera and the player). The whole visible box is charged, clear pixels too (they are visited), like a rect of that size.
void n_spr_fit(int64_t id, int64_t x, int64_t y, int64_t w, int64_t h, int64_t flags) {
    Work wk;
    if (id < 0 || id >= kMaxSprites) return;
    const Sprite& s = g_dev.bank[id];
    if (s.w <= 0 || s.h <= 0) return;
    x = clampi(x, -4096, 4096);
    y = clampi(y, -4096, 4096);
    w = clampi(w, 0, 4096);
    h = clampi(h, 0, 4096);
    const int dx = int(x - g_dev.cam_x), dy = int(y - g_dev.cam_y), bw = int(w), bh = int(h);
    const int i0 = std::max(0, -dx), i1 = std::min(bw, kScreenW - dx);   // the columns and rows of the box that lie on the screen
    const int j0 = std::max(0, -dy), j1 = std::min(bh, kScreenH - dy);
    if (i1 <= i0 || j1 <= j0) return;
    const int n = i1 - i0;
    uint8_t col[kScreenW], line[kScreenW], board[kScreenW];
    const bool sieve = (flags & 8) != 0;
    for (int i = 0; i < n; ++i) {
        const int si = ((2 * (i0 + i) + 1) * s.w) / (2 * bw);   // below 2 * 4096 * 32: fits
        col[i] = uint8_t((flags & 1) ? s.w - 1 - si : si);
    }
    const bool plain = !g_dev.zm && (!g_dev.away_used || g_dev.away < 0);
    const uint8_t* zmp = (g_dev.zm && g_dev.zmap_on[id]) ? g_dev.zmap[id] : nullptr;
    static const uint8_t kNothing[16] = {};
    int have = -1;   // the source row `line` holds
    for (int j = j0; j < j1; ++j) {
        int sj = ((2 * j + 1) * s.h) / (2 * bh);
        if (flags & 2) sj = s.h - 1 - sj;
        const uint8_t* const row = s.px + sj * kMaxSpriteDim;
        if (plain) {
            if (sj != have) { for (int i = 0; i < n; ++i) line[i] = row[col[i]]; have = sj; }
            const size_t at = size_t((dy + j) * kScreenW + dx + i0);   // on the screen: the bounds above
            const uint8_t* put = line;
            if (sieve) { for (int i = 0; i < n; ++i) board[i] = ((dx + i0 + i + dy + j) & 1) ? uint8_t(255) : line[i]; put = board; }
            kern::spr_row(g_dev.fb + at, g_dev.disp[2] ? g_dev.lp + at : nullptr, put, n, false, g_dev.palmap, g_dev.dl);
            if (g_dev.away_used) kern::spr_row(g_dev.hu + at, nullptr, put, n, false, kNothing, 0);   // as in spr: these pixels wait on no shader any more
            continue;
        }
        for (int i = 0; i < n; ++i) {
            const uint8_t v = row[col[i]];
            if (v == 255 || (sieve && ((dx + i0 + i + dy + j) & 1))) continue;
            plot_cam(x + i0 + i, y + j, v, zmp ? zmp[sj * kMaxSpriteDim + col[i]] : 0);
        }
    }
    g_px = int64_t(n) * (j1 - j0);
}

// ---- text ----
void n_cursor(int64_t x, int64_t y) {
    g_dev.cur_x = clampi(x, -4096, 4096);
    g_dev.cur_y = clampi(y, -4096, 4096);
    g_dev.cur_x0 = g_dev.cur_x;
}
void n_textscale(int64_t s) { g_dev.tscale = int(clampi(s, 1, 4)); }

void glyph(int ch, int64_t x, int64_t y) {
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    if (ch < 32 || ch > 126) ch = '?';
    const uint16_t g = kFont3x5[ch - 32];
    const int s = g_dev.tscale;
    for (int r = 0; r < 5; ++r)
        for (int c = 0; c < 3; ++c)
            if ((g >> (3 * (4 - r) + (2 - c))) & 1) fill_cam(x + c * s, y + r * s, s, s, g_dev.pen);
}
}  // namespace
void device_label(uint8_t* idx, uint8_t* lvl, const char* text, int x, int y) {
    const int n = int(std::strlen(text));
    for (int yy = y - 1; yy < y + 6; ++yy)
        for (int xx = x - 1; xx < x + 4 * n; ++xx)
            if (xx >= 0 && xx < kScreenW && yy >= 0 && yy < kScreenH) { idx[yy * kScreenW + xx] = g_dev.palmap[0]; lvl[yy * kScreenW + xx] = 255; }
    for (int i = 0; i < n; ++i) {
        int ch = uint8_t(text[i]);
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (ch < 32 || ch > 126) ch = '?';
        const uint16_t g = kFont3x5[ch - 32];
        for (int r = 0; r < 5; ++r)
            for (int c = 0; c < 3; ++c)
                if ((g >> (3 * (4 - r) + (2 - c))) & 1) {
                    const int xx = x + 4 * i + c, yy = y + r;
                    if (xx >= 0 && xx < kScreenW && yy >= 0 && yy < kScreenH) { idx[yy * kScreenW + xx] = g_dev.palmap[7]; lvl[yy * kScreenW + xx] = 255; }
                }
    }
}
namespace {
constexpr int64_t kTextMax = 4096;        // glyphs drawn per text call (the cursor still advances for every byte)
constexpr int64_t kCursorLimit = int64_t(1) << 30;
inline void keep_cursor() {
    g_dev.cur_x = clampi(g_dev.cur_x, -kCursorLimit, kCursorLimit);
    g_dev.cur_y = clampi(g_dev.cur_y, -kCursorLimit, kCursorLimit);
}
int64_t n_text(uint8_t* p, int64_t len) {
    Work wk;
    if (!p || len <= 0) return g_dev.cur_x;
    wk.extra = len >> 2;
    const int s = g_dev.tscale;
    for (int64_t i = 0; i < len; ++i) {
        if (p[i] == '\n') {
            g_dev.cur_x = g_dev.cur_x0;
            g_dev.cur_y += 6 * s;
            continue;
        }
        if (i < kTextMax) glyph(p[i], g_dev.cur_x, g_dev.cur_y);   // glyphs drawn for the first kTextMax bytes only
        g_dev.cur_x += 4 * s;
        keep_cursor();
    }
    keep_cursor();
    return g_dev.cur_x;
}
int64_t n_textw(uint8_t* p, int64_t len) {
    Work wk;
    if (!p || len <= 0) return 0;
    wk.extra = len >> 2;
    const int s = g_dev.tscale;
    int64_t chars = 0, best = 0;
    for (int64_t i = 0; i < len; ++i) {
        if (p[i] == '\n') { chars = 0; continue; }
        ++chars;
        best = std::max<int64_t>(best, chars);
    }
    return best > 0 ? best * 4 * s - s : 0;
}
int64_t draw_digits(int64_t v, int64_t minw) {
    Work wk;
    char buf[40];
    int n = 0;
    const bool neg = v < 0;
    uint64_t u = neg ? uint64_t(0) - uint64_t(v) : uint64_t(v);
    do { buf[n++] = char('0' + u % 10); u /= 10; } while (u && n < 20);
    while (n < minw && n < 20) buf[n++] = '0';
    if (neg) buf[n++] = '-';
    const int s = g_dev.tscale;
    for (int i = n - 1; i >= 0; --i) {
        glyph(buf[i], g_dev.cur_x, g_dev.cur_y);
        g_dev.cur_x += 4 * s;
    }
    keep_cursor();
    return g_dev.cur_x;
}
int64_t n_num(int64_t v) { return draw_digits(v, 1); }
int64_t n_numz(int64_t v, int64_t digits) { return draw_digits(v, clampi(digits, 1, 19)); }

// ---- palette map and camera ----
void n_pal(int64_t c, int64_t to) { g_dev.palmap[c & 15] = uint8_t(to & 15); }
void n_palreset() { for (int i = 0; i < kPaletteSize; ++i) g_dev.palmap[i] = uint8_t(i); }

// ---- the 16 colours (plan_CART_PALETTES 1) ----
namespace {
// One parsed palette text: 16 colours, their glow marks (0..6) and warmth.
struct ParsedPalette {
    uint8_t rgb[48];
    uint8_t glow[16];   // 16 * mark: 0..96
    uint8_t warm[16];
};
constexpr int64_t kPaletteTextMax = 1024;

bool is_space(unsigned char ch) { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'; }

// Reads the text of palette() and palette_fade(). All or nothing: false after exactly one log line, with `out` unusable.
// `who` names the native in the log line. Slot numbers in a message count from 0.
bool parse_palette(const uint8_t* p, int64_t len, const char* who, ParsedPalette& out) {
    char msg[200];
    if (len > kPaletteTextMax) {
        std::snprintf(msg, sizeof msg, "%s: text too large (max %lld bytes)", who, (long long)kPaletteTextMax);
        log_str(msg);
        return false;
    }
    if (!p || len < 0) len = 0;
    int64_t i = 0;
    auto skip = [&]() { while (i < len && is_space(p[i])) ++i; };
    skip();
    if (i >= len) {
        std::snprintf(msg, sizeof msg, "%s: empty", who);
        log_str(msg);
        return false;
    }
    if (len - i >= 7) {   // "default" alone (surrounding white space allowed) is the console palette
        int64_t e = len;
        while (e > i && is_space(p[e - 1])) --e;
        if (e - i == 7 && std::memcmp(p + i, "default", 7) == 0) {
            for (int c = 0; c < 16; ++c) {
                for (int k = 0; k < 3; ++k) out.rgb[c * 3 + k] = kPaletteRGBA[c * 4 + k];
                out.glow[c] = kPaletteGlow[c];
                out.warm[c] = kPaletteGlow[16 + c];
            }
            return true;
        }
    }
    int n = 0;
    while (i < len) {
        const int64_t t0 = i;
        while (i < len && !is_space(p[i])) ++i;
        const int64_t tn = i - t0;   // the token, p[t0 .. i)
        // the token as the log shows it: at most 24 bytes, quoted
        char tok[32];
        const int64_t shown = tn < 24 ? tn : 24;
        std::memcpy(tok, p + t0, size_t(shown));
        tok[shown] = 0;
        for (int64_t k = 0; k < shown; ++k) if (static_cast<unsigned char>(tok[k]) < 32 || static_cast<unsigned char>(tok[k]) > 126) tok[k] = '?';
        int64_t q = t0;
        if (q < i && p[q] == '#') ++q;
        int64_t hx = 0;
        int v[6] = {0, 0, 0, 0, 0, 0};
        while (q + hx < i && p[q + hx] != '*' && p[q + hx] != ':') {
            const int h = hexval(p[q + hx]);
            if (h < 0 || h == 255 || hx >= 6) { hx = 7; break; }
            v[hx++] = h;
        }
        if (hx != 6) {
            std::snprintf(msg, sizeof msg, "%s: colour %d '%s': want 6 hex digits", who, n, tok);
            log_str(msg);
            return false;
        }
        q += 6;
        int mark = 0;
        if (q < i && p[q] == '*') {
            if (!(q + 1 < i && p[q + 1] >= '0' && p[q + 1] <= '6' && (q + 2 == i || p[q + 2] == ':'))) {
                std::snprintf(msg, sizeof msg, "%s: colour %d '%s': glow is *0 to *6", who, n, tok);
                log_str(msg);
                return false;
            }
            mark = p[q + 1] - '0';
            q += 2;
        }
        if (q < i) {
            bool ok = p[q] == ':' && i - q >= 2 && i - q <= 11 && p[q + 1] >= 'A' && p[q + 1] <= 'Z';
            for (int64_t k = q + 2; ok && k < i; ++k)
                ok = (p[k] >= 'A' && p[k] <= 'Z') || (p[k] >= '0' && p[k] <= '9') || p[k] == '_';
            if (!ok) {
                std::snprintf(msg, sizeof msg, "%s: colour %d: name is up to 10 of A-Z 0-9 _", who, n);
                log_str(msg);
                return false;
            }
        }
        if (n < 16) {
            const int r = v[0] * 16 + v[1], g = v[2] * 16 + v[3], b = v[4] * 16 + v[5];
            out.rgb[n * 3] = uint8_t(r);
            out.rgb[n * 3 + 1] = uint8_t(g);
            out.rgb[n * 3 + 2] = uint8_t(b);
            out.glow[n] = uint8_t(mark * 16);
            out.warm[n] = warmth_of(r, g, b);
        }
        ++n;
        skip();
    }
    if (n != 16) {
        std::snprintf(msg, sizeof msg, "%s: %d colours, want 16", who, n);
        log_str(msg);
        return false;
    }
    return true;
}
}  // namespace

// palette(data): sets all 16 colours with their glow, and makes them the base. 1, or 0 and a log line for bad text.
int64_t n_palette(uint8_t* p, int64_t len) {
    Work wk;
    wk.extra = len > 0 ? (len >> 3) : 0;
    ParsedPalette pp;
    if (!parse_palette(p, len, "palette", pp)) return 0;
    Device& d = g_dev;
    std::memcpy(d.pal_base_rgb, pp.rgb, sizeof d.pal_base_rgb);
    std::memcpy(d.pal_base_glow, pp.glow, sizeof pp.glow);
    std::memcpy(d.pal_base_warm, pp.warm, sizeof pp.warm);
    for (int i = 0; i < kPaletteSize; ++i) {
        for (int c = 0; c < 3; ++c) d.pal_rgba[i * 4 + c] = pp.rgb[i * 3 + c];
        d.pal_rgba[i * 4 + 3] = 255;
        d.pal_glow[i] = pp.glow[i];
        d.pal_glow[16 + i] = pp.warm[i];
    }
    vox::set_base_palette(pp.rgb, pp.glow);
    return 1;
}
// palette_fade(data, t): shows the mix of the base (t = 0) and `data` (t = 256), t clamped. The base does not move, so a
// fade never drifts: every call mixes from the base, never from what is shown.
int64_t n_palette_fade(uint8_t* p, int64_t len, int64_t t) {
    Work wk;
    wk.extra = len > 0 ? (len >> 3) : 0;
    ParsedPalette pp;
    if (!parse_palette(p, len, "palette_fade", pp)) return 0;
    const int64_t k = clampi(t, 0, 256);
    Device& d = g_dev;
    auto mix = [k](int a, int b) { return uint8_t((int64_t(a) * (256 - k) + int64_t(b) * k + 128) >> 8); };
    for (int i = 0; i < kPaletteSize; ++i) {
        for (int c = 0; c < 3; ++c) d.pal_rgba[i * 4 + c] = mix(d.pal_base_rgb[i * 3 + c], pp.rgb[i * 3 + c]);
        d.pal_rgba[i * 4 + 3] = 255;
        d.pal_glow[i] = mix(d.pal_base_glow[i], pp.glow[i]);
        d.pal_glow[16 + i] = mix(d.pal_base_warm[i], pp.warm[i]);
    }
    return 1;
}
// palette_set(i, rgb): shows rgb (0xRRGGBB) in slot i & 15 until the next palette() or palette_fade(). Its glow stays.
void n_palette_set(int64_t i, int64_t rgb) {
    Device& d = g_dev;
    const int s = int(i & 15);
    const int r = int((rgb >> 16) & 255), g = int((rgb >> 8) & 255), b = int(rgb & 255);
    d.pal_rgba[s * 4] = uint8_t(r);
    d.pal_rgba[s * 4 + 1] = uint8_t(g);
    d.pal_rgba[s * 4 + 2] = uint8_t(b);
    d.pal_rgba[s * 4 + 3] = 255;
    d.pal_glow[16 + s] = warmth_of(r, g, b);
}

namespace {
// Relative luminance of a colour from its squared channels (the integer stand-in for gamma 2), scaled by 10^4 * 255^2;
// kLumK is the 0.05 of the contrast formula at the same scale. contrast(a, b) >= n is (hi + K) >= n * (lo + K).
int64_t lum_of(const uint8_t* c) {
    const int64_t r = c[0], g = c[1], b = c[2];
    return 2126 * r * r + 7152 * g * g + 722 * b * b;
}
constexpr int64_t kLumK = 500 * 255 * 255;   // 0.05 * 10^4 * 255^2
bool contrast_ge(int64_t ya, int64_t yb, int64_t n) {
    const int64_t hi = ya > yb ? ya : yb, lo = ya > yb ? yb : ya;
    return hi + kLumK >= n * (lo + kLumK);
}
}  // namespace

// palette_ui(slot): the slot of this game's palette to use where a console screen would use `slot` (shared overlays).
int64_t n_palette_ui(int64_t slot) {
    const int sl = int(slot & 15);
    const Device& d = g_dev;
    bool console = true;
    for (int i = 0; i < kPaletteSize && console; ++i)
        for (int c = 0; c < 3; ++c)
            if (d.pal_rgba[i * 4 + c] != kPaletteRGBA[i * 4 + c]) { console = false; break; }
    if (console) return sl;
    int64_t y[16];
    int dark = 0, light = 0;
    for (int i = 0; i < kPaletteSize; ++i) {
        y[i] = lum_of(d.pal_rgba + i * 4);
        if (y[i] < y[dark]) dark = i;
        if (y[i] > y[light]) light = i;
    }
    // "Nearest" to the console's colour for the slot, in the icon decoder's distance.
    auto nearest = [&](int want, const bool* ok, int fallback) {
        int best = fallback;
        int64_t bd = INT64_MAX;
        for (int i = 0; i < kPaletteSize; ++i) {
            if (!ok[i]) continue;
            const int64_t dr = int(d.pal_rgba[i * 4]) - int(kPaletteRGBA[want * 4]);
            const int64_t dg = int(d.pal_rgba[i * 4 + 1]) - int(kPaletteRGBA[want * 4 + 1]);
            const int64_t db = int(d.pal_rgba[i * 4 + 2]) - int(kPaletteRGBA[want * 4 + 2]);
            const int64_t dist = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
            if (dist < bd) { bd = dist; best = i; }
        }
        return best;
    };
    if (sl == 0) return dark;
    bool ok[16];
    int pick[3];
    pick[0] = dark;
    for (int s = 1; s <= 2; ++s) {
        for (int i = 0; i < kPaletteSize; ++i) ok[i] = contrast_ge(y[i], y[light], 7);
        pick[s] = nearest(s, ok, dark);
    }
    if (sl <= 2) return pick[sl];
    for (int i = 0; i < kPaletteSize; ++i)
        ok[i] = contrast_ge(y[i], y[pick[0]], 5) && contrast_ge(y[i], y[pick[1]], 5) && contrast_ge(y[i], y[pick[2]], 5);
    return nearest(sl, ok, light);
}

void n_camera(int64_t x, int64_t y) {
    g_dev.cam_x = clampi(x, -4096, 4096);
    g_dev.cam_y = clampi(y, -4096, 4096);
}

// ---- input ----
int64_t n_btn(int64_t b) { return (b >= 0 && b < 20) ? int64_t((g_dev.btn_now >> b) & 1u) : 0; }
int64_t n_btnp(int64_t b) {
    return (b >= 0 && b < 20) ? int64_t(((g_dev.btn_now & ~g_dev.btn_prev) >> b) & 1u) : 0;
}

int64_t n_stick(int64_t n, int64_t axis) {
    return (n >= 0 && n < 2 && axis >= 0 && axis < 2) ? int64_t(g_dev.axes[n * 2 + axis]) : 0;
}

// ---- audio ----
void n_voice(int64_t wave, int64_t vol) {
    // wave + 8: the same wave, soft (kAudioSoft). What no wave is stays what it was: below 0 the square, 5 to 7 and above 15 the noise
    const int w = int(clampi(wave, 0, 16));
    g_dev.vwave = (w & 8) ? (std::min(w & 7, 4) | kAudioSoft) : std::min(w, 4);
    g_dev.vvol = int(clampi(vol, 0, 15));
}
void n_tone(int64_t f0, int64_t f1, int64_t ms) {
    if (g_dev.aq_n >= kMaxAudioEvents) return;
    int32_t* e = g_dev.aq + g_dev.aq_n * kAudioFields;
    e[0] = g_dev.vwave;
    e[1] = int32_t(clampi(f0, 20, 20000));
    e[2] = int32_t(clampi(f1, 20, 20000));
    e[3] = int32_t(clampi(ms, 1, (g_dev.vwave & kAudioSoft) ? kSoftMaxMs : 2000));
    e[4] = g_dev.vvol;
    ++g_dev.aq_n;
}
void n_beep(int64_t f, int64_t ms) { n_tone(f, f, ms); }

// ---- rng, frame, saves, log ----
uint32_t xorshift32() {
    uint32_t x = g_dev.rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_dev.rng = x;
    return x;
}
int64_t n_rnd(int64_t n) { return n <= 0 ? 0 : int64_t(xorshift32() % uint64_t(n)); }
void n_seed(int64_t s) {
    const uint32_t v = uint32_t(s);
    g_dev.rng = v ? v : 0x12345678u;
}
int64_t n_frame() { return g_dev.frame_no; }
void n_save(int64_t slot, int64_t v) {
    if (slot < 0 || slot >= kSaveSlots) return;
    g_dev.saves[slot] = int32_t(clampi(v, INT32_MIN, INT32_MAX));
    g_dev.save_dirty = 1;
}
int64_t n_load(int64_t slot) { return (slot >= 0 && slot < kSaveSlots) ? g_dev.saves[slot] : 0; }
void n_trace(uint8_t* p, int64_t len) {
    if (!p || len <= 0) { log_line("", 0); return; }
    log_line(reinterpret_cast<const char*>(p), size_t(len > kLogLineMax ? kLogLineMax : len));
}
void n_tracen(int64_t v) { log_str(std::to_string((long long)v)); }

// ---- depth ----
void n_zmode(int64_t m) { g_dev.zm = int(m & 15); }
void n_zclear(int64_t z) {
    Work wk;
    std::memset(g_dev.zb, int(clampi(z, 0, 255)), sizeof g_dev.zb);
    g_dev.zhid = 0;
    g_px = kFbBytes;
}
void n_zdepth(int64_t z) {
    g_dev.zz = int(clampi(z, -4096, 4096));
    g_dev.zkl = g_dev.zkr = 0;
}
void n_ztent(int64_t x, int64_t z, int64_t kl, int64_t kr) {
    g_dev.zax = clampi(x, -4096, 4096);
    g_dev.zz = int(clampi(z, -4096, 4096));
    g_dev.zkl = int(clampi(kl, -4096, 4096));
    g_dev.zkr = int(clampi(kr, -4096, 4096));
}
int64_t n_zget(int64_t x, int64_t y) {
    x = clampi(x, -4096, 4096) - g_dev.cam_x;
    y = clampi(y, -4096, 4096) - g_dev.cam_y;
    if (uint64_t(x) >= uint64_t(kScreenW) || uint64_t(y) >= uint64_t(kScreenH)) return 0;
    return g_dev.zb[y * kScreenW + x];
}
int64_t n_zhidden() { return g_dev.zhid; }

// ---- display (plan_DISPLAY.md 1.1): one byte, no Work object; the host reads it after the tick ----
void n_backlight(int64_t level) { g_dev.disp[1] = uint8_t(clampi(level, 0, 100)); }
// light(level) (plan_DISPLAY.md 1.2): the first call opts in (the plane starts all ambient), later draws latch `level`.
void n_light(int64_t level) {
    if (!g_dev.disp[2]) { std::memset(g_dev.lp, 255, sizeof g_dev.lp); g_dev.disp[2] = 1; }
    g_dev.dl = level < 0 ? 255 : uint8_t(std::min<int64_t>(level, 100));
}

// ---- bootloader catalog, BMP icons, and cart launch handoff ----
int64_t n_cart_count() { return int64_t(catalog_count()); }

int64_t n_cart_draw_name(int64_t idx) {
    Work wk;
    if (idx < 0 || idx > INT32_MAX) return g_dev.cur_x;
    const CatalogEntry* e = catalog_at(int(idx));
    if (!e || e->title.empty()) return g_dev.cur_x;
    const std::string& t = e->title;
    const int64_t len = int64_t(t.size());
    wk.extra = len >> 2;
    const int s = g_dev.tscale;
    for (int64_t i = 0; i < len; ++i) {
        const unsigned char ch = static_cast<unsigned char>(t[size_t(i)]);
        if (ch == '\n') {
            g_dev.cur_x = g_dev.cur_x0;
            g_dev.cur_y += 6 * s;
            continue;
        }
        if (i < kTextMax) glyph(ch, g_dev.cur_x, g_dev.cur_y);
        g_dev.cur_x += 4 * s;
        keep_cursor();
    }
    keep_cursor();
    return g_dev.cur_x;
}

int64_t n_cart_name_w(int64_t idx) {
    if (idx < 0 || idx > INT32_MAX) return 0;
    const CatalogEntry* e = catalog_at(int(idx));
    if (!e || e->title.empty()) return 0;
    const int s = g_dev.tscale;
    const int64_t chars = int64_t(e->title.size());
    return chars > 0 ? chars * 4 * s - s : 0;
}

int64_t n_cart_has_icon(int64_t idx) {
    if (idx < 0 || idx > INT32_MAX) return 0;
    const CatalogEntry* e = catalog_at(int(idx));
    return (e && e->has_icon && e->icon.valid()) ? 1 : 0;
}

int64_t n_cart_load_icon(int64_t idx, int64_t slot) {
    Work wk;
    if (idx < 0 || idx > INT32_MAX || slot < 0 || slot >= kMaxSprites) return 0;
    const CatalogEntry* e = catalog_at(int(idx));
    if (!e || !e->has_icon || !e->icon.valid()) return 0;
    if (e->icon.w > kMaxSpriteDim || e->icon.h > kMaxSpriteDim) return 0;
    Sprite s;
    s.w = e->icon.w;
    s.h = e->icon.h;
    std::memset(s.px, 255, sizeof s.px);
    for (int y = 0; y < s.h; ++y) {
        std::memcpy(s.px + y * kMaxSpriteDim, e->icon.px.data() + size_t(y) * size_t(s.w), size_t(s.w));
    }
    g_dev.bank[int(slot)] = s;
    sprite_touch();
    g_dev.zmap_on[int(slot)] = false;
    wk.extra = int64_t(s.w * s.h) >> 3;
    return 1;
}

int64_t n_cart_draw_icon(int64_t idx, int64_t x, int64_t y) {
    Work wk;
    if (idx < 0 || idx > INT32_MAX) return 0;
    const CatalogEntry* e = catalog_at(int(idx));
    if (!e || !e->has_icon || !e->icon.valid()) return 0;
    x = clampi(x, -4096, 4096);
    y = clampi(y, -4096, 4096);
    const DecodedIcon& ic = e->icon;
    const int64_t dx = x - g_dev.cam_x;
    const int64_t dy = y - g_dev.cam_y;
    const int j_lo = int(std::max<int64_t>(0, -dy));
    const int j_hi = int(std::min<int64_t>(ic.h, kScreenH - dy));
    const int i_lo = int(std::max<int64_t>(0, -dx));
    const int i_hi = int(std::min<int64_t>(ic.w, kScreenW - dx));
    for (int j = j_lo; j < j_hi; ++j) {
        const uint8_t* row = ic.px.data() + size_t(j) * size_t(ic.w);
        for (int i = i_lo; i < i_hi; ++i) {
            const uint8_t v = row[i];
            if (v == 255) continue;
            plot_cam(x + i, y + j, v);
        }
    }
    return 1;
}

int64_t n_cart_launch(int64_t idx) {
    if (idx < 0 || idx > INT32_MAX) return 0;
    return int64_t(catalog_request_launch(int(idx)));
}

int64_t n_cart_launch_name(uint8_t* p, int64_t len) {
    if (!p || len <= 0 || len > 64) return 0;
    return int64_t(catalog_request_launch_name(reinterpret_cast<const char*>(p), size_t(len)));
}

// ---- runtime version & bootloader-only cart market natives ----
int64_t draw_ascii_at(const std::string& text, int64_t x, int64_t y) {
    Work wk;
    g_dev.cur_x = clampi(x, -4096, 4096);
    g_dev.cur_y = clampi(y, -4096, 4096);
    g_dev.cur_x0 = g_dev.cur_x;
    const int64_t len = int64_t(text.size());
    wk.extra = len >> 2;
    const int s = g_dev.tscale;
    for (int64_t i = 0; i < len; ++i) {
        const unsigned char ch = static_cast<unsigned char>(text[size_t(i)]);
        if (ch == '\n') {
            g_dev.cur_x = g_dev.cur_x0;
            g_dev.cur_y += 6 * s;
            continue;
        }
        if (i < kTextMax) glyph(ch, g_dev.cur_x, g_dev.cur_y);
        g_dev.cur_x += 4 * s;
        keep_cursor();
    }
    keep_cursor();
    return g_dev.cur_x;
}

int64_t n_runtime_version() {
    return int64_t(kRuntimeVersion);
}

int64_t n_runtime_draw_version(int64_t x, int64_t y) {
    std::string label = "v";
    label += kRuntimeVersionStr;
    return draw_ascii_at(label, x, y);
}

int64_t n_market_available() {
    return (market_is_bootloader_mode() && market_is_enabled()) ? 1 : 0;
}

int64_t n_market_state() {
    if (!market_is_bootloader_mode()) return 0;
    return int64_t(market_get_state());
}

int64_t n_market_refresh() {
    if (!market_is_bootloader_mode()) return 0;
    return int64_t(market_request_refresh());
}

int64_t n_market_count() {
    if (!market_is_bootloader_mode()) return 0;
    return int64_t(market_entry_count());
}

int64_t n_market_draw_name(int64_t idx, int64_t x, int64_t y) {
    if (!market_is_bootloader_mode() || idx < 0 || idx > INT32_MAX) return 0;
    const MarketEntry* e = market_entry_at(int(idx));
    if (!e) return 0;
    return draw_ascii_at(e->title, x, y);
}

int64_t n_market_draw_author(int64_t idx, int64_t x, int64_t y) {
    if (!market_is_bootloader_mode() || idx < 0 || idx > INT32_MAX) return 0;
    const MarketEntry* e = market_entry_at(int(idx));
    if (!e) return 0;
    return draw_ascii_at(e->author, x, y);
}

int64_t n_market_draw_tag(int64_t idx, int64_t x, int64_t y) {
    if (!market_is_bootloader_mode() || idx < 0 || idx > INT32_MAX) return 0;
    const MarketEntry* e = market_entry_at(int(idx));
    if (!e) return 0;
    return draw_ascii_at(e->tag, x, y);
}

int64_t n_market_draw_version(int64_t idx, int64_t x, int64_t y) {
    if (!market_is_bootloader_mode() || idx < 0 || idx > INT32_MAX) return 0;
    const MarketEntry* e = market_entry_at(int(idx));
    if (!e) return 0;
    std::string label = "v";
    label += e->version;
    return draw_ascii_at(label, x, y);
}

int64_t n_market_icon(int64_t idx, int64_t slot) {
    Work wk;
    if (!market_is_bootloader_mode() || idx < 0 || idx > INT32_MAX || slot < 0 || slot >= kMaxSprites) return 0;
    const MarketEntry* e = market_entry_at(int(idx));
    if (!e || !e->has_icon || !e->icon.valid()) return 0;
    if (e->icon.w > kMaxSpriteDim || e->icon.h > kMaxSpriteDim) return 0;
    Sprite s;
    s.w = e->icon.w;
    s.h = e->icon.h;
    std::memset(s.px, 255, sizeof s.px);
    for (int y = 0; y < s.h; ++y) {
        std::memcpy(s.px + y * kMaxSpriteDim, e->icon.px.data() + size_t(y) * size_t(s.w), size_t(s.w));
    }
    g_dev.bank[int(slot)] = s;
    sprite_touch();
    g_dev.zmap_on[int(slot)] = false;
    wk.extra = int64_t(s.w * s.h) >> 3;
    return 1;
}

int64_t n_market_installed(int64_t idx) {
    if (!market_is_bootloader_mode() || idx < 0 || idx > INT32_MAX) return 0;
    return int64_t(market_installed_status(int(idx)));
}

int64_t n_market_info(int64_t idx, int64_t field) {
    if (!market_is_bootloader_mode()) return 0;
    if (idx == -1) {
        switch (field) {
            case 0: return int64_t(market_get_latest_runtime());
            case 1: return int64_t(market_get_last_error());
            case 2: return int64_t(market_get_last_installed_idx());
            default: return 0;
        }
    }
    if (idx < 0 || idx > INT32_MAX) return 0;
    const MarketEntry* e = market_entry_at(int(idx));
    if (!e) return 0;
    switch (field) {
        case 0: return int64_t(e->size_bytes);
        case 1: return int64_t(e->version_code);
        case 2: return int64_t(market_installed_version_code(int(idx)));
        case 3: return int64_t(e->min_runtime_version);
        case 4: return e->official_verified ? 1 : 0;
        case 5: return int64_t(e->kind);
        case 6: {
            const int s = g_dev.tscale;
            const int64_t chars = int64_t(e->title.size());
            return chars > 0 ? chars * 4 * s - s : 0;
        }
        default: return 0;
    }
}

int64_t n_market_install(int64_t idx) {
    if (!market_is_bootloader_mode() || idx < 0 || idx > INT32_MAX) return 0;
    return int64_t(market_request_install(int(idx)));
}

int64_t n_market_launch(int64_t idx) {
    if (!market_is_bootloader_mode() || idx < 0 || idx > INT32_MAX) return 0;
    return int64_t(market_request_launch(int(idx)));
}

int64_t n_market_progress() {
    if (!market_is_bootloader_mode()) return 0;
    return int64_t(market_get_progress());
}

// ------------------------------------------------------------------ global leaderboards (market-synced carts)
int64_t n_lb_available() {
    return lb_is_available() ? 1 : 0;
}

int64_t n_lb_status() {
    if (!lb_is_available()) return 0;
    return int64_t(lb_get_status());
}

int64_t n_lb_board(uint8_t* p, int64_t len) {
    if (len < 0) return 0;
    if (len == 0) return int64_t(lb_set_board("", 0));
    if (!p) return 0;
    return int64_t(lb_set_board(reinterpret_cast<const char*>(p), size_t(len)));
}

int64_t n_lb_fetch(uint8_t* p, int64_t len) {
    if (!lb_is_available() || len < 0) return 0;
    if (len == 0) return int64_t(lb_request_fetch("", 0));
    if (!p) return 0;
    return int64_t(lb_request_fetch(reinterpret_cast<const char*>(p), size_t(len)));
}

int64_t n_lb_submit(uint8_t* p, int64_t len, int64_t score) {
    if (!lb_is_available() || !p || len <= 0) return 0;
    return int64_t(lb_request_submit(reinterpret_cast<const char*>(p), size_t(len), score));
}

int64_t n_lb_count() {
    if (!lb_is_available()) return 0;
    return int64_t(lb_entry_count());
}

int64_t n_lb_rank(int64_t idx) {
    if (!lb_is_available() || idx < 0 || idx > INT32_MAX) return 0;
    const LbEntry* e = lb_entry_at(int(idx));
    return e ? int64_t(e->rank) : 0;
}

int64_t n_lb_score(int64_t idx) {
    if (!lb_is_available() || idx < 0 || idx > INT32_MAX) return 0;
    const LbEntry* e = lb_entry_at(int(idx));
    return e ? e->score : 0;
}

int64_t n_lb_draw_name(int64_t idx, int64_t x, int64_t y) {
    if (!lb_is_available() || idx < 0 || idx > INT32_MAX) return 0;
    const LbEntry* e = lb_entry_at(int(idx));
    if (!e) return 0;
    return draw_ascii_at(e->tag, x, y);
}

int64_t n_lb_name_char(int64_t idx, int64_t pos) {
    if (!lb_is_available() || idx < 0 || idx > INT32_MAX || pos < 0) return 0;
    const LbEntry* e = lb_entry_at(int(idx));
    if (!e || size_t(pos) >= e->tag.size()) return 0;
    return int64_t(static_cast<unsigned char>(e->tag[size_t(pos)]));
}

int64_t n_lb_my_rank() {
    if (!lb_is_available()) return 0;
    return int64_t(lb_get_my_rank());
}

}  // namespace


// ---- the block renderer (plan_BLOCK_GAME.md section 1): natives 91 to 106, the work is in console_vox.cpp ----
namespace {

void vox_misuse(vox::Misuse m, const char* msg) {
    if (vox::take_misuse(m)) log_line(msg, std::strlen(msg));
}

int64_t n_vox_new(int64_t sx, int64_t sy, int64_t sz) {
    Work wk;
    const int64_t n = vox::new_world(sx, sy, sz, &wk.extra);
    if (n == 0) vox_misuse(vox::kMNew, "vox_new: size refused (sx and sz 16..256, sy 16..64, at most 4194304 cells)");
    return n;
}
int64_t n_vox_get(int64_t x, int64_t y, int64_t z) {
    Work wk;
    wk.extra = 1;
    return vox::get(x, y, z);
}
int64_t n_vox_set(int64_t x, int64_t y, int64_t z, int64_t id) {
    Work wk;
    bool bad = false;
    const int64_t old = vox::set(x, y, z, id, &wk.extra, &bad);
    if (bad) vox_misuse(vox::kMSet, "vox_set: block id 0..127 and a cell inside the world");
    return old;
}
int64_t n_vox_box(int64_t a, int64_t b, int64_t id, int64_t over) {
    Work wk;
    bool bad = false;
    const int64_t n = vox::box(a, b, id, over, &wk.extra, &bad);
    if (bad) vox_misuse(vox::kMBox, "vox_box: block id 0..127, over -1 or 0..127, cells x | y << 8 | z << 16");
    return n;
}
int64_t n_vox_ball(int64_t c, int64_t r, int64_t id, int64_t over) {
    Work wk;
    bool bad = false;
    const int64_t n = vox::ball(c, r, id, over, &wk.extra, &bad);
    if (bad) vox_misuse(vox::kMBall, "vox_ball: block id 0..127, over -1 or 0..127, a cell x | y << 8 | z << 16, radius 0..64");
    return n;
}
int64_t n_vox_tex(uint8_t* p, int64_t len, int64_t t) {
    Work wk;
    wk.extra = len > 0 ? (len >> 3) : 0;
    if (t < 0 || t >= vox::kTextures) {
        vox_misuse(vox::kMTex, "vox_tex: texture 0..159");
        return 0;
    }
    // Every failure is one log line the first time and silent after, like the other vox natives: parse_art logs
    // unconditionally, so its line is taken back when this native has already complained.
    const size_t keep = g_dev.log.size();
    const bool was_full = g_dev.log_full;
    auto quiet_after_first = [&]() {
        if (!vox::take_misuse(vox::kMTex)) {
            g_dev.log.resize(keep);
            g_dev.log_full = was_full;
        }
    };
    Sprite s;
    if (!parse_art(p, len, int(t), "vox_tex", s)) {
        quiet_after_first();
        return 0;
    }
    if (s.w != 8 || s.h != 8) {
        char msg[96];
        std::snprintf(msg, sizeof msg, "vox_tex %d: art is %dx%d, a texture is 8x8", int(t), s.w, s.h);
        log_str(msg);
        quiet_after_first();
        return 0;
    }
    uint8_t art[64];
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) art[y * 8 + x] = s.px[y * kMaxSpriteDim + x];
    return vox::set_texture(t, art) ? 1 : 0;
}
void n_vox_block(int64_t id, int64_t side, int64_t top, int64_t flags) {
    Work wk;
    if (!vox::set_block(id, side, top, flags, &wk.extra))
        vox_misuse(vox::kMBlock, "vox_block: block 1..127 (128..255 a picture for vox_icon alone), textures 0..159");
}
void n_vox_cam(int64_t x, int64_t y, int64_t z) {
    Work wk;
    wk.extra = 1;
    vox::set_cam(x, y, z);
}
void n_vox_look(int64_t yaw, int64_t pitch, int64_t dist, int64_t flags) {
    Work wk;
    wk.extra = 1;
    vox::set_look(yaw, pitch, dist, flags);
}
void n_vox_sky(int64_t high, int64_t low, int64_t night, int64_t lamp) {
    Work wk;
    wk.extra = 1;
    vox::set_sky(high, low, night, lamp);
}
void n_vox_mark(int64_t cell, int64_t crack, int64_t c) {
    Work wk;
    wk.extra = 1;
    if (!vox::set_mark(cell, crack, c)) vox_misuse(vox::kMMark, "vox_mark: a cell x | y << 8 | z << 16, or -1 to clear");
}
int64_t n_vox_draw() {
    Work wk;
    static uint8_t cb[vox::kRays], gl[vox::kRays];
    vox::DrawResult r;
    const auto t_draw0 = std::chrono::steady_clock::now();
    vox::draw(cb, gl, &r);
    if (!r.ok) return 0;
    // the picture is shaded by the light plane: the first draw turns the plane on (anything drawn after it at light 255 stays full)
    if (!g_dev.disp[2]) { std::memset(g_dev.lp, 255, sizeof g_dev.lp); g_dev.disp[2] = 1; }
    const bool lit = true;
    if (g_dev.away_used) { std::memset(g_dev.hu, 0, sizeof g_dev.hu); }   // the CPU's own picture over everything: no sprite waits on a shader
    for (int py = 0; py < vox::kViewRows; ++py) {
        uint8_t* f0 = g_dev.fb + (2 * py) * kScreenW;
        uint8_t* f1 = f0 + kScreenW;
        uint8_t* l0 = g_dev.lp + (2 * py) * kScreenW;
        uint8_t* l1 = l0 + kScreenW;
        const uint8_t* c = cb + py * vox::kViewW;
        const uint8_t* gr = gl + py * vox::kViewW;
        for (int px = 0; px < vox::kViewW; ++px) {
            const uint8_t v = g_dev.palmap[c[px] & 15];
            f0[px] = f1[px] = v;
            if (lit) l0[px] = l1[px] = gr[px];
        }
    }
    wk.extra = r.units;
    g_dev.draw_us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t_draw0).count();
    return 1;
}
int64_t n_vox_pick(int64_t reach) {
    Work wk;
    return vox::pick(reach, &wk.extra);
}
// A place for vox_box, vox_ball, vox_mark and vox_path (docs/guide/40-console/00-ember-pocket.md "Places"). In a vox_new world it is the old
// x | y << 8 | z << 16 when each is 0..255 (so an old cart and a new one pass the same numbers), and a wide place otherwise, which that world refuses
// as it refuses any negative number; in a vox_endless world it is always the wide place (x and z from -134,217,728 to 134,217,727, y 0..126).
int64_t n_at(int64_t x, int64_t y, int64_t z) {
    Work wk;
    wk.extra = 1;
    if (!vox::state().endless && x >= 0 && x < 256 && y >= 0 && y < 256 && z >= 0 && z < 256) return x | (y << 8) | (z << 16);
    return vox::wide_place(x, y, z);
}
int64_t n_vox_endless(int64_t seed) {
    Work wk;
    const int64_t n = vox::endless_new(seed, &wk.extra);
    if (n == 0) vox_misuse(vox::kMNew, "vox_endless: no memory for the window (or a land rule is running)");
    return n;
}
// far(h, block): the answer of an @far function (console_vox_far.hpp): h is 1 + the y of the top block of the cell (0 for none), block its id
int64_t n_far(int64_t h, int64_t block) { return vox::far_pack(h, block); }
// vox_saved(): 0 when everything the player changed is safely stored; else bits: 1 changes are waiting or being written, 2 the store is full or refused them (they stay
// in memory and are tried again), 4 a stored region is damaged (the land there is made new, the region is not overwritten), 8 some changes could not be kept at all,
// 16 the cart's world files reached their total (kRegTotalBytes): a region that is not stored yet is not stored
int64_t n_vox_saved() {
    Work wk;
    wk.extra = 1;
    return vox::reg_saved();
}
// vox_unsaved(x, z): for how many ticks the land there (its region, 512 x 512 blocks) has changes that are not stored; 0 when all of it is stored, 1 << 40 when it cannot be stored (a damaged
// region). What the cart changed t ticks ago is stored when the answer is t or less, whatever it changed there since
int64_t n_vox_unsaved(int64_t x, int64_t z) {
    Work wk;
    wk.extra = 4;
    return vox::reg_unsaved(x, z);
}
// vox_world(id): the number of the next vox_endless world (its changes are stored under it; without this call it is the seed)
int64_t n_vox_world(int64_t id) {
    Work wk;
    wk.extra = 1;
    { int64_t a = 0, b = 0; if (vox::land_active(&a, &b)) return 0; }
    vox::reg_set_world(id);
    return 1;
}
// vox_land(n): the next vox_endless world uses land rule n (at most the cart's newest) for all land nobody has changed; 0 the newest. Returns 1, 0 while a land rule is running
int64_t n_vox_land(int64_t n) {
    Work wk;
    wk.extra = 1;
    { int64_t a = 0, b = 0; if (vox::land_active(&a, &b)) return 0; }
    vox::reg_set_cap(int(n < 0 ? 0 : n > 9999 ? 9999 : n));
    return 1;
}
// vox_world_erase(id): forgets everything stored for world id; the current world (if it is id) starts again from the land rule
int64_t n_vox_world_erase(int64_t id) {
    Work wk;
    wk.extra = 1000;
    { int64_t a = 0, b = 0; if (vox::land_active(&a, &b)) return 0; }
    return vox::reg_erase_world(id);
}
// vox_world_count(): how many worlds the cart has stored (-1 until the answer is here, a few ticks; 0 without a store); vox_world_nth(i): the number of the i-th, ascending (0 outside 0..count-1)
int64_t n_vox_world_count() {
    Work wk;
    wk.extra = 1;
    return vox::reg_world_count();
}
int64_t n_vox_world_nth(int64_t i) {
    Work wk;
    wk.extra = 1;
    return vox::reg_world_nth(i);
}
// the things that sleep with their land (console_vox_things.inc): a record of a kind, a block and four words, kept with the piece it stands in; see the guide's "Things that stay"
int64_t n_thing_put(int64_t kind, int64_t x, int64_t y, int64_t z, int64_t a, int64_t b, int64_t c, int64_t d) {
    Work wk;
    return vox::thing_put(kind, x, y, z, a, b, c, d, &wk.extra);
}
int64_t n_thing_get(int64_t id, int64_t field) {
    Work wk;
    return vox::thing_get(id, field, &wk.extra);
}
int64_t n_thing_set(int64_t id, int64_t field, int64_t value) {
    Work wk;
    return vox::thing_set(id, field, value, &wk.extra);
}
int64_t n_thing_del(int64_t id) {
    Work wk;
    return vox::thing_del(id, &wk.extra);
}
int64_t n_thing_near(int64_t x, int64_t z, int64_t r, int64_t kind) {
    Work wk;
    return vox::thing_near(x, z, r, kind, &wk.extra);
}
int64_t n_thing_nth(int64_t i) {
    Work wk;
    return vox::thing_nth(i, &wk.extra);
}
int64_t n_vox_ready() {
    Work wk;
    return vox::ready_radius(&wk.extra);
}
// vox_sun(x, y, z): the direction towards the light that throws shadows (only the ratios count: whole numbers, 1000 to a unit). Call it once a tick: it works one slice of the sun map's
// sweep (2, 8 or 16 ticks for a whole map). 1 once a map is ready, 0 before. Needs a world.
int64_t n_vox_sun(int64_t x, int64_t y, int64_t z) {
    Work wk;
    wk.extra = 40;
    if (!vox::state().cells) return 0;
    const double d = 0.001;
    const int r = vox::sun_want(float(double(x) * d), float(double(y) * d), float(double(z) * d));
    wk.extra += int64_t(vox::state().sx > 0 ? vox::state().sx : 0) * 2;
    return r;
}
int64_t n_vox_face() {
    Work wk;
    wk.extra = 1;
    return vox::pick_face();
}
void n_vox_at(int64_t x, int64_t y, int64_t z) {
    Work wk;
    wk.extra = 1;
    vox::set_at(x, y, z);
}
void vox_sprite_put(void*, int x, int y, int colour, int level) {
    const int i = y * kScreenW + x;
    if (g_dev.away_used && away_skip(i, g_dev.fb[i])) return;
    g_dev.fb[i] = g_dev.palmap[colour & 15];
    if (g_dev.disp[2]) g_dev.lp[i] = uint8_t(level);
}
// A sprite of a world a shader draws (vox_view, no vox_draw): its pixels carry the sprite's own distance and are decided where the picture is made.
void vox_sprite_put_z(void*, int x, int y, int colour, int level, int z) {
    const int i = y * kScreenW + x;
    Device& d = g_dev;
    d.away_used = true;
    const int old = d.fb[i];
    const uint16_t dz = uint16_t(std::min((z + 1) >> 1, 0xFFFE));
    if (old < 16 && d.hu[i] >= 16 && d.dz[i] <= dz) return;   // a nearer sprite waits here: it stays
    if (old >= 16) d.hu[i] = uint8_t(old);
    d.dz[i] = dz;
    d.fb[i] = d.palmap[colour & 15];
    if (d.disp[2]) d.lp[i] = uint8_t(level);
}
int64_t n_gpu() {
    Work wk;
    if (!shade_host_draws()) return 0;
    return (!vox::has_world() || vox::gpu_settled()) ? 1 : 2;
}
void n_away(int64_t d) {
    Work wk;
    if (d < 0) { g_dev.away = -1; return; }
    g_dev.away = int(std::min<int64_t>(d, 65534 * 2));
    g_dev.away_used = true;
}
int64_t n_vox_view() {
    Work wk;
    if (!vox::has_world()) return 0;
    vox::latch_frame();
    return 1;
}
int64_t n_vox_spr(int64_t id, int64_t w, int64_t h, int64_t flags) {
    Work wk;
    wk.extra = 1;
    vox::Sprite s;
    if (id >= 0 && id < kMaxSprites && g_dev.bank[id].w > 0) {
        s.px = g_dev.bank[id].px;
        s.sw = g_dev.bank[id].w;
        s.sh = g_dev.bank[id].h;
        s.stride = kMaxSpriteDim;
    } else if (id >= kMaxSprites && id < kMaxSprites + vox::kTextures && vox::state().texset[id - kMaxSprites]) {
        s.px = vox::state().tex[id - kMaxSprites];
        s.sw = s.sh = s.stride = 8;
    } else {
        vox_misuse(vox::kMSpr, "vox_spr: id 0..63 is a sprite you made, 64..223 a texture you made");
        return 0;
    }
    const vox::SpriteSink sink{nullptr, &vox_sprite_put, &vox_sprite_put_z};
    return vox::draw_sprite(s, w, h, flags, sink, &wk.extra);
}
// vox_model(m, lo, hi, tex): a box of model m, corners in sixteenths + 128 (x | y << 8 | z << 16), tex: side | top << 8 | 1 << 16 for a box that glows (both corners negative: forget the model).
// vox_body(m, turn, light): the model drawn at vox_at, turn: yaw | pitch << 16 | roll << 32 (4,096 to a turn), light 0..100; returns the pixels drawn.
void n_vox_model(int64_t m, int64_t lo, int64_t hi, int64_t tex) { Work wk; vox::body_model(int(clampi(m, -1, 99)), lo, hi, tex); }
int64_t n_vox_body(int64_t m, int64_t turn, int64_t light) {
    Work wk;
    const vox::SpriteSink sink{nullptr, &vox_sprite_put, &vox_sprite_put_z};
    return vox::body_draw(int(clampi(m, -1, 99)), vox::state().at_x, vox::state().at_y, vox::state().at_z, int(turn & 4095), int((turn >> 16) & 4095), int((turn >> 32) & 4095), int(clampi(light, 0, 100)), sink, &wk.extra);
}
// running liquids (console_vox_flow.hpp)
int64_t n_vox_flow(int64_t src, int64_t run, int64_t how, int64_t meets) {
    Work wk;
    wk.extra = 600;
    if (vox::flow_define(src, run, how, meets)) return 1;
    vox_misuse(vox::kMFlow, "vox_flow: two liquids at most, each with a running block of its own (vox_block flag 1, no plant), after the world is there; 1 to 7 blocks, at least 4 ticks; what two of them make is a still block");
    return 0;
}
int64_t n_vox_level(int64_t x, int64_t y, int64_t z) { Work wk; wk.extra = 2; return vox::flow_level(x, y, z); }
int64_t n_vox_dip(int64_t x, int64_t y, int64_t z) { Work wk; wk.extra = 200; return vox::flow_dip(x, y, z, &wk.extra); }
int64_t n_flow_next() { Work wk; wk.extra = 2; return vox::flow_next(); }
int64_t n_flow_was() { Work wk; wk.extra = 1; return vox::flow_was(); }
void n_vox_icon(int64_t id, int64_t x, int64_t y, int64_t flags) {
    Work wk;
    const bool big = (flags & 1) != 0;
    x = clampi(x, -4096, 4096);
    y = clampi(y, -4096, 4096);
    const int n = big ? 16 : 8;
    if (id < 1 || id >= vox::kPics || !(id < vox::kBlocks ? vox::state().blk[id] : vox::state().pic[id - vox::kBlocks]).set) {
        vox_misuse(vox::kMIcon, "vox_icon: a block 1..127, or a picture 128..255, that vox_block has described");
        return;
    }
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const int c = vox::icon_pixel(id, i, j, big);
            if (c >= 0) plot_cam(x + i, y + j, c);
        }
}

}  // namespace

#include "console_music.inc"

// ------------------------------------------------------------------ registration (2.5)
namespace {

template <class T> constexpr bool kArgOk = std::is_same_v<T, int64_t> || std::is_same_v<T, uint8_t*>;
[[noreturn]] void reg_fail(const char* name, const char* what) {
    std::fprintf(stderr, "console: native '%s' registration error: %s\n", name, what);
    std::abort();
}

// Every console native is registered through NativeShim<Fn>: a noexcept wrapper that turns a host exception into a
// pending trap (BudgetExceeded, "host exception: <what>") instead of letting it unwind through JIT frames (which carry
// no unwind tables) or the interpreter's frames. The shim allocates nothing itself on the exception path.
void shim_host_exception(const char* what) {
    static thread_local char buf[192];
    std::snprintf(buf, sizeof buf, "host exception: %s", what ? what : "unknown exception");
    raise_pending_trap(g_active_ctx, TrapReason::BudgetExceeded, buf);
}

template <auto Fn> struct NativeShim;
template <class R, class... A, R (*Fn)(A...)> struct NativeShim<Fn> {
    static R call(A... a) noexcept {
        try {
            return Fn(a...);
        } catch (const std::exception& e) {
            shim_host_exception(e.what());
        } catch (...) {
            shim_host_exception(nullptr);
        }
        if constexpr (!std::is_void_v<R>) return R{};
    }
};

// The shim entry points handed out, for debug::unshimmed_native_names (a native registered without its shim is a bug).
std::unordered_set<const void*>& shim_registry() {
    static auto* s = new std::unordered_set<const void*>;
    return *s;
}

template <class R, class... A>
void reg_checked(std::unordered_map<std::string, NativeSig>& m, const char* name, R (*)(A...), Type ret,
                 std::vector<Type> params) {
    static_assert(std::is_same_v<R, void> || std::is_same_v<R, int64_t>, "native return must be void or int64_t");
    static_assert((kArgOk<A> && ...), "native params must be int64_t or uint8_t* (+ int64_t len)");
    if (ret.is_void() != std::is_void_v<R>) reg_fail(name, "return type mismatch");
    constexpr int kPtrCount = (0 + ... + (std::is_same_v<A, uint8_t*> ? 1 : 0));
    if constexpr (kPtrCount > 0) {
        static_assert(kPtrCount == 1 && sizeof...(A) >= 2 &&
                          std::is_same_v<std::tuple_element_t<0, std::tuple<A...>>, uint8_t*> &&
                          std::is_same_v<std::tuple_element_t<1, std::tuple<A...>>, int64_t>,
                      "a uint8_t* must be the first C parameter, followed by an int64_t length, and appear once");
        if (params.empty() || !params[0].is_slice || !params[0].elem || params[0].elem->prim != Prim::U8 ||
            params[0].elem->is_slice || params[0].elem->array_len != 0)
            reg_fail(name, "params[0] must be a u8[] slice");
    } else {
        for (const Type& t : params)
            if (t.is_slice) reg_fail(name, "a slice parameter needs a uint8_t* + int64_t C pair");
    }
    size_t words = 0;
    for (const Type& t : params) words += t.is_slice ? 2 : 1;
    if (words != sizeof...(A)) reg_fail(name, "C arity does not match the ember word count");
    if (m.count(name) != 0) reg_fail(name, "name already registered (no silent override)");
    NativeSig s;
    s.name = name;
    s.fn_ptr = nullptr;   // reg<Fn> sets it (and the shim registry) from NativeShim<Fn>::call; no caller supplies a pointer
    s.ret = std::move(ret);
    s.params = std::move(params);
    m[name] = std::move(s);
}

// The natives that write into the u8[] they are given: packing the block world, and reading a big save back.
bool writes_its_slice(const std::string& name) { return name == "vox_pack" || name == "blob_load"; }

// The part of `reg` that does not depend on the native's type (out of line: reg is instantiated for every native).
// Every console native only READS its u8[] argument (a name, a text or the pixels of a sprite): none writes through it, so the
// WebAssembly emitter may pass a string literal where it lies instead of copying it (plan_WASM_BACKEND.md 12.4). A native that
// writes through a slice must clear this flag: see writes_its_slice.
void finish_reg(std::unordered_map<std::string, NativeSig>& m, const char* name, void* shim) {
    NativeSig& s = m[name];
    s.fn_ptr = shim;
    for (const Type& t : s.params)
        if (t.is_slice) { s.slice_readonly = !writes_its_slice(name); s.slice_written = writes_its_slice(name); }
    shim_registry().insert(shim);
}

template <auto Fn>
void reg(std::unordered_map<std::string, NativeSig>& m, const char* name, Type ret, std::vector<Type> params) {
    reg_checked(m, name, Fn, std::move(ret), std::move(params));
    void* const shim = reinterpret_cast<void*>(&NativeShim<Fn>::call);
    finish_reg(m, name, shim);
}

}  // namespace

// ---- the block game's engine (plan_BLOCK_GAME_FULL 4.2): natives 107 to 124 ----
// 107..111 bodies, 112 vox_light, 113..116 changes and saves of the world, 117 and 118 the walk field, 119 vox_relight,
// 120..122 blobs, 123 pad_caps, 124 leaving
void n_body_set(int64_t i, int64_t x, int64_t y, int64_t z) {
    Work wk;
    wk.extra = 1;
    if (!body::set(i, x, y, z)) vox_misuse(vox::kMBody, "body_set: body 0..47");
}
void n_body_size(int64_t i, int64_t w, int64_t h, int64_t flags) {
    Work wk;
    wk.extra = 1;
    if (!body::size(i, w, h, flags)) vox_misuse(vox::kMBody, "body_size: body 0..47, width 1..1024, height 1..2048 (1/256 block)");
}
void n_body_vel(int64_t i, int64_t vx, int64_t vy, int64_t vz) {
    Work wk;
    wk.extra = 1;
    if (!body::vel(i, vx, vy, vz)) vox_misuse(vox::kMBody, "body_vel: body 0..47");
}
int64_t n_body_step(int64_t i) {
    Work wk;
    wk.extra = body::kStepUnits;
    return body::step(i);
}
int64_t n_body_get(int64_t i, int64_t what) {
    Work wk;
    wk.extra = 1;
    return body::get(i, what);
}
int64_t n_vox_light(int64_t x, int64_t y, int64_t z) {
    Work wk;
    wk.extra = 1;
    return vox::light_at(x, y, z);
}
void n_vox_base() {
    Work wk;
    wk.extra = 1;
    vox::base();
}
int64_t n_vox_tidy() {
    Work wk;
    return vox::tidy(&wk.extra);
}
int64_t n_vox_pack(uint8_t* p, int64_t len, int64_t at) {
    Work wk;
    const int64_t r = vox::pack(p, len, at, &wk.extra);
    if (r == -1) vox_misuse(vox::kMPack, "vox_pack: call vox_base first, and at is 0 or more");
    return r;
}
int64_t n_vox_unpack(uint8_t* p, int64_t len, int64_t at) {
    Work wk;
    return vox::unpack(p, len, at, &wk.extra);
}
int64_t n_vox_path(int64_t cell, int64_t r) {
    Work wk;
    const int64_t n = vox::path(cell, r, &wk.extra);
    if (n < 0) vox_misuse(vox::kMPath, "vox_path: a cell x | y << 8 | z << 16 inside the world");
    return n;
}
int64_t n_vox_toward(int64_t x, int64_t y, int64_t z) {
    Work wk;
    return vox::toward(x, y, z, &wk.extra);
}
int64_t n_vox_relight() {
    Work wk;
    int64_t u = 0;
    const bool done = vox::relight(&u);
    wk.extra = u;
    return done ? 1 : 0;
}
int64_t n_blob_save(uint8_t* p, int64_t len, int64_t arg) {
    Work wk;
    const int64_t no = blob::save(p, len, arg, &wk.extra);
    if (no == 0)
        for (int s = blob::take_kept(); s >= 0; s = blob::take_kept())
            device_log_text("blob_save: slot " + std::to_string(s) + " holds a save that the game has not loaded since it started, so closing the game does not write over it (a new game that takes its place saves once when it begins)");
    // a length of 0 is how a slot is emptied; with bytes at hand it is more often a length that was forgotten, and nothing else tells the author
    if (no > 0 && arg < 16 && len > 0 && blob::first_empty())
        device_log_text("blob_save: the length is 0, so slot " + std::to_string(arg) + " is empty now (the second number is the slot + 16 * the length in bytes)");
    return no;
}
int64_t n_blob_load(uint8_t* p, int64_t len, int64_t slot) {
    Work wk;
    return blob::load(p, len, slot, &wk.extra);
}
int64_t n_blob_info(int64_t slot, int64_t what) {
    Work wk;
    wk.extra = 1;
    return blob::info(slot, what);
}
int64_t n_pad_caps() { return blob::pad_caps(); }
int64_t n_leaving() { return blob::leaving() ? 1 : 0; }

void register_console_natives(std::unordered_map<std::string, NativeSig>& m) {
    const Type I = type_i64();
    const Type B = type_bool();
    const Type V = type_void();
    const Type U8S = make_slice(std::make_shared<Type>(make_prim(Prim::U8)));
    reg<&n_cls>(m, "cls", V, {I});
    reg<&n_color>(m, "color", V, {I});
    reg<&n_pset>(m, "pset", V, {I, I, I});
    reg<&n_pget>(m, "pget", I, {I, I});
    reg<&n_rect>(m, "rect", V, {I, I, I, I});
    reg<&n_rectb>(m, "rectb", V, {I, I, I, I});
    reg<&n_line>(m, "line", V, {I, I, I, I});
    reg<&n_circ>(m, "circ", V, {I, I, I});
    reg<&n_circb>(m, "circb", V, {I, I, I});
    reg<&n_sprite>(m, "sprite", I, {U8S, I});
    reg<&n_spr>(m, "spr", V, {I, I, I, I});
    reg<&n_cursor>(m, "cursor", V, {I, I});
    reg<&n_textscale>(m, "textscale", V, {I});
    reg<&n_text>(m, "text", I, {U8S});
    reg<&n_textw>(m, "textw", I, {U8S});
    reg<&n_num>(m, "num", I, {I});
    reg<&n_numz>(m, "numz", I, {I, I});
    reg<&n_pal>(m, "pal", V, {I, I});
    reg<&n_palreset>(m, "palreset", V, {});
    reg<&n_camera>(m, "camera", V, {I, I});
    reg<&n_btn>(m, "btn", B, {I});
    reg<&n_btnp>(m, "btnp", B, {I});
    reg<&n_voice>(m, "voice", V, {I, I});
    reg<&n_tone>(m, "tone", V, {I, I, I});
    reg<&n_beep>(m, "beep", V, {I, I});
    reg<&n_rnd>(m, "rnd", I, {I});
    reg<&n_seed>(m, "seed", V, {I});
    reg<&n_frame>(m, "frame", I, {});
    reg<&n_save>(m, "save", V, {I, I});
    reg<&n_load>(m, "load", I, {I});
    reg<&n_trace>(m, "trace", V, {U8S});
    reg<&n_tracen>(m, "tracen", V, {I});
    reg<&n_zmode>(m, "zmode", V, {I});
    reg<&n_zclear>(m, "zclear", V, {I});
    reg<&n_zdepth>(m, "zdepth", V, {I});
    reg<&n_ztent>(m, "ztent", V, {I, I, I, I});
    reg<&n_zsprite>(m, "zsprite", I, {U8S, I});
    reg<&n_zget>(m, "zget", I, {I, I});
    reg<&n_zhidden>(m, "zhidden", I, {});
    reg<&n_backlight>(m, "backlight", V, {I});   // native 40
    reg<&n_light>(m, "light", V, {I});           // native 41
    reg<&n_music>(m, "music", I, {U8S});         // native 42 (plan_MUSIC_KIT 2.4)
    reg<&n_music_stop>(m, "music_stop", V, {});  // 43
    reg<&n_music_pause>(m, "music_pause", V, {I});   // 44
    reg<&n_music_volume>(m, "music_volume", V, {I}); // 45
    reg<&n_music_duck>(m, "music_duck", V, {I}); // 46
    reg<&n_music_pos>(m, "music_pos", I, {});    // 47
    reg<&n_cart_count>(m, "cart_count", I, {});                  // 48
    reg<&n_cart_draw_name>(m, "cart_draw_name", I, {I});         // 49
    reg<&n_cart_name_w>(m, "cart_name_w", I, {I});               // 50
    reg<&n_cart_has_icon>(m, "cart_has_icon", B, {I});           // 51
    reg<&n_cart_load_icon>(m, "cart_load_icon", I, {I, I});      // 52
    reg<&n_cart_draw_icon>(m, "cart_draw_icon", I, {I, I, I});   // 53
    reg<&n_cart_launch>(m, "cart_launch", I, {I});               // 54
    reg<&n_cart_launch_name>(m, "cart_launch_name", I, {U8S});   // 55
    reg<&n_music_lane>(m, "music_lane", V, {I, I});              // 56
    reg<&n_music_tempo>(m, "music_tempo", V, {I});               // 57
    reg<&n_music_transpose>(m, "music_transpose", V, {I, I});    // 58
    reg<&n_music_vary>(m, "music_vary", V, {I, I, I, I});        // 59
    reg<&n_music_section>(m, "music_section", I, {U8S, I});      // 60
    reg<&n_music_queue>(m, "music_queue", I, {U8S});             // 61
    reg<&n_music_cue>(m, "music_cue", I, {U8S, I});              // 62
    reg<&n_runtime_version>(m, "runtime_version", I, {});        // 63
    reg<&n_runtime_draw_version>(m, "runtime_draw_version", I, {I, I}); // 64
    reg<&n_market_available>(m, "market_available", I, {});      // 65
    reg<&n_market_state>(m, "market_state", I, {});              // 66
    reg<&n_market_refresh>(m, "market_refresh", I, {});          // 67
    reg<&n_market_count>(m, "market_count", I, {});              // 68
    reg<&n_market_draw_name>(m, "market_draw_name", I, {I, I, I});       // 69
    reg<&n_market_draw_author>(m, "market_draw_author", I, {I, I, I});   // 70
    reg<&n_market_draw_tag>(m, "market_draw_tag", I, {I, I, I});         // 71
    reg<&n_market_draw_version>(m, "market_draw_version", I, {I, I, I}); // 72
    reg<&n_market_icon>(m, "market_icon", I, {I, I});            // 73
    reg<&n_market_installed>(m, "market_installed", I, {I});     // 74
    reg<&n_market_info>(m, "market_info", I, {I, I});            // 75
    reg<&n_market_install>(m, "market_install", I, {I});         // 76
    reg<&n_market_launch>(m, "market_launch", I, {I});           // 77
    reg<&n_market_progress>(m, "market_progress", I, {});        // 78
    reg<&n_lb_available>(m, "lb_available", I, {});              // 79
    reg<&n_lb_status>(m, "lb_status", I, {});                    // 80
    reg<&n_lb_board>(m, "lb_board", I, {U8S});                   // 81
    reg<&n_lb_fetch>(m, "lb_fetch", I, {U8S});                   // 82
    reg<&n_lb_submit>(m, "lb_submit", I, {U8S, I});              // 83
    reg<&n_lb_count>(m, "lb_count", I, {});                      // 84
    reg<&n_lb_rank>(m, "lb_rank", I, {I});                       // 85
    reg<&n_lb_score>(m, "lb_score", I, {I});                     // 86
    reg<&n_lb_draw_name>(m, "lb_draw_name", I, {I, I, I});       // 87
    reg<&n_lb_name_char>(m, "lb_name_char", I, {I, I});          // 88
    reg<&n_lb_my_rank>(m, "lb_my_rank", I, {});                  // 89
    reg<&n_stick>(m, "stick", I, {I, I});                        // 90
    reg<&n_palette>(m, "palette", I, {U8S});                     // 91
    reg<&n_palette_fade>(m, "palette_fade", I, {U8S, I});        // 92
    reg<&n_palette_set>(m, "palette_set", V, {I, I});            // 93
    reg<&n_palette_ui>(m, "palette_ui", I, {I});                 // 94
    reg<&n_vox_new>(m, "vox_new", I, {I, I, I});                 // 95
    reg<&n_vox_get>(m, "vox_get", I, {I, I, I});                 // 96
    reg<&n_vox_set>(m, "vox_set", I, {I, I, I, I});              // 97
    reg<&n_vox_box>(m, "vox_box", I, {I, I, I, I});              // 98
    reg<&n_vox_ball>(m, "vox_ball", I, {I, I, I, I});            // 99
    reg<&n_vox_tex>(m, "vox_tex", I, {U8S, I});                  // 100
    reg<&n_vox_block>(m, "vox_block", V, {I, I, I, I});          // 101
    reg<&n_vox_cam>(m, "vox_cam", V, {I, I, I});                 // 102
    reg<&n_vox_look>(m, "vox_look", V, {I, I, I, I});            // 103
    reg<&n_vox_sky>(m, "vox_sky", V, {I, I, I, I});              // 104
    reg<&n_vox_mark>(m, "vox_mark", V, {I, I, I});               // 105
    reg<&n_vox_draw>(m, "vox_draw", I, {});                      // 106
    reg<&n_vox_pick>(m, "vox_pick", I, {I});                     // 107
    reg<&n_vox_at>(m, "vox_at", V, {I, I, I});                   // 108
    reg<&n_vox_spr>(m, "vox_spr", I, {I, I, I, I});              // 109
    reg<&n_vox_icon>(m, "vox_icon", V, {I, I, I, I});            // 110
    reg<&n_body_set>(m, "body_set", V, {I, I, I, I});            // 111
    reg<&n_body_size>(m, "body_size", V, {I, I, I, I});          // 112
    reg<&n_body_vel>(m, "body_vel", V, {I, I, I, I});            // 113
    reg<&n_body_step>(m, "body_step", I, {I});                   // 114
    reg<&n_body_get>(m, "body_get", I, {I, I});                  // 115
    reg<&n_vox_light>(m, "vox_light", I, {I, I, I});             // 116
    reg<&n_vox_base>(m, "vox_base", V, {});                      // 117
    reg<&n_vox_tidy>(m, "vox_tidy", I, {});                      // 118
    reg<&n_vox_pack>(m, "vox_pack", I, {U8S, I});                // 119
    reg<&n_vox_unpack>(m, "vox_unpack", I, {U8S, I});            // 120
    reg<&n_vox_path>(m, "vox_path", I, {I, I});                  // 121
    reg<&n_vox_toward>(m, "vox_toward", I, {I, I, I});           // 122
    reg<&n_vox_relight>(m, "vox_relight", I, {});                // 123
    reg<&n_blob_save>(m, "blob_save", I, {U8S, I});              // 124
    reg<&n_blob_load>(m, "blob_load", I, {U8S, I});              // 125
    reg<&n_blob_info>(m, "blob_info", I, {I, I});                // 126
    reg<&n_pad_caps>(m, "pad_caps", I, {});                      // 127
    reg<&n_leaving>(m, "leaving", I, {});                        // 128
    reg<&n_music_filter>(m, "music_filter", V, {I, I, I});       // 129 (after the block natives; the four palette natives are 91..94)
    reg<&n_gpu>(m, "gpu", I, {});                                // 130
    reg<&n_away>(m, "away", V, {I});                             // 131
    reg<&n_vox_view>(m, "vox_view", I, {});                      // 132
    reg<&n_at>(m, "at", I, {I, I, I});                           // 133 (the wide place, see n_at)
    reg<&n_vox_endless>(m, "vox_endless", I, {I});               // 134
    reg<&n_vox_ready>(m, "vox_ready", I, {});                    // 135
    reg<&n_vox_face>(m, "vox_face", I, {});                      // 136
    reg<&n_far>(m, "far", I, {I, I});                            // 137 (what an @far function returns: the height of the cell's top and its block)
    reg<&n_vox_saved>(m, "vox_saved", I, {});                    // 138
    reg<&n_vox_world>(m, "vox_world", I, {I});                   // 139
    reg<&n_vox_world_erase>(m, "vox_world_erase", I, {I});       // 140
    reg<&n_vox_sun>(m, "vox_sun", I, {I, I, I});                 // 141 (the sun map: the light's direction in thousandths)
    reg<&n_thing_put>(m, "thing_put", I, {I, I, I, I, I, I, I, I});   // 142 (things that sleep with their land: kind, x, y, z, four words)
    reg<&n_thing_get>(m, "thing_get", I, {I, I});                // 143
    reg<&n_thing_set>(m, "thing_set", I, {I, I, I});             // 144
    reg<&n_thing_del>(m, "thing_del", I, {I});                   // 145
    reg<&n_thing_near>(m, "thing_near", I, {I, I, I, I});        // 146
    reg<&n_thing_nth>(m, "thing_nth", I, {I});                   // 147
    reg<&n_sget>(m, "sget", I, {I, I, I});                       // 148 (after the others: a native's number is its place in this list)
    reg<&n_vox_world_count>(m, "vox_world_count", I, {});        // 149 (the worlds the cart has stored: -1 until the host has answered)
    reg<&n_vox_world_nth>(m, "vox_world_nth", I, {I});           // 150
    reg<&n_spr_fit>(m, "spr_fit", V, {I, I, I, I, I, I});        // 151 (a sprite at any size)
    reg<&n_vox_model>(m, "vox_model", V, {I, I, I, I});          // 152
    reg<&n_vox_body>(m, "vox_body", I, {I, I, I});               // 153
    reg<&n_vox_flow>(m, "vox_flow", I, {I, I, I, I});            // 154 (running liquids)
    reg<&n_vox_level>(m, "vox_level", I, {I, I, I});             // 155
    reg<&n_flow_next>(m, "flow_next", I, {});                    // 156
    reg<&n_flow_was>(m, "flow_was", I, {});                      // 157
    reg<&n_vox_dip>(m, "vox_dip", I, {I, I, I});                 // 158
    reg<&n_vox_land>(m, "vox_land", I, {I});                     // 159 (the land rule the next endless world is held at)
    reg<&n_vox_unsaved>(m, "vox_unsaved", I, {I, I});            // 160 (is the land at a place stored?)
}

// debug_throw(mode): a test-only native (debug::set_test_natives), off unless a test turns it on; carts cannot name it
// while it is not registered. Mode 0 throws std::runtime_error("test throw"), 1 throws an int, 2 throws std::bad_alloc,
// 3 charges 5000 units and raises an OutOfMemory pending trap ("test pending") without throwing.
static bool g_test_natives = false;
namespace {
int64_t n_debug_throw(int64_t mode) {
    switch (mode) {
    case 0: throw std::runtime_error("test throw");
    case 1: throw 7;
    case 2: throw std::bad_alloc();
    case 3: {
        { Work w; w.extra = 5000; }   // charged now, before the pending trap records the budget left
        raise_pending_trap(g_active_ctx, TrapReason::OutOfMemory, "test pending");
        return 0;
    }
    default: return 0;
    }
}
}  // namespace

void build_native_table(std::unordered_map<std::string, NativeSig>& m) {
    ext_math::register_natives(m);       // pure functions, registered unchanged
    register_console_natives(m);         // reg() aborts if a console name collides with an ext_math name
    if (g_test_natives) reg<&n_debug_throw>(m, "debug_throw", type_i64(), {type_i64()});
}

// ------------------------------------------------------------------ shape validator (2.5)
namespace {
// Asks the interpreter's own typed list (the only native call in WebAssembly) whether it has a shape for the native, so the
// check cannot drift from the dispatcher.
bool shape_ok(const NativeSig& s, std::string* why) {
    if (interp_native_shape_typed(s)) return true;
    std::string words;
    for (const Type& t : s.params) {
        if (t.is_slice) { words += "PI"; continue; }
        if (t.is_float()) words += (t.prim == Prim::F32) ? 'F' : 'D';
        else words += 'I';
    }
    const char ret = s.ret.is_void() ? 'V' : s.ret.is_float() ? ((s.ret.prim == Prim::F32) ? 'F' : 'D') : 'I';
    if (why) *why = "native '" + s.name + "': shape '" + words + "' -> '" + std::string(1, ret) + "' is not in the interpreter's typed list (call_native_typed)";
    return false;
}
}  // namespace

namespace debug {
bool validate_native_shapes(std::string* why) {
    std::unordered_map<std::string, NativeSig> m;
    build_native_table(m);
    register_list_natives(m);      // the natives a cart can also get: lists, shaders, the land (each registered by its own file)
    register_shader_natives(m);
    register_land_natives(m);
    for (const auto& kv : m)
        if (!shape_ok(kv.second, why)) return false;
    return true;
}
std::vector<std::string> registered_native_names() {
    std::unordered_map<std::string, NativeSig> m;
    build_native_table(m);
    std::vector<std::string> out;
    for (const auto& kv : m) out.push_back(kv.first);
    std::sort(out.begin(), out.end());
    return out;
}
std::vector<std::string> unshimmed_native_names() {
    std::unordered_map<std::string, NativeSig> m;
    build_native_table(m);
    std::vector<std::string> out;
    for (const auto& kv : m)
        if (shim_registry().count(kv.second.fn_ptr) == 0) out.push_back(kv.first);
    std::sort(out.begin(), out.end());
    return out;
}
void set_test_natives(bool on) { g_test_natives = on; }
void set_name_rule(bool on) { g_name_rule = on; }
int palette_ui(int slot) { return int(n_palette_ui(slot)); }
std::vector<std::string> overridable_native_names() {
    std::vector<std::string> out;
    for (const std::string& n : console_native_names()) {
        const bool was = g_name_rule;
        g_name_rule = true;
        if (native_is_overridable(n)) out.push_back(n);
        g_name_rule = was;
    }
    return out;
}
bool palette_is_console() {
    return std::memcmp(g_dev.pal_rgba, kPaletteRGBA, sizeof g_dev.pal_rgba) == 0 &&
           std::memcmp(g_dev.pal_glow, kPaletteGlow, sizeof g_dev.pal_glow) == 0;
}
std::vector<std::string> console_native_names() {
    std::unordered_map<std::string, NativeSig> m;
    register_console_natives(m);
    std::vector<std::string> out;
    for (const auto& kv : m) out.push_back(kv.first);
    std::sort(out.begin(), out.end());
    return out;
}
}  // namespace debug

}  // namespace ember::console
