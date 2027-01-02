// console/native/pocket_host.cpp - SDL-free host layer of the native Ember Pocket runtime.
// Moved verbatim from console/linux/main.cpp (GA-POCKET-01); see pocket_host.hpp.

#include "load_timing.hpp"
#include "pocket_host.hpp"
#include "cart_lines.hpp"
#include "cart_seed.hpp"

#include "ember_console.hpp"
#include "console_catalog.hpp"
#include "display_core.hpp"
#include "input_script.hpp"
#include "lit.hpp"
#include "market_client.hpp"
#include "pocket_audio.hpp"
#include "pocket_backend.hpp"
#include "pocket_filters.hpp"
#include "pocket_jit_guard.hpp"
#include "pocket_perf.hpp"
#include "pocket_settings.hpp"
#include "pocket_status.hpp"
#include "safety.hpp"    // stack_headroom_bytes: the size of the loader thread's stack
#include "codegen.hpp"   // resolve_codegen_spec: --jit-level, EMBER_JIT_LEVEL
#include "save_format.hpp"
#include "blob_store.hpp"
#include "cart_store.hpp"
#include "shell_raster.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#if defined(__unix__) || defined(__APPLE__)
#include <pthread.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <sys/stat.h>
#if defined(__GLIBC__)
#include <malloc.h>   // mallopt
#endif
#endif
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace ember::pocket {

volatile std::sig_atomic_t g_quit_requested = 0;

namespace {
bool g_fresh_seed_each_load = false;   // set by pocket_main from wants_fresh_seed(); read by load_cart_into_core
}

void handle_termination_signal(int /*sig*/) {
    g_quit_requested = 1;
}

void install_signal_handlers() {
#if defined(__unix__) || defined(__APPLE__)
    struct sigaction sa{};
    sa.sa_handler = handle_termination_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    sigaction(SIGHUP, &sa, nullptr);   // a closed terminal or ssh session: the same orderly end (save, silence) as SIGTERM
#else
    std::signal(SIGINT, handle_termination_signal);
    std::signal(SIGTERM, handle_termination_signal);
#endif
    // A fatal signal while a JIT cart is armed leaves a crash record (pocket_jit_guard.hpp).
    install_crash_handler();
}


void print_usage(const char* argv0) {
    std::fprintf(stderr,
        "Ember Pocket Native Runtime\n"
        "Usage: %s [options]\n"
        "  --scripts-dir DIR    Directory of .ember carts and .bmp icons (default: ./scripts)\n"
        "  --saves-dir DIR      Directory for built-in .epsav and legacy .sav files (default: ~/.local/share/ember-pocket/saves)\n"
        "  --cart ID|FILE       Boot a specific cart id or .ember file (default: launcher)\n"
        "  --market-url URL     Cart Market API base URL (https://... or loopback http://...)\n"
        "  --market-pubkey HEX  Optional 64-hex dev Ed25519 pubkey for market signature trust\n"
        "  --headless           Run without SDL2 display/audio\n"
        "  --ticks N            Number of 60Hz ticks to run (default: 120 in --headless; unlimited in SDL2)\n"
        "  --seed N             Fixed RNG seed (repeatable run). Without it a windowed run with no --ticks or --input\n"
        "                       draws a new seed for every cart load and prints \"SEED n\"; --headless always repeats\n"
        "  --input SPEC         Scripted input schedule: \"t:mask[:lx:ly:rx:ry],...\" (mask bits 0..19, axes -127..127)\n"
        "  --dump-ppm PATH      Write final framebuffer as a P6 PPM image\n"
        "  --width W            Window width in pixels (default: 640)\n"
        "  --height H           Window height in pixels (default: 480)\n"
        "  --scale N            Integer window scale multiplier (e.g. 3 or 4)\n"
        "  --fullscreen         Start in fullscreen desktop mode\n"
        "  --border MODE        Virtual console border: handheld or full (env EMBER_POCKET_BORDER; default per platform)\n"
        "  --console SHELL      Virtual console shell: pocket or plus (env EMBER_POCKET_CONSOLE; default: cart // @cart.shell:, else pocket)\n"
        "  --display LOOK       Screen look: off, crisp, soft or glow (env EMBER_POCKET_DISPLAY; default soft). off = the flat picture; F3 (or L1+R1) cycles it\n"
        "  --status on|off      The handheld status bar above the picture: time, Wi-Fi, battery (env EMBER_POCKET_STATUS; default on).\n"
        "                       Only with --border handheld. off = the plain handheld border (env EMBER_POCKET_CLOCK=12|24 sets the clock)\n"
        "  --messages on|off    The program's own message screens: a stopped game, the pause screen (default on; with --ticks only when given)\n"
        "  --test-message TICK  Testing: show the example message of the message interface at that tick (prints MESSAGE choice=N)\n"
        "  --calm               Calm mode: scale the flash gain and bloom (env EMBER_POCKET_CALM=0|1)\n"
        "  --volume N           Loudness 0 to 10 (env EMBER_POCKET_VOLUME; 7 default)\n"
        "  --show-speed on|off  The speed counter in the corner of the picture (env EMBER_POCKET_SHOW_SPEED)\n"
        "  --watch FILE.ember   Run FILE and swap it into the running game, state kept, whenever it changes (an error leaves the old game running)\n"
        "                       The choices of the settings screen are kept in settings.txt in the saves folder; the command line and the environment win over it\n"
        "  --dump-screen-state PATH  Write the final screen state (46,158 bytes: look, calm, gain, indices, light plane, palette)\n"
        "  --dump-audio PATH    Headless: render deterministic mono PCM16 audio (.pcm raw, else WAV) and print AUDIO_DUMP\n"
        "  --pointer-script S   (testing) Scripted mouse in window pixels: \"t:x,y,d|m|u;...\" (d=down, m=move, u=up).\n"
        "                       Needs --border full. MENU has no effect in --headless (headless has no chord).\n"
        "  --dump-window-ppm PATH  Write the composed window (border + screen) as a P6 PPM and print a WINDOW line\n"
        "  --fit                Use full aspect-preserving letterbox scaling instead of integer scaling\n"
        "  --no-audio           Disable audio output\n"
        "  --interp             Run every cart on the interpreter (env EMBER_POCKET_INTERP=1). Default: the native JIT, except community\n"
        "                       Market carts and carts quarantined after JIT crashes (saves dir: jit_quarantine.txt)\n"
        "  --jit-retry          Ignore the JIT quarantine\n"
        "  --display-gate FIFO  Windowed: load the first cart at once, open the display when a byte comes through the pipe FIFO or after\n"
        "                       3 s (--display-gate-ms N), whichever is first (the launcher uses it to start before the menu lets go)\n"
        "  --jit-level N        Code generation level of the JIT: 0 plain (today's code), 1 tidy, 2 lean, or a list of option words (forward,\n"
        "                       operands,cmpbr,index,layout,framesp). Beats env EMBER_JIT_LEVEL; default is the build's. A cart that crashed\n"
        "                       above level 0 runs at level 0 (saves dir: jit_quarantine.txt)\n"
        "  (env)                EMBER_POCKET_PERF=1 prints PERF (per second) and PERF_SUMMARY (per minute and at exit) lines on stderr\n"
        "  (env)                EMBER_POCKET_EVEN_AUDIO=0 starts notes at the next audio callback instead of at their tick time\n"
        "  (env)                EMBER_POCKET_AUDIO_OUT=alsa lets the synth write to ALSA itself instead of through SDL (Linux)\n"
        "  (env)                EMBER_POCKET_AUDIO_RATE=auto|32000..96000 sets the synth rate (default: the audio device's own rate, else 48000)\n"
        "  --quiet              Suppress non-error log output\n"
        "  --help               Show this help\n",
        argv0);
}

bool parse_int_arg(const char* s, int& out) {
    if (!s || !*s) return false;
    if (std::isspace(static_cast<unsigned char>(s[0]))) return false;
    const size_t len = std::strlen(s);
    errno = 0;
    char* end = nullptr;
    const long v = std::strtol(s, &end, 0);
    if (errno == ERANGE || end != s + len) return false;
    if (v < INT_MIN || v > INT_MAX) return false;
    out = static_cast<int>(v);
    return true;
}

bool parse_input_spec(const std::string& spec, std::map<int, ember::console::ScriptFrame>& out) {
    return ember::console::parse_input_list(spec, &out);
}

bool is_safe_cart_name(const std::string& name) {
    if (name.empty() || name.size() > 64) return false;
    for (char ch : name) {
        const unsigned char c = static_cast<unsigned char>(ch);
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool path_strictly_within(const fs::path& root, const fs::path& child) {
    auto ri = root.begin();
    auto ci = child.begin();
    for (; ri != root.end(); ++ri, ++ci) {
        if (ci == child.end() || *ri != *ci) return false;
    }
    return ci != child.end();
}

std::string sanitize_cart_id(const std::string& raw) {
    std::string out;
    out.reserve(32);
    for (char ch : raw) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        if (c == '-') c = '_';
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') {
            if (out.empty() && !(c >= 'a' && c <= 'z')) out.push_back('c');
            if (out.size() < 32) out.push_back(char(c));
        }
    }
    if (out.empty()) out = "cart";
    return out;
}

bool read_file_bytes(const fs::path& p, std::string& out, size_t max_bytes) {
    out.clear();
    std::error_code ec;
    if (!fs::is_regular_file(p, ec) || ec) return false;
    const uintmax_t sz = fs::file_size(p, ec);
    if (ec || sz > max_bytes) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    out.resize(size_t(sz));
    if (sz > 0) {
        in.read(out.data(), std::streamsize(sz));
        if (!in || size_t(in.gcount()) != size_t(sz)) {
            out.clear();
            return false;
        }
    }
    return true;
}

uint32_t fnv1a_32(const uint8_t* data, size_t len) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

std::string default_saves_dir() {
    return posix_default_paths().saves_dir();
}

std::vector<std::string> candidate_default_scripts_dirs(const char* argv0) {
    std::vector<std::string> dirs;
    std::error_code ec;
    if (argv0 && *argv0) {
        fs::path exe_path = fs::weakly_canonical(fs::path(argv0), ec);
        if (!ec && exe_path.has_parent_path()) {
            fs::path sibling = exe_path.parent_path() / "scripts";
            if (fs::is_directory(sibling, ec) && !ec) dirs.push_back(sibling.string());
        }
    }
    fs::path cwd_scripts = fs::path("scripts");
    if (fs::is_directory(cwd_scripts, ec) && !ec) {
        std::string s = cwd_scripts.string();
        if (dirs.empty() || dirs.front() != s) dirs.push_back(std::move(s));
    }
    return dirs;
}


bool is_embedded_builtin_cart(const std::string& id) {
    const int n = ec_cart_count();
    for (int i = 0; i < n; ++i) {
        const char* np = ec_cart_name_ptr(i);
        const int nl = ec_cart_name_len(i);
        if (np && nl > 0 && id.size() == size_t(nl) && std::memcmp(np, id.data(), size_t(nl)) == 0) {
            return true;
        }
    }
    return false;
}

ember::linux_save::SaveTarget make_save_target(const CartSource& cart, const std::string& saves_dir) {
    const Paths paths = posix_default_paths(saves_dir);
    return paths.make_save_target(cart.id, cart.script_path, is_embedded_builtin_cart(cart.id),
                                  cart.is_official_market, true);
}

// ---- Per-cart binary .epsav saves (sibling to disk scripts, builtin/ for embedded carts, legacy .sav migration) ----
namespace {
int64_t g_next_cart_launch_tick = 0;   // cart_launch_due
bool g_keep_log_budget = false;
}  // namespace

bool load_cart_saves(const std::string& saves_dir, const CartSource& cart) {
    int32_t* slots = ec_saves();
    const int nslots = ec_save_count();
    if (!slots || nslots <= 0) return false;
    bool from_other = false;
    const ember::linux_save::SaveTarget target = make_save_target(cart, saves_dir);
    const bool ok = ember::linux_save::load_save_slots(target, slots, nslots, &from_other);
    if (!target.prefer_sibling) std::fprintf(stderr, "saves: the folder of %s cannot be written; it saves in %s\n", cart.id.c_str(), saves_dir.c_str());
    if (from_other) std::fprintf(stderr, "saves: the newer save of %s lies %s; it goes on from there\n", cart.id.c_str(), target.prefer_sibling ? "in the saves folder" : "beside the game");
    (void)ec_saves_dirty();  // clear dirty flag after loading from disk
    save_throttle().pending = false;
    return ok;
}

std::string cart_display_title(const CartSource& cart) {
    if (cart.is_bootloader || cart.id.empty()) return std::string();
    const int n = ec_catalog_count();
    for (int i = 0; i < n; ++i) {
        const char* np = ec_catalog_name_ptr(i);
        const int nl = ec_catalog_name_len(i);
        if (!np || nl <= 0 || std::string(np, size_t(nl)) != cart.id) continue;
        const char* tp = ec_catalog_title_ptr(i);
        const int tl = ec_catalog_title_len(i);
        if (tp && tl > 0) return std::string(tp, size_t(tl));
        break;
    }
    return cart.id;
}

std::string status_root_from_env() {
    const char* r = std::getenv("EMBER_POCKET_STATUS_ROOT");
    return (r && *r) ? std::string(r) : std::string();
}

bool save_cart_saves(const std::string& saves_dir, const CartSource& cart) {
    const int32_t* slots = ec_saves();
    const int nslots = ec_save_count();
    if (!slots || nslots <= 0) return false;
    return ember::linux_save::save_save_slots(make_save_target(cart, saves_dir), slots, nslots);
}

bool find_embedded_cart(const std::string& name, CartSource& out) {
    const int n = ec_cart_count();
    for (int i = 0; i < n; ++i) {
        const char* np = ec_cart_name_ptr(i);
        const int nl = ec_cart_name_len(i);
        if (!np || nl <= 0) continue;
        std::string cn(np, size_t(nl));
        if (cn == name) {
            const char* sp = ec_cart_src_ptr(i);
            const int sl = ec_cart_src_len(i);
            if (!sp || sl <= 0) return false;
            out = CartSource{};
            out.id = cn;
            out.src.assign(sp, size_t(sl));
            out.is_bootloader = (cn == "launcher" || cn == "bootloader");
            out.from_embedded = true;
            if (!out.is_bootloader) {
                const auto hm = ember::console::parse_cart_header_meta(out.src.data(), out.src.size());
                out.market_slug = cn;
                out.market_version_code = hm.version_code;
            }
            return true;
        }
    }
    return false;
}

bool find_catalog_cart_by_index(int idx, CartSource& out) {
    if (idx < 0 || idx >= ec_catalog_count()) return false;
    const char* np = ec_catalog_name_ptr(idx);
    const int nl = ec_catalog_name_len(idx);
    const char* sp = ec_catalog_src_ptr(idx);
    const int sl = ec_catalog_src_len(idx);
    if (!np || nl <= 0 || !sp || sl <= 0) return false;
    out = CartSource{};
    out.id.assign(np, size_t(nl));
    out.src.assign(sp, size_t(sl));
    out.is_bootloader = (out.id == "launcher" || out.id == "bootloader");
    return !out.src.empty();
}

bool find_catalog_cart_by_name(const std::string& name, CartSource& out) {
    const int n = ec_catalog_count();
    for (int i = 0; i < n; ++i) {
        const char* np = ec_catalog_name_ptr(i);
        const int nl = ec_catalog_name_len(i);
        if (!np || nl <= 0) continue;
        std::string cn(np, size_t(nl));
        if (cn == name) return find_catalog_cart_by_index(i, out);
    }
    return false;
}

bool find_scripts_dir_file(const std::string& scripts_dir, const std::string& name, CartSource& out) {
    if (scripts_dir.empty() || !is_safe_cart_name(name)) return false;
    std::error_code ec;
    const fs::path root = fs::canonical(fs::path(scripts_dir), ec);
    if (ec || !fs::is_directory(root, ec) || ec) return false;
    const fs::path candidates[] = {
        root / (name + ".ember"),
        root / name / "main.ember",
        root / name / (name + ".ember"),
        root / name / "cart.ember",
        root / "carts" / name / "cart.ember",
    };
    for (const fs::path& p : candidates) {
        std::error_code cand_ec;
        if (!fs::exists(p, cand_ec) || cand_ec) continue;
        const fs::path canon = fs::canonical(p, cand_ec);
        if (cand_ec || !path_strictly_within(root, canon)) continue;  // reject symlink escape
        if (fs::is_regular_file(canon, cand_ec) && !cand_ec) {
            std::string data;
            if (read_file_bytes(canon, data, size_t(ember::console::kMaxSourceBytes))) {
                out = CartSource{};
                out.id = sanitize_cart_id(name);
                out.src = std::move(data);
                out.is_bootloader = (name == "launcher" || name == "bootloader");
                out.from_disk_override = out.is_bootloader;
                out.market_record = market_record_for(root, name);   // offline: the JIT trust rule needs no MarketHost
                out.is_official_market = out.market_record == MarketRecord::Official;   // the save slot of a built-in game is shared only with a release that proves itself
                out.override_dir = root.string();
                out.override_path = canon.string();
                out.script_path = canon.string();
                return true;
            }
        }
    }
    return false;
}

fs::path bootloader_watchdog_path(const std::string& dir) {
    return fs::path(dir) / "launcher.booting";
}

void quarantine_bootloader_override(const std::string& override_dir, const std::string& override_path, bool quiet) {
    std::error_code ec;
    if (!override_path.empty() && fs::exists(override_path, ec) && !ec) {
        fs::path bad_path = fs::path(override_path);
        bad_path += ".bad";
        fs::remove(bad_path, ec);
        fs::rename(override_path, bad_path, ec);
    }
    if (!override_dir.empty()) {
        fs::remove(bootloader_watchdog_path(override_dir), ec);
    }
    if (!quiet) {
        std::fprintf(stderr, "BOOTLOADER FALLBACK: quarantined bad override '%s'; booting embedded launcher\n",
                     override_path.c_str());
    }
}

bool resolve_bootloader_cart(const std::string& scripts_dir, const std::string& market_dir,
                             CartSource& out, bool quiet) {
    // 1. Check scripts_dir (or market_dir) for launcher / bootloader override, honoring boot watchdog.
    const std::string search_dirs[2] = {scripts_dir, market_dir};
    for (const std::string& d : search_dirs) {
        if (d.empty()) continue;
        CartSource cand;
        if (find_scripts_dir_file(d, "launcher", cand) || find_scripts_dir_file(d, "bootloader", cand)) {
            std::error_code ec;
            const fs::path wd = bootloader_watchdog_path(cand.override_dir);
            if (fs::exists(wd, ec) && !ec) {
                // A crash WITH THE JIT is not proof the override is bad: the JIT guard knows this candidate's last load died
                // on the JIT, so it loads once on the interpreter and is only quarantined if that crashes too. (Not with
                // --jit-retry: choose_backend then never consumes interp_once, so the forgiven load would be on the JIT again
                // and a deterministic JIT crash would loop at every boot instead of reaching the embedded launcher.)
                JitGuard* g = backend_policy().guard;
                if (g && !backend_policy().jit_retry && !g->interp_once_key().empty() && g->interp_once_key() == jit_key(cand.id, cand.src)) {
                    std::error_code rm;
                    fs::remove(wd, rm);
                    out = std::move(cand);
                    return true;
                }
                quarantine_bootloader_override(cand.override_dir, cand.override_path, quiet);
                break;
            }
            out = std::move(cand);
            return true;
        }
    }
    // 2. Check embedded carts for launcher / bootloader.
    if (find_embedded_cart("launcher", out)) return true;
    if (find_embedded_cart("bootloader", out)) return true;
    // 3. Fallback to first catalog cart or first embedded cart.
    if (ec_catalog_count() > 0) {
        const char* np = ec_catalog_name_ptr(0);
        const int nl = ec_catalog_name_len(0);
        if (np && nl > 0 && find_scripts_dir_file(scripts_dir, std::string(np, size_t(nl)), out)) {
            return true;
        }
        if (find_catalog_cart_by_index(0, out)) return true;
    }
    if (ec_cart_count() > 0) {
        const char* np = ec_cart_name_ptr(0);
        const int nl = ec_cart_name_len(0);
        if (np && nl > 0) return find_embedded_cart(std::string(np, size_t(nl)), out);
    }
    return false;
}

bool resolve_cart_request(const std::string& req, const std::string& scripts_dir,
                          const std::string& market_dir, CartSource& out, bool quiet) {
    if (req.empty()) return resolve_bootloader_cart(scripts_dir, market_dir, out, quiet);

    // Direct .ember file path on disk (unlinked local draft; never market-synced).
    std::error_code ec;
    fs::path p(req);
    if (fs::is_regular_file(p, ec) && !ec) {
        std::string data;
        if (read_file_bytes(p, data, size_t(ember::console::kMaxSourceBytes))) {
            out = CartSource{};
            out.id = sanitize_cart_id(p.stem().string());
            out.src = std::move(data);
            out.is_bootloader = (out.id == "launcher" || out.id == "bootloader");
            std::error_code canon_ec;
            const fs::path abs_p = fs::weakly_canonical(p, canon_ec);
            out.script_path = (!canon_ec ? abs_p : p).string();
            out.from_direct_file = true;
            // a file that lies beside a Market record (the games folder) is judged by that record like any other cart of the Market
            out.market_record = market_record_for(p.parent_path().empty() ? fs::path(".") : p.parent_path(), p.stem().string());
            if (!canon_ec && out.market_record != MarketRecord::Community && out.market_record != MarketRecord::Unreadable) {   // a link: the record beside the file it names counts as well
                const MarketRecord there = market_record_for(abs_p.parent_path(), abs_p.stem().string());
                if (there != MarketRecord::None) out.market_record = there;
            }
            return true;
        }
    }
    // Prefer scripts_dir flat <name>.ember over unbundled <name>/main.ember source directories.
    if (find_scripts_dir_file(scripts_dir, req, out)) return true;
    if (!market_dir.empty() && market_dir != scripts_dir && find_scripts_dir_file(market_dir, req, out)) return true;
    if (find_catalog_cart_by_name(req, out)) return true;
    if (find_embedded_cart(req, out)) return true;
    return false;
}

void sync_cart_market_link(CartSource& cart, const ember::linux_market::MarketHost& market) {
    if (cart.is_bootloader || cart.from_direct_file) {
        cart.market_slug.clear();
        cart.market_version_code = 0;
        return;
    }
    int vc = 0;
    if (!cart.script_path.empty()) {
        const std::string stem = fs::path(cart.script_path).stem().string();
        if (!stem.empty() && market.lookup_installed_market_slug(stem, vc)) {
            cart.market_slug = stem;
            cart.market_version_code = vc;
            return;
        }
    }
    if (market.lookup_installed_market_slug(cart.id, vc)) {
        cart.market_slug = cart.id;
        cart.market_version_code = vc;
        return;
    }
    if (!cart.from_embedded) {
        cart.market_slug.clear();
        cart.market_version_code = 0;
        // A cart that is the same text as the built-in game of its name, byte for byte, is that game and keeps its scoreboard: the handheld
        // packages carry the bundled games as files beside the program, and the catalog hands a built-in one over without the from_embedded
        // mark. A changed file, or another cart under the same name, gets none.
        CartSource built_in;
        if (find_embedded_cart(cart.id, built_in) && !built_in.is_bootloader && built_in.src == cart.src) {
            cart.market_slug = built_in.market_slug;
            cart.market_version_code = built_in.market_version_code;
        }
    }
}

// After ec_load (rc its result): a cold start (0) has cleared the console's big-save slots and stands before the game's @entry. The stored saves go in, then it runs, so blob_load
// works there as it does in a tick. Any other rc comes back as it is.
static int hand_over_and_begin(const CartSource& cart, const std::string& saves_dir, int rc) {
    if (rc != 0) return rc;
    ember::linux_save::blob_host().bind(make_save_target(cart, saves_dir), cart.src.find("blob_save") != std::string::npos);
    rc = ec_begin();
    if (rc != 0) ember::linux_save::blob_host().unbind();   // its @entry stopped: nothing it saved on the way is stored
    return rc;
}

bool load_cart_into_core(const CartSource& cart, const std::string& saves_dir, bool quiet,
                         ember::linux_market::MarketHost* market = nullptr) {
    if (cart.src.size() > size_t(ember::console::kMaxSourceBytes)) {
        std::fprintf(stderr, "error: cart '%s' exceeds max source size (%zu bytes)\n",
                     cart.id.c_str(), cart.src.size());
        return false;
    }
    const int len = int(cart.src.size());
    char* buf = ec_src_buffer(len);
    if (!buf) {
        std::fprintf(stderr, "error: cart '%s' exceeds max source size (%d bytes)\n",
                     cart.id.c_str(), len);
        return false;
    }
    if (len > 0) std::memcpy(buf, cart.src.data(), size_t(len));
    if (!g_keep_log_budget) console_log_reset();   // a game started by a game goes on with that game's log limit
    g_keep_log_budget = false;
    ec_set_bootloader_mode(cart.is_bootloader ? 1 : 0);
    if (cart.is_bootloader) {
        const auto hm = ember::console::parse_cart_header_meta(cart.src.data(), cart.src.size());
        if (hm.version_code > 0) ec_set_bootloader_version_code(hm.version_code);
    }
    if (market) market->on_cart_changed();
    if (!cart.is_bootloader && !cart.market_slug.empty()) {
        const std::string sha = cart_text_sha256(cart.src);
        ec_lb_set_cart(cart.market_slug.c_str(), sha.c_str(), cart.market_version_code);
    } else {
        ec_lb_clear_cart();
    }
    load_cart_saves(saves_dir, cart);
    if (g_fresh_seed_each_load) {
        const uint32_t seed = ember::pocket::fresh_seed();
        ec_set_seed(seed);
        if (!quiet) std::printf("SEED %u\n", seed);
    }
    // The one choke point where the backend is chosen (ec_set_backend is sticky, so a community cart's interpreter choice must
    // not leak into the next load): every first boot, launch, menu return, bootloader reload and trap fallback comes through here.
    BackendPolicy& policy = backend_policy();
    if (policy.guard) policy.guard->disarm();   // a clean switch from the previous cart
    const BackendChoice choice = choose_backend(cart, policy);
    ec_set_backend(choice.jit ? 0 : 1);
    if (choice.jit) ec_set_codegen_spec(choice.level_spec.c_str());   // checked when pocket_main resolved it; "0" for a cart a crash moved to level 0
    if (choice.jit && policy.guard) policy.guard->arm(jit_key(cart.id, cart.src), jit_level_of_spec(choice.level_spec));
    int rc;
    ec_hold_start(1);   // the game's @entry waits until its stored saves are handed over (hand_over_and_begin)
    { EMBER_LT(EcLoad); rc = ec_load(len, 1); }  // FORCE_COLD
    lt_report("ec_load");
    // rc == -1 (compile error): ec_stat(16) still describes the OLD module, so it must not be consulted; a fallback to the
    // interpreter is not a JIT run either.
    if (policy.guard && (rc == -1 || ec_stat(16) == 0)) policy.guard->disarm();
    if (rc != -1 && !quiet) {
        if (ec_stat(16) != 0) std::fprintf(stderr, "backend: %s\n", backend_line_name(ec_stat(16), ec_stat(19)).c_str());
        else std::fprintf(stderr, "backend: interpreter (%s)\n",
                          !choice.reason.empty() ? choice.reason.c_str() : ec_backend_reason());
    }
    rc = hand_over_and_begin(cart, saves_dir, rc);
    if (rc != 0) {
        std::fprintf(stderr, "error: failed to load cart '%s' (rc=%d):\n%s\n", cart.id.c_str(), rc, diag_in_files(cart).c_str());
        // The core already holds this cart's save slots (and, after a failed @entry, its module), while the host still names the cart
        // before it: drop what would be written under that name. The caller loads another cart (the launcher) next.
        (void)ec_saves_dirty();
        save_throttle().pending = false;
        ember::linux_save::blob_host().unbind();
        return false;
    }
    if (!quiet) {
        std::printf("BOOT %s (%d bytes, catalog=%d)\n",
                    cart.id.c_str(), len, ec_catalog_count());
    }
    return true;
}

std::string diag_in_files(const CartSource& cart) {
    const char* dp = ec_diag_ptr();
    return ember::pocket::lines::in_files(cart.src, std::string(dp ? dp : "", dp ? size_t(std::max(0, ec_diag_len())) : 0));
}

int hot_swap_cart(CartSource& cart, std::string& diag, const std::string& saves_dir, bool cold) {
    diag.clear();
    std::string data;
    if (cart.script_path.empty() || !read_file_bytes(fs::path(cart.script_path), data, size_t(ember::console::kMaxSourceBytes))) {
        diag = "load\t0\t0\tthe game file cannot be read\n";
        return -3;
    }
    char* buf = ec_src_buffer(int(data.size()));
    if (!buf) { diag = "load\t0\t0\tsource too large\n"; return -1; }
    if (!data.empty()) std::memcpy(buf, data.data(), data.size());
    ec_hold_start(1);
    int rc = ec_load(int(data.size()), cold ? 1 : 0);   // not cold: the globals that kept their names and types keep their values
    if (rc == 0) { cart.src = data; rc = hand_over_and_begin(cart, saves_dir, rc); }   // it started afresh (asked for, or its @entry had stopped before): its slots are empty until the saves are handed over
    { const char* dp = ec_diag_ptr(); diag = ember::pocket::lines::in_files(data, std::string(dp ? dp : "", dp ? size_t(std::max(0, ec_diag_len())) : 0)); }
    if (rc != -1) { cart.src = std::move(data); ++cart.src_gen; }
    return rc;
}

bool load_cart_with_watchdog(CartSource& cart, const std::string& saves_dir, bool quiet, bool& watchdog_armed,
                             ember::linux_market::MarketHost* market = nullptr) {
    watchdog_armed = false;
    if (market) sync_cart_market_link(cart, *market);
    if (cart.is_bootloader && cart.from_disk_override && !cart.override_dir.empty()) {
        const fs::path wd = bootloader_watchdog_path(cart.override_dir);
        static const char kBooting[] = "booting\n";
        ember::linux_save::atomic_write_file(wd, reinterpret_cast<const uint8_t*>(kBooting), sizeof kBooting - 1);
        watchdog_armed = true;
        set_boot_marker(wd.string());
        if (load_cart_into_core(cart, saves_dir, quiet, market)) {
            return true;
        }
        quarantine_bootloader_override(cart.override_dir, cart.override_path, quiet);
        watchdog_armed = false;
        CartSource fallback;
        if (!find_embedded_cart("launcher", fallback) && !find_embedded_cart("bootloader", fallback)) {
            return false;
        }
        cart = std::move(fallback);
        return load_cart_into_core(cart, saves_dir, quiet, market);
    }
    return load_cart_into_core(cart, saves_dir, quiet, market);
}

void clear_bootloader_watchdog(const CartSource& cart, bool& watchdog_armed) {
    if (!watchdog_armed) return;
    watchdog_armed = false;
    set_boot_marker(std::string());
    if (!cart.override_dir.empty()) {
        std::error_code ec;
        fs::remove(bootloader_watchdog_path(cart.override_dir), ec);
    }
}

namespace {
size_t g_log_sent = 0;
bool g_log_noted = false;
std::string g_last_trap;
}  // namespace

size_t console_log_allow(size_t n) {
    const size_t room = g_log_sent >= kConsoleLogBudgetBytes ? 0 : kConsoleLogBudgetBytes - g_log_sent;
    const size_t take = std::min(n, room);
    g_log_sent += take;
    return take;
}
void console_log_reset() {
    g_log_sent = 0;
    g_log_noted = false;
    g_last_trap.clear();
}
bool trap_report_due(const std::string& what) {
    if (what == g_last_trap) return false;
    g_last_trap = what;
    return true;
}

bool cart_launch_due(bool from_launcher, int64_t tick) {
    if (from_launcher) { g_keep_log_budget = false; return true; }
    if (tick < g_next_cart_launch_tick) return false;
    g_next_cart_launch_tick = tick + kCartLaunchGapTicks;
    g_keep_log_budget = true;
    return true;
}
void cart_launch_over() { g_keep_log_budget = false; }

SaveThrottle& save_throttle() {
    static SaveThrottle t;
    return t;
}
bool saves_to_write(bool force) {
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    return save_throttle().take(ec_saves_dirty() != 0, force, now);
}

void flush_console_log(bool quiet) {
    const int n = ec_log_len();
    const char* ptr = ec_log_ptr();
    if (ptr && n > 0 && !quiet) {
        const size_t ok = console_log_allow(size_t(n));
        if (ok > 0) {
            std::fwrite(ptr, 1, ok, stdout);
            if (ptr[ok - 1] != '\n') std::fputc('\n', stdout);
        }
        if (ok < size_t(n) && !g_log_noted) {
            g_log_noted = true;
            std::fputs("log: the cart wrote more than 1 MB this run; the rest is dropped\n", stdout);
        }
    }
    ec_log_clear();
}

bool write_lit_ppm_3x(const std::string& path) {
    const uint8_t* fb = ec_framebuffer();
    const uint8_t* pal = ec_palette_rgba();
    const uint8_t* disp = ec_display();
    if (!fb || !pal || !disp) return false;
    const uint8_t* plane = disp[2] ? ec_light_plane() : nullptr;
    const int w = ec_width(), h = ec_height(), k = 3;
    if (w <= 0 || h <= 0) return false;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", w * k, h * k);
    std::vector<uint8_t> img(size_t(w) * k * size_t(h) * k * 3);
    ember::console::lit::frame(fb, pal, plane, int(disp[1]), w, h, k, img.data());
    const size_t written = std::fwrite(img.data(), 1, img.size(), f);
    const bool closed_ok = (std::fclose(f) == 0);
    return written == img.size() && closed_ok;
}
void render_fb_rgba(uint32_t* dst_rgba, int w, int h) {
    const uint8_t* fb = ec_framebuffer();
    const uint8_t* pal = ec_palette_rgba();
    const uint8_t* disp = ec_display();
    if (!dst_rgba || !fb || !pal || !disp || w <= 0 || h <= 0) return;
    const int backlight = int(disp[1]);
    const uint8_t* plane = disp[2] ? ec_light_plane() : nullptr;

    for (int i = 0; i < w * h; ++i) {
        uint8_t rgb[3];
        const int lv = ember::console::lit::pixel_level(plane, i, backlight);
        ember::console::lit::rgb(pal, fb[i], lv, rgb);
        // ABGR8888 (the SDL texture format) stores bytes as R, G, B, A in memory on little-endian.
        dst_rgba[i] = uint32_t(rgb[0]) |
                      (uint32_t(rgb[1]) << 8) |
                      (uint32_t(rgb[2]) << 16) |
                      (0xFFu << 24);
    }
}

bool parse_shell_kind(const std::string& v, ember::shell::ShellKind& out) {
    if (v == "pocket") { out = ember::shell::ShellKind::Pocket; return true; }
    if (v == "plus")   { out = ember::shell::ShellKind::Plus;   return true; }
    return false;
}

const char* shell_kind_name(ember::shell::ShellKind kind) {
    return kind == ember::shell::ShellKind::Plus ? "plus" : "pocket";
}

std::string cart_preferred_shell(const CartSource& cart) {
    if (cart.src.empty()) return std::string();
    return ember::console::parse_cart_header_meta(cart.src.data(), cart.src.size()).preferred_shell;
}

ember::shell::ShellKind resolve_shell_kind(bool cli_explicit, ember::shell::ShellKind cli_kind,
                                           const char* env_console,
                                           const std::string& cart_preferred) {
    if (cli_explicit) return cli_kind;
    if (env_console && *env_console) {
        ember::shell::ShellKind ek = ember::shell::ShellKind::Pocket;
        if (parse_shell_kind(env_console, ek)) return ek;
    }
    if (!cart_preferred.empty()) {
        ember::shell::ShellKind ck = ember::shell::ShellKind::Pocket;
        if (parse_shell_kind(cart_preferred, ck)) return ck;
    }
    return ember::shell::ShellKind::Pocket;
}

ember::shell::ShellKind active_shell_for_cart(const Options& opt, const CartSource& cart) {
    if (opt.console_shell_explicit || opt.console_shell_env) return opt.console_shell;
    ember::shell::ShellKind ck = ember::shell::ShellKind::Pocket;
    const std::string pref = cart_preferred_shell(cart);
    if (!pref.empty() && parse_shell_kind(pref, ck)) return ck;
    return ember::shell::ShellKind::Pocket;
}

ember::shell::WindowSize initial_window_size(const Options& opt, int full_scale) {
    using ember::shell::Border;
    if (opt.border == Border::Full) {
        if (opt.scale > 0) return ember::shell::full_window_for_scale(opt.scale, opt.console_shell);
        if (!opt.explicit_size) return ember::shell::full_window_for_scale(full_scale, opt.console_shell);
    }
    if (opt.scale > 0) return {ember::shell::kSrcW * opt.scale, ember::shell::kSrcH * opt.scale};
    return {opt.win_w, opt.win_h};
}

bool write_screen_state(const std::string& path, int look, int ladder_level, bool calm, float gain, int shown_level) {
    const uint8_t* fb = ec_framebuffer();
    const uint8_t* pal = ec_palette_rgba();
    const uint8_t* disp = ec_display();
    if (!fb || !pal || !disp || ec_width() != 160 || ec_height() != 144) return false;
    std::vector<uint8_t> out;
    out.reserve(kScreenStateBytes);
    out.insert(out.end(), {'E', 'P', 'S', 'S', 1});
    out.push_back(uint8_t(look >= 0 ? look + 1 : 0));
    out.push_back(uint8_t(ladder_level));
    out.push_back(calm ? 1 : 0);
    uint32_t gbits;
    std::memcpy(&gbits, &gain, 4);
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(gbits >> (8 * i)));
    out.push_back(uint8_t(shown_level));
    out.push_back(disp[2] ? 1 : 0);
    out.insert(out.end(), fb, fb + 23040);
    if (disp[2]) {
        const uint8_t* plane = ec_light_plane();
        out.insert(out.end(), plane, plane + 23040);
    } else {
        out.insert(out.end(), 23040, uint8_t(0));
    }
    out.insert(out.end(), pal, pal + 64);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t written = std::fwrite(out.data(), 1, out.size(), f);
    const bool closed_ok = (std::fclose(f) == 0);
    return written == out.size() && closed_ok;
}

