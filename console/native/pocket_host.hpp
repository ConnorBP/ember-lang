// console/native/pocket_host.hpp - SDL-free host layer of the native Ember Pocket runtime.
//
// Everything here is shared by every native frontend (Linux handheld today; future Windows, macOS,
// iOS). The windowed frontend lives in pocket_sdl.* and is injected through PlatformDefaults, so
// this header and pocket_host.cpp never include SDL.
#pragma once

#include <csignal>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ember_console.hpp"
#include "input_script.hpp"
#include "pocket_paths.hpp"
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
    std::string cache_dir;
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
    // --display-gate FIFO (windowed start): the program loads and compiles its first cart at once and opens the display only when a word comes
    // through this pipe, or after display_gate_ms (3 s). A pipe that cannot be opened is no wait at all: the display opens at once.
    std::string display_gate;
    int display_gate_ms = 3000;
    // Windowed start only: the first cart loads on a thread of its own while the window and the GPU come up (EMBER_LOAD_OVERLAP=0: not). The
    // windowed frontend calls this before it touches the console core; true = loaded, false = the load failed (the error is printed already).
    std::function<bool()> wait_load;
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
    ember::shell::ShellKind console_shell = ember::shell::ShellKind::Pocket;  // resolved: CLI > EMBER_POCKET_CONSOLE > cart // @cart.shell: > Pocket
    bool console_shell_explicit = false;  // --console was given
    bool console_shell_env = false;       // valid EMBER_POCKET_CONSOLE was given
    int look = 2;                  // resolved: CLI > EMBER_POCKET_DISPLAY > PlatformDefaults; -1 = off, else a display_core preset index
    bool look_explicit = false;    // --display was given
    bool look_stored = false;      // the look is the settings file's (no --display, no EMBER_POCKET_DISPLAY): a stored `off` still opens the GL window, so the SCREEN LOOK row can leave it again at once
    bool calm = false;             // --calm / EMBER_POCKET_CALM=1: the Calm flash gain (never changes headless pixels)
    bool calm_explicit = false;    // --calm was given
    int volume = 7;                // --volume 0..10 / EMBER_POCKET_VOLUME / settings file; 7 is the old loudness
    bool volume_explicit = false;  // --volume was given
    bool show_speed = false;       // --show-speed on|off / EMBER_POCKET_SHOW_SPEED / settings file: the speed counter
    bool speed_explicit = false;   // --show-speed was given
    std::string glow;              // the settings file's word about the trial of the display: "", "old", "try" or "again" (EMBER_HALO wins)
    std::string watch_path;        // --watch: the game file whose changes are swapped into the running game (empty: off)
    bool watch = false;
    int watch_ms = 200;            // how often the file's time and size are looked at (EMBER_POCKET_WATCH_MS, tests)
    bool status = true;            // --status on|off / EMBER_POCKET_STATUS: the handheld status bar (only with --border handheld); default on
    bool status_explicit = false;  // --status was given
    std::string dump_screen_state; // --dump-screen-state PATH: the final screen state (see write_screen_state)
    std::string dump_audio;        // --dump-audio PATH: headless deterministic mono PCM16 (.pcm raw, else WAV)
    bool messages = true;          // --messages on|off: the program's own message screens (a game that stopped, the pause screen). Off: a stopped game keeps its last picture and only stderr says why
    bool messages_explicit = false;   // --messages was given (with --ticks the screens are off by default: a stopped game ends the run with exit code 70)
    int test_message_tick = -1;    // testing: --test-message TICK shows the interface's example message (see pocket_message.hpp) at that tick
    std::string lifecycle_script;  // testing: "t:bg|fg|term|low;..." the system's own lifecycle events (background, foreground, low memory) at tick t
};

// ---- --watch: the game file is looked at every watch_ms; a change that has stood still for one more look is swapped in ----
// (time and size only: an editor that writes in several steps is waited out, and the game is never read half written.)
class FileWatch {
public:
    // `loaded`: the text the running game was made from. The file may have changed between that read and this call (the window and the sound
    // open in between): then the first look reports the change, instead of taking the new file for the old one for ever.
    void start(const std::string& path, const std::string* loaded = nullptr) {
        path_ = path; seen_ = stamp(); pending_ = false;
        if (!loaded || !seen_.ok) return;
        if (seen_.size != (long long)loaded->size()) { pending_ = true; return; }
        std::string now(loaded->size(), '\0');
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return;
        const size_t n = now.empty() ? 0 : std::fread(&now[0], 1, now.size(), f);
        std::fclose(f);
        pending_ = n != now.size() || now != *loaded;
    }
    bool active() const { return !path_.empty(); }
    // Call every tick with the program's clock; true once when the file changed and then held still for one more look.
    bool poll(int64_t now_ms, int every_ms) {
        if (path_.empty() || now_ms < next_ms_) return false;
        next_ms_ = now_ms + every_ms;
        const Stamp s = stamp();
        if (!s.ok) return false;   // an editor that replaces the file leaves a gap: no change yet
        if (s.t != seen_.t || s.size != seen_.size) { seen_ = s; pending_ = true; return false; }
        if (pending_) { pending_ = false; return true; }
        return false;
    }
    const std::string& path() const { return path_; }
private:
    struct Stamp { bool ok = false; long long t = 0; long long size = 0; };
    Stamp stamp() const {
        Stamp s;
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(path_, ec);
        if (ec) return s;
        const auto sz = std::filesystem::file_size(path_, ec);
        if (ec) return s;
        s.ok = true; s.t = (long long)t.time_since_epoch().count(); s.size = (long long)sz;
        return s;
    }
    std::string path_;
    Stamp seen_;
    bool pending_ = false;
    int64_t next_ms_ = 0;
};

