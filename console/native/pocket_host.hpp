// console/native/pocket_host.hpp - SDL-free host layer of the native Ember Pocket runtime.
//
// Everything here is shared by every native frontend (Linux handheld today; future Windows, macOS,
// iOS). The windowed frontend lives in pocket_sdl.* and is injected through PlatformDefaults, so
// this header and pocket_host.cpp never include SDL.
#pragma once

#include <csignal>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ember_console.hpp"
#include "input_script.hpp"
#include "shell_layout.hpp"

namespace ember::linux_market { class MarketHost; }

namespace ember::pocket {

// Ember Pocket button bitmask (matches web/console/app.js and console_device.cpp).
constexpr int kBtnLeft   = 1 << 0;
constexpr int kBtnRight  = 1 << 1;
constexpr int kBtnUp     = 1 << 2;
constexpr int kBtnDown   = 1 << 3;
constexpr int kBtnA      = 1 << 4;
constexpr int kBtnB      = 1 << 5;
constexpr int kBtnStart  = 1 << 6;
constexpr int kBtnSelect = 1 << 7;
constexpr int kBtnMenuChord = kBtnStart | kBtnSelect;

constexpr int kTargetFps = 60;
constexpr int kChordHoldTicks = 24;   // ~0.4s hold of Select+Start (or Guide) to return to launcher / quit

extern volatile std::sig_atomic_t g_quit_requested;
void install_signal_handlers();

struct Options {
    std::string scripts_dir;
    std::string saves_dir;
    std::string cart_id;
    std::string input_spec;
    std::string dump_ppm;
    std::string pointer_script;    // testing: "t:x,y,d|m|u;..." mouse events in window pixels (pointer id -1)
    std::string dump_window_ppm;   // headless: CPU-composited window (border + screen); windowed: renderer readback
    std::string market_url;
    std::string market_pubkey;
    bool headless = false;
    bool explicit_ticks = false;
    bool quiet = false;
    bool fullscreen = false;
    bool no_audio = false;
    bool interp = false;        // --interp: every cart on the interpreter
    bool jit_retry = false;     // --jit-retry: ignore the JIT quarantine
    std::string jit_level;      // --jit-level: the JIT's code generation level (empty: EMBER_JIT_LEVEL, then the build's default)
    bool fit_scale = false;     // false = prefer integer scale when >= 75% fill; true = aspect-fit
    int ticks = 120;
    int seed = int(ember::console::kDefaultSeed);
    bool seed_explicit = false;    // --seed was given
    int win_w = 640;
    int win_h = 480;
    int scale = 0;              // if > 0, overrides win_w/win_h to 160*scale x 144*scale
    bool explicit_size = false; // --width, --height or --scale was given
    ember::shell::Border border = ember::shell::Border::Full;  // resolved: CLI > EMBER_POCKET_BORDER > PlatformDefaults
    bool border_explicit = false;  // --border was given
    int look = 2;                  // resolved: CLI > EMBER_POCKET_DISPLAY > PlatformDefaults; -1 = off, else a display_core preset index
    bool look_explicit = false;    // --display was given
    bool calm = false;             // --calm / EMBER_POCKET_CALM=1: the Calm flash gain (never changes headless pixels)
    bool calm_explicit = false;    // --calm was given
    bool status = true;            // --status on|off / EMBER_POCKET_STATUS: the handheld status bar (only with --border handheld); default on
    bool status_explicit = false;  // --status was given
    std::string dump_screen_state; // --dump-screen-state PATH: the final screen state (see write_screen_state)
    bool messages = true;          // --messages on|off: the program's own message screens (a game that stopped, the pause screen). Off: a stopped game keeps its last picture and only stderr says why
    bool messages_explicit = false;   // --messages was given (with --ticks the screens are off by default: a stopped game ends the run with exit code 70)
    int test_message_tick = -1;    // testing: --test-message TICK shows the interface's example message (see pocket_message.hpp) at that tick
    std::string lifecycle_script;  // testing: "t:bg|fg|term|low;..." the system's own lifecycle events (background, foreground, low memory) at tick t
};

// ---- Cart lookup & loading ----
// What a disk directory's .market_meta.json says about a cart (the JIT trust rule, pocket_backend.hpp).
enum class MarketRecord { None, Official, Community, Unreadable };

struct CartSource {
    std::string id;
    std::string src;
    bool is_bootloader = false;
    bool from_disk_override = false;
    bool is_official_market = false;
    MarketRecord market_record = MarketRecord::None;   // set by find_scripts_dir_file (offline: no MarketHost needed)
    bool from_embedded = false;
    bool from_direct_file = false;
    std::string market_slug;
    int market_version_code = 0;
    std::string override_dir;
    std::string override_path;
    std::string script_path;  // disk path to .ember file if disk-backed; empty for embedded built-in carts
};

bool parse_input_spec(const std::string& spec, std::map<int, ember::console::ScriptFrame>& out);

// --pointer-script: "t:x,y,s;..." with s = d (down), m (move) or u (up); window pixels; entries of one tick keep their order.
struct PointerEvent { int tick = 0; int x = 0; int y = 0; char kind = 'd'; };
bool parse_pointer_script(const std::string& spec, std::vector<PointerEvent>& out);
bool resolve_cart_request(const std::string& req, const std::string& scripts_dir,
                          const std::string& market_dir, CartSource& out, bool quiet);
bool resolve_bootloader_cart(const std::string& scripts_dir, const std::string& market_dir,
                             CartSource& out, bool quiet);
bool find_scripts_dir_file(const std::string& scripts_dir, const std::string& name, CartSource& out);
bool find_catalog_cart_by_index(int idx, CartSource& out);
bool find_embedded_cart(const std::string& name, CartSource& out);
bool load_cart_with_watchdog(CartSource& cart, const std::string& saves_dir, bool quiet,
                             bool& watchdog_armed, ember::linux_market::MarketHost* market);
bool load_cart_into_core(const CartSource& cart, const std::string& saves_dir, bool quiet,
                         ember::linux_market::MarketHost* market);
void quarantine_bootloader_override(const std::string& override_dir, const std::string& override_path, bool quiet);
void clear_bootloader_watchdog(const CartSource& cart, bool& watchdog_armed);
bool save_cart_saves(const std::string& saves_dir, const CartSource& cart);
// The name the status bar shows for a running cart: its catalog title, else its id; empty for the launcher (the bar shows the wordmark).
std::string cart_display_title(const CartSource& cart);
// EMBER_POCKET_STATUS_ROOT (tests): the directory that replaces every status source; empty when unset.
std::string status_root_from_env();
void flush_console_log(bool quiet);
bool write_lit_ppm_3x(const std::string& path);
uint32_t fnv1a_32(const uint8_t* data, size_t len);
void render_fb_rgba(uint32_t* dst_rgba, int w, int h);

// Initial window size. Full without an explicit size uses full_window_for_scale(full_scale);
// --scale N with full uses full_window_for_scale(N); otherwise --scale / --width / --height as before.
ember::shell::WindowSize initial_window_size(const Options& opt, int full_scale);
// Shared by the headless and windowed paths of --dump-window-ppm.
bool write_window_ppm(const std::string& path, int w, int h, const uint8_t* rgb);
// --dump-screen-state: 46,158 bytes. 'EPSS', version 1, look (0 off, 1 crisp, 2 soft, 3 glow), ladder level, calm, gain (float32 LE),
// shown level, plane flag, 23,040 indices, 23,040 plane bytes (zeros when the plane is off), 64 palette bytes.
constexpr size_t kScreenStateBytes = 4 + 1 + 1 + 1 + 1 + 4 + 1 + 1 + 23040 + 23040 + 64;
bool write_screen_state(const std::string& path, int look, int ladder_level, bool calm, float gain, int shown_level);
void print_window_line(const Options& opt, const ember::shell::ShellLayout& L, const char* renderer, uint32_t win_fnv);

int run_headless(const Options& opt, CartSource& current, ember::linux_market::MarketHost& market,
                 bool& watchdog_armed);

// Windowed frontend entry point supplied by the platform's thin main (nullptr = headless-only build).
using RunWindowed = int (*)(const Options&, CartSource&, ember::linux_market::MarketHost&, bool&);

struct PlatformDefaults {
    RunWindowed run_windowed = nullptr;
    ember::shell::Border border = ember::shell::Border::Full;  // default virtual console border of this platform
    const char* display = "soft";   // default look: off, crisp, soft or glow
};

int pocket_main(int argc, char** argv, const PlatformDefaults& defaults);

}  // namespace ember::pocket