int wait_display_gate(const std::string& path, int timeout_ms, const char** how) {
    const char* dummy = nullptr;
    if (!how) how = &dummy;
    *how = "unusable";
#if defined(__unix__) || defined(__APPLE__)
    if (path.empty() || timeout_ms < 0) return 0;
    // O_NONBLOCK: opening the read end of a pipe nobody writes to does not block. A path that is not a pipe is refused (a file would read at once).
    const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 0;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISFIFO(st.st_mode)) { ::close(fd); return 0; }
    const auto t0 = std::chrono::steady_clock::now();
    auto waited = [&]() { return int(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()); };
    *how = "timeout";
    for (;;) {
        const int left = timeout_ms - waited();
        if (left <= 0) break;
        struct pollfd pf = {fd, POLLIN, 0};
        const int r = ::poll(&pf, 1, left);
        if (r < 0 && errno != EINTR) break;
        if (r > 0 && (pf.revents & POLLIN)) {
            char b[16];
            if (::read(fd, b, sizeof b) > 0) { *how = "word"; break; }
        }
        // POLLHUP without data (a writer came and went): nothing more will come, sleep out the rest in short steps instead of spinning.
        if (r > 0 && (pf.revents & POLLHUP) && !(pf.revents & POLLIN)) ::usleep(20000);
    }
    const int w = waited();
    ::close(fd);
    return w;