// ---- Cart lookup & loading ----
// What a disk directory's .market_meta.json says about a cart (the JIT trust rule, pocket_backend.hpp).
enum class MarketRecord { None, Official, Community, Unreadable };

struct CartSource {
    std::string id;
    std::string src;
    uint64_t src_gen = 0;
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
// The hot swap of --watch: read the game's file again and load it into the running core with the core's state-keeping swap (ec_load flags 0, as
// console_run --swap does). Returns the core's answer: 0 or 1 swapped, -1 the new source does not compile (the old program runs on, untouched),
// -2 it loaded and its @on_reload or @entry trapped, -3 the file could not be read. `diag` is the core's report, as diag_in_files gives it. On 0..2 `cart.src` is the new text.
int hot_swap_cart(CartSource& cart, std::string& diag, const std::string& saves_dir, bool cold = false);
// The core's report with lines and columns as they are in the files the game was made of (cart_lines.hpp): "trap<TAB>world.ember:12<TAB>5<TAB>...".
// `cart` is the game the core holds or has just refused.
std::string diag_in_files(const CartSource& cart);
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
// The small saves (.epsav) are written through a temporary file and fsync: a cart that saves every tick would do that 60 times a second. A save
// waits for its turn when the last write was less than kSaveGapMs ago; leaving, a launch, a pause and a stopped cart write at once.
inline constexpr int64_t kSaveGapMs = 1000;
struct SaveThrottle {
    bool pending = false;
    int64_t next_ms = 0;
    bool take(bool dirty, bool force, int64_t now_ms) {   // true: write now
        pending = pending || dirty;
        if (!pending) return false;
        if (!force && now_ms < next_ms) return false;
        pending = false;
        next_ms = now_ms + kSaveGapMs;
        return true;
    }
};
SaveThrottle& save_throttle();
bool saves_to_write(bool force);   // asks the core whether the cart changed its slots, and the throttle whether it is time
// A game may start another game (cart_launch): each such start writes the saves at once and loads a cart, so a game's own starts are taken at
// most once in kCartLaunchGapTicks ticks of the program (the request waits and the game goes on until then); starts from the launcher are
// taken at once. The game that was started by a game goes on with that game's log limit. cart_launch_over(): the start was dealt with.
inline constexpr int64_t kCartLaunchGapTicks = 60;
bool cart_launch_due(bool from_launcher, int64_t tick);
void cart_launch_over();
// What a cart may write into the program's log in one run: console_log_allow(n) answers how many of the next n bytes may go on (all of them
// until the limit, then none; the first refusal is the moment to say so once). console_log_reset() starts a new run (a cart is loaded).
inline constexpr size_t kConsoleLogBudgetBytes = size_t(1) << 20;
size_t console_log_allow(size_t n);
void console_log_reset();
// A stopped cart is reported once per message and run, not on every tick (the same cart reports the same words 60 times a second).
bool trap_report_due(const std::string& what);
bool write_lit_ppm_3x(const std::string& path);
uint32_t fnv1a_32(const uint8_t* data, size_t len);
void render_fb_rgba(uint32_t* dst_rgba, int w, int h);

// Initial window size. Full without an explicit size uses full_window_for_scale(full_scale);
// --scale N with full uses full_window_for_scale(N); otherwise --scale / --width / --height as before.
// Waits for a word (any byte) on the FIFO at `path` for at most `timeout_ms`. Returns the milliseconds waited, with `how` set to
// "word" (the word came), "timeout", or "unusable" (the pipe cannot be opened: no wait). Never blocks longer than the timeout.
int wait_display_gate(const std::string& path, int timeout_ms, const char** how);
ember::shell::WindowSize initial_window_size(const Options& opt, int full_scale);
// Virtual console shell selection (--console / EMBER_POCKET_CONSOLE / cart // @cart.shell:).
bool parse_shell_kind(const std::string& v, ember::shell::ShellKind& out);
const char* shell_kind_name(ember::shell::ShellKind kind);
std::string cart_preferred_shell(const CartSource& cart);
ember::shell::ShellKind resolve_shell_kind(bool cli_explicit, ember::shell::ShellKind cli_kind,
                                           const char* env_console,
                                           const std::string& cart_preferred);
ember::shell::ShellKind active_shell_for_cart(const Options& opt, const CartSource& cart);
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
    PrefPathFn pref_path = nullptr;  // optional platform pref-path hook (empty/null = XDG/HOME fallback)
    ember::shell::Border border = ember::shell::Border::Full;  // default virtual console border of this platform
    const char* display = "soft";   // default look: off, crisp, soft or glow
};

int pocket_main(int argc, char** argv, const PlatformDefaults& defaults);

}  // namespace ember::pocket