#else
    (void)path; (void)timeout_ms;
    return 0;
#endif
}

bool write_window_ppm(const std::string& path, int w, int h, const uint8_t* rgb) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    const size_t n = size_t(w) * size_t(h) * 3;
    const size_t written = std::fwrite(rgb, 1, n, f);
    const bool closed_ok = (std::fclose(f) == 0);
    return written == n && closed_ok;
}

namespace {

int dump_audio_rate() {
    if (const char* e = std::getenv("EMBER_POCKET_AUDIO_RATE"); e && *e && std::strcmp(e, "auto") != 0) {
        int v = 0;
        if (parse_int_arg(e, v) && v >= AudioScheduler::kMinRate && v <= AudioScheduler::kMaxRate) return v;
        std::fprintf(stderr, "warning: ignoring EMBER_POCKET_AUDIO_RATE='%s' (expected auto or %d to %d)\n",
                     e, AudioScheduler::kMinRate, AudioScheduler::kMaxRate);
    }
    return 48000;
}

bool is_raw_pcm_path(const std::string& path) {
    if (path.size() < 4) return false;
    const char* s = path.c_str() + path.size() - 4;
    return s[0] == '.' &&
           (s[1] == 'p' || s[1] == 'P') &&
           (s[2] == 'c' || s[2] == 'C') &&
           (s[3] == 'm' || s[3] == 'M');
}

bool any_non_zero(const int32_t* ptr, int count) {
    if (!ptr) return false;
    for (int i = 0; i < count; ++i) {
        if (ptr[i] != 0) return true;
    }
    return false;
}

void push_le16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(uint8_t(v & 0xFFu));
    out.push_back(uint8_t((v >> 8) & 0xFFu));
}

void push_le32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v & 0xFFu));
    out.push_back(uint8_t((v >> 8) & 0xFFu));
    out.push_back(uint8_t((v >> 16) & 0xFFu));
    out.push_back(uint8_t((v >> 24) & 0xFFu));
}

bool write_audio_dump_file(const std::string& path, const std::vector<uint8_t>& pcm_bytes, int rate) {
    const bool raw_pcm = is_raw_pcm_path(path);
    if (!raw_pcm && pcm_bytes.size() > size_t(UINT32_MAX - 36u)) {
        return false;
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = true;
    if (!raw_pcm) {
        const uint32_t data_bytes = uint32_t(pcm_bytes.size());
        const uint32_t sr = uint32_t(rate);
        std::vector<uint8_t> hdr;
        hdr.reserve(44);
        hdr.insert(hdr.end(), {'R', 'I', 'F', 'F'});
        push_le32(hdr, 36u + data_bytes);
        hdr.insert(hdr.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
        push_le32(hdr, 16u);        // PCM fmt chunk size
        push_le16(hdr, 1u);         // PCM linear integer
        push_le16(hdr, 1u);         // mono
        push_le32(hdr, sr);         // sample rate
        push_le32(hdr, sr * 2u);    // byte rate (mono * 16-bit)
        push_le16(hdr, 2u);         // block align
        push_le16(hdr, 16u);        // bits per sample
        hdr.insert(hdr.end(), {'d', 'a', 't', 'a'});
        push_le32(hdr, data_bytes);
        ok = (std::fwrite(hdr.data(), 1, hdr.size(), f) == hdr.size());
    }
    if (ok && !pcm_bytes.empty()) {
        ok = (std::fwrite(pcm_bytes.data(), 1, pcm_bytes.size(), f) == pcm_bytes.size());
    }
    const bool closed_ok = (std::fclose(f) == 0);
    return ok && closed_ok;
}

class OfflineAudioDump {
public:
    OfflineAudioDump(int rate, bool muted) : rate_(rate), sch_(rate) {
        sch_.even = false;  // tick t starts directly at tick_offset(t) with zero device-buffer offset
        sch_.muted.store(muted, std::memory_order_relaxed);
    }

    int rate() const { return rate_; }
    size_t frames() const { return frames_; }
    uint32_t fnv32() const { return fnv1a_32(pcm_bytes_.data(), pcm_bytes_.size()); }

    void clear_voices() { sch_.clear_voices(); }

    void step_tick(int64_t tick, const int32_t* aq, int count, int music_from,
                   const int32_t* filters, const int32_t* mix) {
        const bool need_filters = any_non_zero(filters, AudioScheduler::kFilterFields * 3) ||
                                  any_non_zero(mix, AudioScheduler::kMixFields);
        if (need_filters && !filters_tried_) {
            filters_tried_ = true;
            const char* env_off = std::getenv("EMBER_POCKET_FILTERS");
            if (!(env_off && std::strcmp(env_off, "0") == 0)) {
                auto f = std::make_unique<EmberLaneFilters>();
                std::string err;
                if (f->init(rate_, 1, err)) {
                    filters_ = std::move(f);
                    sch_.set_lane_hook(filters_.get(), 3);
                    sch_.set_clock_for_test(&DetClock::next, &clock_);
                }
            }
        }
        const int clamped_music = count > 0 ? std::clamp(music_from, 0, count) : 0;
        sch_.queue(aq, count, clamped_music, tick, 0, filters, mix);

        const int64_t start = AudioScheduler::tick_offset(tick, rate_);
        const int64_t end = AudioScheduler::tick_offset(tick + 1, rate_);
        int64_t remaining = std::max<int64_t>(0, end - start);
        float buf[AudioScheduler::kChunk];
        while (remaining > 0) {
            const int n = int(std::min<int64_t>(remaining, AudioScheduler::kChunk));
            sch_.render(buf, n);
            for (int i = 0; i < n; ++i) {
                const float s = std::isfinite(buf[i]) ? std::clamp(buf[i], -1.0f, 1.0f) : 0.0f;
                const int32_t scaled = int32_t(std::lround(double(s) * 32767.0));
                const uint16_t u = uint16_t(int16_t(std::clamp(scaled, -32768, 32767)));
                pcm_bytes_.push_back(uint8_t(u & 0xFFu));
                pcm_bytes_.push_back(uint8_t((u >> 8) & 0xFFu));
            }
            frames_ += size_t(n);
            remaining -= n;
        }
    }

    bool write(const std::string& path) const {
        return write_audio_dump_file(path, pcm_bytes_, rate_);
    }

private:
    struct DetClock {
        int64_t ticks = 0;
        static int64_t next(void* user) { return ++static_cast<DetClock*>(user)->ticks; }
    };

    int rate_ = 48000;
    AudioScheduler sch_;
    std::unique_ptr<EmberLaneFilters> filters_;
    DetClock clock_;
    bool filters_tried_ = false;
    std::vector<uint8_t> pcm_bytes_;
    size_t frames_ = 0;
};

}  // namespace

void print_window_line(const Options& opt, const ember::shell::ShellLayout& L, const char* renderer, uint32_t win_fnv) {
    using ember::shell::Mode;
    const char* mode = L.mode == Mode::Full ? "full" : (L.mode == Mode::Handheld ? "handheld" : "bare");
    std::printf("WINDOW border=%s mode=%s size=%dx%d cells=%d screen=%d,%d,%d,%d shell=%d,%d,%d renderer=%s display=%s win_fnv=%08x",
                opt.border == ember::shell::Border::Full ? "full" : "handheld", mode, L.w, L.h, L.cells,
                L.screen.x, L.screen.y, L.screen.w, L.screen.h, L.shell_x, L.shell_y, L.shell_w, renderer, ember::display::look_name(opt.look), win_fnv);
    if (L.bar) std::printf(" bar=%d,%d,%d,%d", L.row.x0, L.row.y0, L.row.x1 - L.row.x0, L.row.y1 - L.row.y0);   // the row rect: the only pixels the bar paints over the bezel
    if (L.kind == ember::shell::ShellKind::Plus) std::printf(" console=plus");
    std::printf("\n");
}

bool parse_pointer_script(const std::string& spec, std::vector<PointerEvent>& out) {
    out.clear();
    if (spec.empty()) return true;
    size_t i = 0;
    while (i <= spec.size()) {
        size_t semi = spec.find(';', i);
        if (semi == std::string::npos) semi = spec.size();
        const std::string item = spec.substr(i, semi - i);
        i = semi + 1;
        if (item.empty()) {
            if (semi >= spec.size()) break;  // a trailing ';' is fine
            return false;
        }
        const size_t colon = item.find(':');
        const size_t c1 = colon == std::string::npos ? colon : item.find(',', colon + 1);
        const size_t c2 = c1 == std::string::npos ? c1 : item.find(',', c1 + 1);
        if (c2 == std::string::npos || item.size() != c2 + 2) return false;
        PointerEvent e;
        if (!parse_int_arg(item.substr(0, colon).c_str(), e.tick) || e.tick < 0 ||
            !parse_int_arg(item.substr(colon + 1, c1 - colon - 1).c_str(), e.x) ||
            !parse_int_arg(item.substr(c1 + 1, c2 - c1 - 1).c_str(), e.y)) {
            return false;
        }
        e.kind = item[c2 + 1];
        if (e.kind != 'd' && e.kind != 'm' && e.kind != 'u') return false;
        out.push_back(e);
    }
    std::stable_sort(out.begin(), out.end(), [](const PointerEvent& a, const PointerEvent& b) { return a.tick < b.tick; });
    return true;
}

int run_headless(const Options& opt, CartSource& current, ember::linux_market::MarketHost& market, bool& watchdog_armed) {
    std::map<int, ember::console::ScriptFrame> script;
    if (!parse_input_spec(opt.input_spec, script)) {
        std::fprintf(stderr, "error: invalid --input specification '%s'\n", opt.input_spec.c_str());
        return 2;
    }

    std::vector<PointerEvent> pointer_events;
    if (!parse_pointer_script(opt.pointer_script, pointer_events)) {
        std::fprintf(stderr, "error: invalid --pointer-script specification '%s'\n", opt.pointer_script.c_str());
        return 2;
    }
    // Pointers hit-test the same layout the --dump-window-ppm compositor uses; they act in full mode only.
    ember::shell::ShellKind shell_now = active_shell_for_cart(opt, current);
    auto make_ptr_layout = [&](ember::shell::ShellKind sk) {
        Options p_opt = opt;
        p_opt.console_shell = sk;
        const ember::shell::WindowSize ws = initial_window_size(p_opt, 3);
        return ember::shell::layout_shell(p_opt.border, ws.w, ws.h, p_opt.fit_scale, p_opt.status, sk);
    };
    ember::shell::ShellLayout ptr_layout = make_ptr_layout(shell_now);
    ember::shell::PointerSet pointers;
    size_t next_pointer_event = 0;
    auto sync_shell = [&]() {
        const ember::shell::ShellKind next_shell = active_shell_for_cart(opt, current);
        if (next_shell != shell_now) {
            shell_now = next_shell;
            ptr_layout = make_ptr_layout(shell_now);
            pointers.clear();
        }
    };

    ember::console::ScriptFrame held;   // persistent --input state only; pointer bits never go in here
    int tick_buttons = 0;   // what the last tick actually saw (input | pointers)
    int launch_count = 0;
    int completed_ticks = 0;
    std::unique_ptr<OfflineAudioDump> audio_dump;
    if (!opt.dump_audio.empty()) {
        audio_dump = std::make_unique<OfflineAudioDump>(dump_audio_rate(), opt.no_audio);
    }

    // EMBER_POCKET_PERF=1: PERF per wall second of this loop and PERF_SUMMARY per minute and at exit, on stderr (draw/present 0, one step a frame).
    const char* perf_env = std::getenv("EMBER_POCKET_PERF");
    const bool perf_on = perf_env && std::strcmp(perf_env, "1") == 0;
    PerfStats perf;
    int perf_sec = 0;
    auto perf_now_ms = []() {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    double perf_last_ms = perf_now_ms();

    for (int t = 0; t < opt.ticks && !g_quit_requested; ++t) {
        auto it = script.find(t);
        if (it != script.end()) held = it->second;

        for (; next_pointer_event < pointer_events.size() && pointer_events[next_pointer_event].tick <= t; ++next_pointer_event) {
            const PointerEvent& pe = pointer_events[next_pointer_event];
            if (pe.kind == 'd') pointers.down(ptr_layout, -1, pe.x, pe.y);   // a ? press only toggles labels in a window
            else if (pe.kind == 'm') pointers.move(ptr_layout, -1, pe.x, pe.y);
            else pointers.up(-1);
        }
        tick_buttons = held.mask | pointers.game_bits() | pointers.take_latched();

        const double perf_t0 = perf_on ? perf_now_ms() : 0.0;
        if (const char* pc = std::getenv("EMBER_POCKET_PAD_CAPS")) ec_set_pad_caps(int(std::strtol(pc, nullptr, 0)));
        int tick_axes[4] = {held.axes[0], held.axes[1], held.axes[2], held.axes[3]};
        if (shell_now == ember::shell::ShellKind::Plus) {
            for (int i = 0; i < 4; ++i) tick_axes[i] = std::clamp(tick_axes[i] + pointers.axis(i), -127, 127);
        }
        const int trc = ec_tick_ex(tick_buttons, tick_axes[0], tick_axes[1], tick_axes[2], tick_axes[3]);
        ember::linux_save::blob_host().poll();
        if (audio_dump && trc == 0) {
            audio_dump->step_tick(t, ec_audio_ptr(), ec_audio_count(), ec_audio_music(),
                                  ec_audio_filters(), ec_audio_mix());
        }
        if (perf_on) {
            const double t1 = perf_now_ms();
            perf.add_tick(t1 - perf_t0, ec_stat(1));
            perf.add_vox(ec_stat(18) / 1000.0);
            perf.add_frame(1, 0.0, 0.0);
            if (t1 - perf_last_ms >= 1000.0) {
                perf_last_ms = t1;
                ++perf_sec;
                std::fprintf(stderr, "%s\n", perf.take_second(perf_sec, 0.0, perf_backend_name(ec_stat(16), ec_stat(19)).c_str()).c_str());
                if (perf_sec % 60 == 0) std::fprintf(stderr, "%s\n", perf.take_summary(perf_sec, perf_backend_name(ec_stat(16), ec_stat(19)).c_str()).c_str());   // bounds window_ms
            }
        }
        flush_console_log(opt.quiet);
        if (saves_to_write(trc != 0)) {
            save_cart_saves(opt.saves_dir, current);
        }
        if (trc != 0) {
            if (watchdog_armed && current.is_bootloader && current.from_disk_override) {
                quarantine_bootloader_override(current.override_dir, current.override_path, opt.quiet);
                watchdog_armed = false;
                CartSource fallback;
                if (find_embedded_cart("launcher", fallback) || find_embedded_cart("bootloader", fallback)) {
                    if (audio_dump) audio_dump->clear_voices();
                    if (load_cart_into_core(fallback, opt.saves_dir, opt.quiet, &market)) {
                        current = std::move(fallback);
                        sync_shell();
                        completed_ticks = t + 1;
                        continue;
                    }
                }
            }
            std::fprintf(stderr, "error: trap at tick %d in cart '%s': %s\n", t, current.id.c_str(), diag_in_files(current).c_str());
            return 70;
        } else {
            jit_guard().tick_clean();   // only a tick that returned 0 counts toward the 300 clean ticks
            if (watchdog_armed) clear_bootloader_watchdog(current, watchdog_armed);
        }

        market.poll();
        if (market.take_bootloader_reload()) {
            CartSource next_boot;
            if (resolve_bootloader_cart(opt.scripts_dir, market.install_dir(), next_boot, opt.quiet)) {
                if (load_cart_with_watchdog(next_boot, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
                    current = std::move(next_boot);
                    sync_shell();
                }
            }
        }

        if (ec_has_pending_launch() && cart_launch_due(current.is_bootloader, t)) {
            char name_buf[128] = {};
            const int idx = ec_take_pending_launch(name_buf, int(sizeof(name_buf)));
            if (idx >= 0) {
                ember::linux_save::blob_host().leave([] { ec_tick_ex(0, 0, 0, 0, 0); });
                if (saves_to_write(true)) save_cart_saves(opt.saves_dir, current);
                CartSource next;
                if (!find_scripts_dir_file(opt.scripts_dir, name_buf, next) &&
                    !(!market.install_dir().empty() && market.install_dir() != opt.scripts_dir &&
                      find_scripts_dir_file(market.install_dir(), name_buf, next)) &&
                    !find_catalog_cart_by_index(idx, next) &&
                    !resolve_cart_request(name_buf, opt.scripts_dir, market.install_dir(), next, opt.quiet)) {
                    std::fprintf(stderr, "error: pending launch '%s' (idx=%d) could not be resolved\n",
                                 name_buf, idx);
                    return 1;
                }
                ++launch_count;
                if (!opt.quiet) {
                    std::printf("LAUNCH t=%d target=%s idx=%d\n", t, next.id.c_str(), idx);
                }
                if (!load_cart_with_watchdog(next, opt.saves_dir, opt.quiet, watchdog_armed, &market)) return 2;
                if (audio_dump) audio_dump->clear_voices();
                current = std::move(next);
                sync_shell();
            }
            cart_launch_over();
        }
        completed_ticks = t + 1;
    }

    if (perf_on) std::fprintf(stderr, "%s\n", perf.take_summary(perf_sec, perf_backend_name(ec_stat(16), ec_stat(19)).c_str()).c_str());
    if (perf_on) std::fprintf(stderr, "SUN_MS mean=%.3f\n", ec_sun_ms());
    ember::linux_save::blob_host().leave([] { ec_tick_ex(0, 0, 0, 0, 0); });
                if (saves_to_write(true)) save_cart_saves(opt.saves_dir, current);
    if (!opt.dump_ppm.empty() && !write_lit_ppm_3x(opt.dump_ppm)) {
        std::fprintf(stderr, "error: failed to write PPM '%s'\n", opt.dump_ppm.c_str());
        return 1;
    }

    // --dump-window-ppm: the SDL-free reference compositor (border + nearest-neighbour screen), the same pixels the windowed path draws.
    ember::shell::ShellLayout win_layout;
    uint32_t win_fnv = 0;
    Options win_opt = opt;
    win_opt.console_shell = shell_now;
    if (!opt.dump_window_ppm.empty()) {
        const ember::shell::WindowSize ws = initial_window_size(win_opt, 3);
        win_layout = ember::shell::layout_shell(win_opt.border, ws.w, ws.h, win_opt.fit_scale, win_opt.status, shell_now);
        std::vector<uint32_t> border(size_t(ws.w) * size_t(ws.h), 0u);
        ember::shell::Canvas cv = ember::shell::make_canvas(border.data(), ws.w, ws.h);
        ember::shell::State st;
        st.pressed_bits = tick_buttons;
        if (shell_now == ember::shell::ShellKind::Plus) pointers.stick_axes_out(st.axes);
        ember::shell::draw_border(win_layout, ember::shell::spec::kPaletteDark, st, cv);
        if (win_layout.bar) {
            // Headless without EMBER_POCKET_STATUS_ROOT has no readings (LED, name and stripe only), so a dump never depends on the machine or the hour.
            ember::shell::bar::Readings rd;
            const std::string sroot = status_root_from_env();
            if (!sroot.empty()) {
                StatusSampler sampler(sroot, false);
                rd = sampler.poll(0, 0, true);
            }
            const std::string title = cart_display_title(current);
            ember::shell::bar::render_row(win_layout, ember::shell::spec::kPaletteDark, rd, title.c_str(), cv, opt.calm);
        }
        std::vector<uint32_t> screen(size_t(ember::shell::kSrcW) * ember::shell::kSrcH, 0u);
        if (ec_width() == ember::shell::kSrcW && ec_height() == ember::shell::kSrcH) {
            render_fb_rgba(screen.data(), ember::shell::kSrcW, ember::shell::kSrcH);
        }
        std::vector<uint8_t> rgb(size_t(ws.w) * size_t(ws.h) * 3);
        ember::shell::compose_window(win_layout, border.data(), screen.data(), ws.w, ws.h, rgb.data());
        if (!write_window_ppm(opt.dump_window_ppm, ws.w, ws.h, rgb.data())) {
            std::fprintf(stderr, "error: failed to write PPM '%s'\n", opt.dump_window_ppm.c_str());
            return 1;
        }
        win_fnv = ember::shell::fnv_rgb_bytes(rgb.data(), rgb.size());
    }

    if (!opt.dump_screen_state.empty()) {
        const uint8_t* d = ec_display();
        if (!write_screen_state(opt.dump_screen_state, opt.look, 0, opt.calm, 1.0f, d ? int(d[1]) : 100)) {
            std::fprintf(stderr, "error: failed to write screen state '%s'\n", opt.dump_screen_state.c_str());
            return 1;
        }
    }

    if (audio_dump && !audio_dump->write(opt.dump_audio)) {
        std::fprintf(stderr, "error: failed to write audio dump '%s'\n", opt.dump_audio.c_str());
        return 1;
    }

    const uint8_t* fb = ec_framebuffer();
    const uint32_t fb_hash = fb ? fnv1a_32(fb, size_t(ec_width()) * size_t(ec_height())) : 0u;
    if (!opt.quiet) {
        std::printf("DONE cart=%s ticks=%d launches=%d catalog=%d fb_fnv=%08x\n",
                    current.id.c_str(), completed_ticks, launch_count, ec_catalog_count(), fb_hash);
        if (!opt.dump_window_ppm.empty()) print_window_line(win_opt, win_layout, "cpu", win_fnv);
        if (audio_dump) {
            std::printf("AUDIO_DUMP frames=%zu rate=%d fnv32=0x%08x\n",
                        audio_dump->frames(), audio_dump->rate(), audio_dump->fnv32());
        }
    }
    return 0;
}

// Loading a game takes some 30 MB of small pieces and gives a part of them back on the way. As it comes, glibc hands memory at the top of the heap
// back to the system as soon as 128 KB of it are free and asks for it again in steps of 128 KB, and every page that comes again is cleared and
// mapped by a page fault: 5 to 10 % of a load on the handheld. So: larger steps, and only a large rest is given back. Untouched memory costs nothing.
static void tune_allocator() {
#if defined(__GLIBC__)
    mallopt(M_TOP_PAD, 4 << 20);
    mallopt(M_TRIM_THRESHOLD, 64 << 20);
#endif
}

int pocket_main(int argc, char** argv, const PlatformDefaults& defaults) {
    tune_allocator();
    lt_event("main_start");
    install_signal_handlers();

    Options opt;
    opt.border = defaults.border;
    if (!ember::display::parse_look(defaults.display ? defaults.display : "soft", opt.look)) opt.look = 2;
    bool explicit_scripts_dir = false;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto need = [&](const char* flag) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "error: %s requires an argument\n", flag);
                std::exit(2);
            }
            return argv[++i];
        };

        if (a == "--help" || a == "-h") {
            print_usage(argv[0]);
            return 0;
        } else if (a == "--scripts-dir") {
            opt.scripts_dir = need("--scripts-dir");
            explicit_scripts_dir = true;
        } else if (a == "--saves-dir") {
            opt.saves_dir = need("--saves-dir");
        } else if (a == "--cart") {
            opt.cart_id = need("--cart");
        } else if (a == "--market-url") {
            opt.market_url = need("--market-url");
        } else if (a == "--market-pubkey") {
            opt.market_pubkey = need("--market-pubkey");
        } else if (a == "--headless") {
            opt.headless = true;
        } else if (a == "--ticks") {
            if (!parse_int_arg(need("--ticks"), opt.ticks) || opt.ticks < 0) {
                std::fprintf(stderr, "error: --ticks must be a non-negative integer\n");
                return 2;
            }
            opt.explicit_ticks = true;
        } else if (a == "--seed") {
            if (!parse_int_arg(need("--seed"), opt.seed)) {
                std::fprintf(stderr, "error: --seed must be an integer\n");
                return 2;
            }
            opt.seed_explicit = true;
        } else if (a == "--input") {
            opt.input_spec = need("--input");
        } else if (a == "--dump-ppm") {
            opt.dump_ppm = need("--dump-ppm");
        } else if (a == "--pointer-script") {
            opt.pointer_script = need("--pointer-script");
            std::vector<PointerEvent> check;
            if (!parse_pointer_script(opt.pointer_script, check)) {
                std::fprintf(stderr, "error: invalid --pointer-script specification '%s'\n", opt.pointer_script.c_str());
                return 2;
            }
        } else if (a == "--dump-window-ppm") {
            opt.dump_window_ppm = need("--dump-window-ppm");
        } else if (a == "--border") {
            const std::string v = need("--border");
            if (v == "handheld") opt.border = ember::shell::Border::Handheld;
            else if (v == "full") opt.border = ember::shell::Border::Full;
            else {
                std::fprintf(stderr, "error: --border must be handheld or full\n");
                return 2;
            }
            opt.border_explicit = true;
        } else if (a == "--console") {
            const std::string v = need("--console");
            if (!parse_shell_kind(v, opt.console_shell)) {
                std::fprintf(stderr, "error: --console must be pocket or plus\n");
                return 2;
            }
            opt.console_shell_explicit = true;
        } else if (a == "--volume") {
            int v = 0;
            if (!parse_int_arg(need("--volume"), v) || v < 0 || v > 10) {
                std::fprintf(stderr, "error: --volume must be 0 to 10\n");
                return 2;
            }
            opt.volume = v;
            opt.volume_explicit = true;
        } else if (a == "--show-speed") {
            const std::string v = need("--show-speed");
            if (v == "on") opt.show_speed = true;
            else if (v == "off") opt.show_speed = false;
            else {
                std::fprintf(stderr, "error: --show-speed must be on or off\n");
                return 2;
            }
            opt.speed_explicit = true;
        } else if (a == "--watch") {
            opt.watch_path = need("--watch");
            opt.watch = true;
            opt.cart_id = opt.watch_path;
        } else if (a == "--status") {
            const std::string v = need("--status");
            if (v == "on") opt.status = true;
            else if (v == "off") opt.status = false;
            else {
                std::fprintf(stderr, "error: --status must be on or off\n");
                return 2;
            }
            opt.status_explicit = true;
        } else if (a == "--messages") {
            const std::string v = need("--messages");
            if (v == "on") opt.messages = true;
            else if (v == "off") opt.messages = false;
            else {
                std::fprintf(stderr, "error: --messages must be on or off\n");
                return 2;
            }
            opt.messages_explicit = true;
        } else if (a == "--test-message") {
            opt.test_message_tick = std::atoi(need("--test-message"));
        } else if (a == "--lifecycle-script") {
            opt.lifecycle_script = need("--lifecycle-script");
        } else if (a == "--display") {
            if (!ember::display::parse_look(need("--display"), opt.look)) {
                std::fprintf(stderr, "error: --display must be off, crisp, soft or glow\n");
                return 2;
            }
            opt.look_explicit = true;
        } else if (a == "--calm") {
            opt.calm = true;
            opt.calm_explicit = true;
        } else if (a == "--dump-screen-state") {
            opt.dump_screen_state = need("--dump-screen-state");
        } else if (a == "--dump-audio") {
            opt.dump_audio = need("--dump-audio");
        } else if (a == "--width") {
            if (!parse_int_arg(need("--width"), opt.win_w) || opt.win_w <= 0) {
                std::fprintf(stderr, "error: --width must be positive\n");
                return 2;
            }
            opt.explicit_size = true;
        } else if (a == "--height") {
            if (!parse_int_arg(need("--height"), opt.win_h) || opt.win_h <= 0) {
                std::fprintf(stderr, "error: --height must be positive\n");
                return 2;
            }
            opt.explicit_size = true;
        } else if (a == "--scale") {
            if (!parse_int_arg(need("--scale"), opt.scale) || opt.scale <= 0) {
                std::fprintf(stderr, "error: --scale must be positive\n");
                return 2;
            }
            opt.explicit_size = true;
        } else if (a == "--fullscreen") {
            opt.fullscreen = true;
        } else if (a == "--fit") {
            opt.fit_scale = true;
        } else if (a == "--no-audio") {
            opt.no_audio = true;
        } else if (a == "--interp") {
            opt.interp = true;
        } else if (a == "--jit-retry") {
            opt.jit_retry = true;
        } else if (a == "--display-gate") {
            opt.display_gate = need("--display-gate");
        } else if (a == "--display-gate-ms") {
            opt.display_gate_ms = std::atoi(need("--display-gate-ms"));
        } else if (a == "--jit-level") {
            opt.jit_level = need("--jit-level");
        } else if (a == "--quiet") {
            opt.quiet = true;
        } else {
            std::fprintf(stderr, "error: unknown argument '%s'\n", a.c_str());
            print_usage(argv[0]);
            return 2;
        }
    }

    if (!opt.border_explicit) {
        const char* env_border = std::getenv("EMBER_POCKET_BORDER");
        if (env_border && *env_border) {
            const std::string v = env_border;
            if (v == "handheld") opt.border = ember::shell::Border::Handheld;
            else if (v == "full") opt.border = ember::shell::Border::Full;
            else std::fprintf(stderr, "warning: ignoring EMBER_POCKET_BORDER='%s' (expected handheld or full)\n", env_border);
        }
    }

    if (!opt.console_shell_explicit) {
        const char* env_console = std::getenv("EMBER_POCKET_CONSOLE");
        if (env_console && *env_console) {
            ember::shell::ShellKind env_kind = ember::shell::ShellKind::Pocket;
            if (parse_shell_kind(env_console, env_kind)) {
                opt.console_shell = env_kind;
                opt.console_shell_env = true;
            } else {
                std::fprintf(stderr, "warning: ignoring EMBER_POCKET_CONSOLE='%s' (expected pocket or plus)\n", env_console);
            }
        }
    }

    if (!opt.status_explicit) {
        const char* env_status = std::getenv("EMBER_POCKET_STATUS");
        if (env_status && *env_status) {
            const std::string v = env_status;
            if (v == "on") opt.status = true;
            else if (v == "off") opt.status = false;
            else std::fprintf(stderr, "warning: ignoring EMBER_POCKET_STATUS='%s' (expected on or off)\n", env_status);
        }
    }

    if (!opt.look_explicit) {
        const char* env_look = std::getenv("EMBER_POCKET_DISPLAY");
        if (env_look && *env_look) {
            int l = 0;
            if (ember::display::parse_look(env_look, l)) opt.look = l;
            else std::fprintf(stderr, "warning: ignoring EMBER_POCKET_DISPLAY='%s' (expected off, crisp, soft or glow)\n", env_look);
        }
    }
    if (!opt.calm_explicit) {
        const char* env_calm = std::getenv("EMBER_POCKET_CALM");
        if (env_calm && *env_calm) {
            const std::string v = env_calm;
            if (v == "0") opt.calm = false;
            else if (v == "1") opt.calm = true;
            else std::fprintf(stderr, "warning: ignoring EMBER_POCKET_CALM='%s' (expected 0 or 1)\n", env_calm);
        }
    }

    {
        const Paths paths = posix_default_paths(opt.saves_dir, opt.scripts_dir, opt.cache_dir, defaults.pref_path);
        opt.saves_dir = paths.saves_dir();
        opt.cache_dir = paths.cache_dir();
    }
    if (const char* wm = std::getenv("EMBER_POCKET_WATCH_MS"); wm && *wm) opt.watch_ms = std::clamp(std::atoi(wm), 20, 5000);

    {   // The choices kept by the settings screen (pocket_settings.hpp): the command line wins, then the environment, then the file, then the default.
        const StoredSettings st = load_settings(settings_path(opt.saves_dir));
        auto env = [](const char* name) -> std::optional<std::string> { const char* e = std::getenv(name); if (e && *e) return std::string(e); return std::nullopt; };
        using ember::shell::Border;
        auto border_of = [](const std::string& v) -> std::optional<Border> {
            if (v == "handheld") return Border::Handheld;
            if (v == "full") return Border::Full;
            return std::nullopt;
        };
        std::optional<Border> b_cli, b_env, b_file;
        if (opt.border_explicit) b_cli = opt.border;
        if (const auto e = env("EMBER_POCKET_BORDER")) b_env = border_of(*e);
        if (st.border) b_file = border_of(*st.border);
        opt.border = pick<Border>(b_cli, b_env, b_file, defaults.border);

        std::optional<int> l_cli, l_env, l_file;
        int lv = 0;
        if (opt.look_explicit) l_cli = opt.look;
        if (const auto e = env("EMBER_POCKET_DISPLAY"); e && ember::display::parse_look(*e, lv)) l_env = lv;
        if (st.look && ember::display::parse_look(*st.look, lv)) l_file = lv;
        int look_default = 2;
        ember::display::parse_look(defaults.display ? defaults.display : "soft", look_default);
        opt.look = pick<int>(l_cli, l_env, l_file, look_default);
        opt.look_stored = !l_cli && !l_env && l_file.has_value();

        std::optional<bool> c_cli, c_env;
        if (opt.calm_explicit) c_cli = opt.calm;
        if (const auto e = env("EMBER_POCKET_CALM"); e && (*e == "0" || *e == "1")) c_env = (*e == "1");
        opt.calm = pick<bool>(c_cli, c_env, st.calm, false);
        opt.glow = st.glow.value_or("");

        std::optional<int> v_cli, v_env;
        int vv = 0;
        if (opt.volume_explicit) v_cli = opt.volume;
        if (const auto e = env("EMBER_POCKET_VOLUME"); e && parse_int_arg(e->c_str(), vv) && vv >= 0 && vv <= kVolumeMax) v_env = vv;
        opt.volume = pick<int>(v_cli, v_env, st.volume, kVolumeDefault);

        std::optional<bool> s_cli, s_env;
        if (opt.speed_explicit) s_cli = opt.show_speed;
        if (const auto e = env("EMBER_POCKET_SHOW_SPEED"); e && (*e == "0" || *e == "1")) s_env = (*e == "1");
        opt.show_speed = pick<bool>(s_cli, s_env, st.speed, false);
    }

    // The backend policy (pocket_backend.hpp): the JIT by default; --interp or EMBER_POCKET_INTERP=1 forces the interpreter.
    BackendPolicy& policy = backend_policy();
    policy = BackendPolicy{};
    if (opt.interp) {
        policy.force_interp = true;
        policy.force_reason = "--interp";
    } else if (const char* env_interp = std::getenv("EMBER_POCKET_INTERP")) {
        const std::string v = env_interp;
        if (v == "1") {
            policy.force_interp = true;
            policy.force_reason = "EMBER_POCKET_INTERP=1";
        } else if (!v.empty() && v != "0") {
            std::fprintf(stderr, "warning: ignoring EMBER_POCKET_INTERP='%s' (expected 0 or 1)\n", env_interp);
        }
    }
    policy.jit_retry = opt.jit_retry;
    {   // the code generation level: --jit-level, else EMBER_JIT_LEVEL, else the build's default (codegen.hpp)
        std::string spec = ember::resolve_codegen_spec(opt.jit_level.c_str()), err;
        if (!ember::valid_codegen_spec(spec, &err)) {
            if (!opt.jit_level.empty()) {
                std::fprintf(stderr, "error: --jit-level: %s\n", err.c_str());
                return 2;
            }
            std::fprintf(stderr, "warning: ignoring EMBER_JIT_LEVEL: %s\n", err.c_str());
            spec = "0";
        }
        policy.jit_level_spec = spec;
    }
    jit_guard().init(opt.saves_dir);
    policy.guard = &jit_guard();
    // The images of unchanged carts (cart_store.hpp), beside the saved shader programs. A run without a window (the tests, the tools) compiles every cart unless it asks for them.
    CartStore images;
    {
        const char* e = std::getenv("EMBER_CART_IMAGES");
        const std::string want = e ? e : "";
        const std::string root = !opt.cache_dir.empty() ? opt.cache_dir : (!opt.saves_dir.empty() ? std::filesystem::path(opt.saves_dir).parent_path().string() : std::string());
        if (want != "off" && (!opt.headless || want == "on") && !root.empty() && images.open((std::filesystem::path(root) / "cart_images").string(), device_number(), program_build())) ember::console::set_cart_image_store(&images);
    }
    if (jit_guard().last_run_broke()) images.clear();   // the last run ended in a crash or was cut off, at whatever level: nothing it may have come from is used again
    struct ImagesOff { const CartStore& s; ~ImagesOff() { ember::console::set_cart_image_store(nullptr); if (ember::lt_on()) std::fprintf(stderr, "LTCACHE cart images taken=%d refused=%d made=%d\n", s.stats().taken, s.stats().refused, s.stats().made); } } images_off{images};
    JitGuard::Scope guard_scope(jit_guard());   // every return of pocket_main clears the marker (a cart trap or a compile error is not a crash)

    ec_set_seed(opt.seed);
    g_fresh_seed_each_load = ember::pocket::wants_fresh_seed(
        opt.headless, opt.seed_explicit, opt.explicit_ticks, !opt.input_spec.empty());

    if (explicit_scripts_dir) {
        if (!opt.scripts_dir.empty()) {
            const int rc = ec_set_scripts_dir(opt.scripts_dir.c_str());
            if (rc == 0) {
                std::fprintf(stderr, "error: failed to scan scripts directory '%s'\n",
                             opt.scripts_dir.c_str());
                return 2;
            }
        }
    } else {
        // Auto-detect scripts/ next to the binary or in CWD, but fall back to the embedded catalog
        // if an unrelated scripts/ folder (e.g. a repository's dev scripts/) contains no carts.
        for (const std::string& cand : candidate_default_scripts_dirs(argv[0])) {
            if (ec_set_scripts_dir(cand.c_str()) == 1) {
                CartSource probe;
                if (ec_catalog_count() > 0 ||
                    find_scripts_dir_file(cand, "launcher", probe) ||
                    find_scripts_dir_file(cand, "bootloader", probe)) {
                    opt.scripts_dir = cand;
                    break;
                }
                ec_set_scripts_dir(nullptr);
            }
        }
    }

    if (opt.market_url.empty()) {
        const char* env_url = std::getenv("EMBER_MARKET_URL");
        if (env_url && *env_url) opt.market_url = env_url;
    }

    ember::linux_market::MarketHost market;
    if (!opt.market_url.empty()) {
        if (!market.init(opt.market_url, opt.market_pubkey, opt.scripts_dir, opt.headless, opt.quiet)) {
            return 2;
        }
    }

    lt_event("scripts_and_market_ready");
    policy.scripts_dir = opt.scripts_dir;
    policy.market_install_dir = market.install_dir();
    CartSource initial;
    if (!resolve_cart_request(opt.cart_id, opt.scripts_dir, market.install_dir(), initial, opt.quiet)) {
        std::fprintf(stderr, "error: could not resolve cart '%s'\n",
                     opt.cart_id.empty() ? "launcher" : opt.cart_id.c_str());
        return 2;
    }
    opt.console_shell = active_shell_for_cart(opt, initial);

    lt_event("cart_resolved");
    bool watchdog_armed = false;
    // A windowed start loads the first cart on a thread of its own while the window, the GL context and the display's programs come up: the two
    // do not touch each other (the frontend waits for the load before its first use of the console core). EMBER_LOAD_OVERLAP=0 loads first.
    // The thread's stack gives the load the room the main thread has here (plus a little for the thread's own data): the core decides at
    // load time, from the stack of the thread that loads, whether the cart's machine code fits, and the cart's start-up code runs there.
    // A thread of the default size (2 MiB with glibc when the stack limit is "unlimited", 512 KiB on macOS) put a large game on the
    // interpreter for the whole run. Where the main thread's room is unknown the thread gets 8 MiB. A thread that cannot be made loads
    // on this one, as with EMBER_LOAD_OVERLAP=0.
    struct Preload {
        std::function<void()> body;
        bool started = false;
        bool ok = false;
        bool joined = false;
#if defined(__unix__) || defined(__APPLE__)
        pthread_t th{};
        static void* run(void* self) { static_cast<Preload*>(self)->body(); return nullptr; }
        bool start(size_t stack_bytes) {
            pthread_attr_t at;
            if (pthread_attr_init(&at) != 0) return false;
            started = pthread_attr_setstacksize(&at, stack_bytes) == 0 && pthread_create(&th, &at, &Preload::run, this) == 0;
            pthread_attr_destroy(&at);
            return started;
        }
        void join() { pthread_join(th, nullptr); }
#else
        std::thread th;
        bool start(size_t) { th = std::thread([this]() { body(); }); started = true; return true; }
        void join() { th.join(); }
#endif
        bool wait() { if (!joined) { joined = true; if (started) join(); } return ok; }
        ~Preload() { wait(); }
    } pre;
    const char* ov = std::getenv("EMBER_LOAD_OVERLAP");
    bool overlap = !opt.headless && defaults.run_windowed && !(ov && std::strcmp(ov, "0") == 0);
    if (overlap) {
        pre.body = [&]() {
            install_thread_altstack();
            pre.ok = load_cart_with_watchdog(initial, opt.saves_dir, opt.quiet, watchdog_armed, &market);
            lt_event("cart_loaded");
            remove_thread_altstack();
        };
        // The switches the load reads are read here, before the thread exists (getenv on this thread against a setenv in the window library on
        // the main one): the timing switch, and the code generation level (which is also set by `ec_set_codegen_spec` above when a host chose one).
        (void)lt_on();
        (void)ember::resolve_codegen_spec(nullptr);
        constexpr size_t kKiB = size_t(1) << 10, kMiB = size_t(1) << 20;
        size_t room = ember::safety::stack_headroom_bytes();
        if (room == SIZE_MAX) room = 8 * kMiB;   // unknown
        if (room > 64 * kMiB) room = 64 * kMiB;
        if (room < kMiB) room = kMiB;
        // The thread's own data (its alternate signal stack among it) lies at the top of its stack: 192 KiB more, so the load sees at
        // least the main thread's room. In the narrow band where it sees a little more and says "fits", each call from the main thread
        // checks again and runs on the interpreter (console_runtime.cpp, run_slot).
        room = (room + 192 * kKiB + 64 * kKiB - 1) / (64 * kKiB) * (64 * kKiB);
        if (pre.start(room)) opt.wait_load = [&pre]() { return pre.wait(); };
        else overlap = false;
    }
    if (!overlap && !load_cart_with_watchdog(initial, opt.saves_dir, opt.quiet, watchdog_armed, &market)) {
        return 2;
    }

    if (!overlap) lt_event("cart_loaded");
    if (!opt.headless && !opt.dump_audio.empty()) {
        std::fprintf(stderr, "error: --dump-audio requires --headless\n");
        return 2;
    }
    if (!opt.headless) {
        if (defaults.run_windowed) {
            const int rc = defaults.run_windowed(opt, initial, market, watchdog_armed);
            const bool loaded = pre.wait();
            if (rc == 1 && watchdog_armed) clear_bootloader_watchdog(initial, watchdog_armed);   // SDL/window init failed before any tick ran: do not quarantine launcher.ember as .bad
            if (pre.started && !loaded) return 2;   // a cart that does not load is 2 whatever became of the window (a window that could not be made says 1)
            return rc;
        }
        clear_bootloader_watchdog(initial, watchdog_armed);
        std::fprintf(stderr,
            "error: ember_pocket_native was built without SDL2; pass --headless or rebuild with SDL2\n");
        return 2;
    }

    return run_headless(opt, initial, market, watchdog_armed);
}
}  // namespace ember::pocket
