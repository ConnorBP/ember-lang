// console/linux/main.cpp - Native Linux/POSIX Ember Pocket runtime over console/core.
//
// Supports:
//   - SDL2 frontend (#ifdef EMBER_LINUX_SDL2) for Linux handhelds (RK3326 R36S 640x480 4:3,
//     ANS13 720x720 1:1) and desktop Linux: crisp nearest-neighbor integer/letterbox scaling,
//     polyphonic chiptune audio queue, GameController/Joystick + keyboard input, and
//     Select+Start bootloader return / quit chord.
//   - Headless mode (--headless --ticks N) with zero SDL2 dependency for CI and scripted tests.
//   - Real scripts/ directory discovery (ec_set_scripts_dir), Ember bootloader default boot,
//     seamless cart launch handoff (ec_take_pending_launch), and disk-backed saves matching
//     the web ember-pocket-saves v1 JSON format.

#include "ember_console.hpp"
#include "console_catalog.hpp"
#include "lit.hpp"
#include "market_client.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#ifdef EMBER_LINUX_SDL2
#include <SDL.h>
#endif

namespace fs = std::filesystem;

namespace {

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
constexpr size_t kMaxSaveFileBytes = 65536;

volatile std::sig_atomic_t g_quit_requested = 0;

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
#else
    std::signal(SIGINT, handle_termination_signal);
    std::signal(SIGTERM, handle_termination_signal);
#endif
}

struct Options {
    std::string scripts_dir;
    std::string saves_dir;
    std::string cart_id;
    std::string input_spec;
    std::string dump_ppm;
    std::string market_url;
    std::string market_pubkey;
    bool headless = false;
    bool explicit_ticks = false;
    bool quiet = false;
    bool fullscreen = false;
    bool no_audio = false;
    bool fit_scale = false;     // false = prefer integer scale when >= 75% fill; true = aspect-fit
    int ticks = 120;
    int seed = int(ember::console::kDefaultSeed);
    int win_w = 640;
    int win_h = 480;
    int scale = 0;              // if > 0, overrides win_w/win_h to 160*scale x 144*scale
};

void print_usage(const char* argv0) {
    std::fprintf(stderr,
        "Ember Pocket Native Runtime\n"
        "Usage: %s [options]\n"
        "  --scripts-dir DIR    Directory of .ember carts and .bmp icons (default: ./scripts)\n"
        "  --saves-dir DIR      Directory for per-cart .sav files (default: ~/.local/share/ember-pocket/saves)\n"
        "  --cart ID|FILE       Boot a specific cart id or .ember file (default: launcher)\n"
        "  --market-url URL     Cart Market API base URL (https://... or loopback http://...)\n"
        "  --market-pubkey HEX  Optional 64-hex dev Ed25519 pubkey for market signature trust\n"
        "  --headless           Run without SDL2 display/audio\n"
        "  --ticks N            Number of 60Hz ticks to run (default: 120 in --headless; unlimited in SDL2)\n"
        "  --seed N             Deterministic RNG seed\n"
        "  --input SPEC         Scripted input schedule: \"t:mask,t:mask,...\"\n"
        "  --dump-ppm PATH      Write final framebuffer as a P6 PPM image\n"
        "  --width W            Window width in pixels (default: 640)\n"
        "  --height H           Window height in pixels (default: 480)\n"
        "  --scale N            Integer window scale multiplier (e.g. 3 or 4)\n"
        "  --fullscreen         Start in fullscreen desktop mode\n"
        "  --fit                Use full aspect-preserving letterbox scaling instead of integer scaling\n"
        "  --no-audio           Disable audio output\n"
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

bool parse_input_spec(const std::string& spec, std::map<int, int>& out) {
    out.clear();
    if (spec.empty() || spec == "none") return true;
    size_t i = 0;
    while (i < spec.size()) {
        size_t comma = spec.find(',', i);
        if (comma == std::string::npos) comma = spec.size();
        std::string item = spec.substr(i, comma - i);
        size_t colon = item.find(':');
        if (colon == std::string::npos) return false;
        int tick = 0, mask = 0;
        if (!parse_int_arg(item.substr(0, colon).c_str(), tick) ||
            !parse_int_arg(item.substr(colon + 1).c_str(), mask) ||
            tick < 0) {
            return false;
        }
        out[tick] = mask;
        i = comma + 1;
    }
    return true;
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

bool is_valid_cart_id(const std::string& id) {
    if (id.empty() || id.size() > 32) return false;
    unsigned char c0 = static_cast<unsigned char>(id[0]);
    if (!(c0 >= 'a' && c0 <= 'z')) return false;
    for (size_t i = 1; i < id.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(id[i]);
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    return true;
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
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg && *xdg) {
        return (fs::path(xdg) / "ember-pocket" / "saves").string();
    }
    const char* home = std::getenv("HOME");
    if (home && *home) {
        return (fs::path(home) / ".local" / "share" / "ember-pocket" / "saves").string();
    }
    return "./saves";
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

// Locate the start of the "slots" array for `cart_id` inside an ember-pocket-saves v1 JSON document.
// Supports both single-cart .sav files and multi-cart exports copied directly from the Web PWA.
size_t find_cart_slots_array(const std::string& text, const std::string& cart_id) {
    const std::string id_needle = "\"" + cart_id + "\"";
    size_t search_from = 0;
    bool saw_any_id = false;
    while (true) {
        size_t id_key = text.find("\"id\"", search_from);
        if (id_key == std::string::npos) break;
        saw_any_id = true;
        size_t colon = text.find(':', id_key + 4);
        if (colon == std::string::npos) break;
        size_t obj_end = text.find('}', colon);
        size_t val_pos = colon + 1;
        while (val_pos < text.size() && (text[val_pos] == ' ' || text[val_pos] == '\t' ||
                                         text[val_pos] == '\n' || text[val_pos] == '\r')) {
            ++val_pos;
        }
        if (val_pos + id_needle.size() <= text.size() &&
            text.compare(val_pos, id_needle.size(), id_needle) == 0) {
            size_t slots_pos = text.find("\"slots\"", val_pos + id_needle.size());
            if (slots_pos != std::string::npos && (obj_end == std::string::npos || slots_pos < obj_end)) {
                size_t bracket = text.find('[', slots_pos + 7);
                if (bracket != std::string::npos && (obj_end == std::string::npos || bracket < obj_end)) {
                    return bracket + 1;
                }
            }
            return std::string::npos;
        }
        search_from = (obj_end != std::string::npos) ? (obj_end + 1) : (colon + 1);
    }
    if (saw_any_id) return std::string::npos;
    size_t pos = text.find("\"slots\"");
    if (pos == std::string::npos) return std::string::npos;
    pos = text.find('[', pos + 7);
    return (pos == std::string::npos) ? std::string::npos : (pos + 1);
}

// ---- Disk-backed saves matching web/console/saves.js ("ember-pocket-saves" v1 JSON) ----
bool load_cart_saves(const std::string& saves_dir, const std::string& cart_id) {
    int32_t* slots = ec_saves();
    const int nslots = ec_save_count();
    if (!slots || nslots <= 0) return false;
    for (int i = 0; i < nslots; ++i) slots[i] = 0;

    if (saves_dir.empty() || !is_valid_cart_id(cart_id)) return false;
    fs::path path = fs::path(saves_dir) / (cart_id + ".sav");
    std::string text;
    if (!read_file_bytes(path, text, kMaxSaveFileBytes)) return false;

    // Minimal strict parser for the "slots": [ ... ] integer array inside ember-pocket-saves JSON.
    if (text.find("\"ember-pocket-saves\"") == std::string::npos) return false;
    size_t pos = find_cart_slots_array(text, cart_id);
    if (pos == std::string::npos) return false;

    int idx = 0;
    while (pos < text.size() && idx < nslots) {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' ||
                                     text[pos] == '\n' || text[pos] == '\r' || text[pos] == ',')) {
            ++pos;
        }
        if (pos >= text.size() || text[pos] == ']') break;
        const char* start = text.c_str() + pos;
        char* end = nullptr;
        errno = 0;
        long long val = std::strtoll(start, &end, 10);
        if (!end || end == start) break;
        if (val < -2147483648LL) val = -2147483648LL;
        if (val > 2147483647LL) val = 2147483647LL;
        slots[idx++] = int32_t(val);
        pos = size_t(end - text.c_str());
    }
    (void)ec_saves_dirty();  // clear dirty flag after loading from disk
    return true;
}

bool save_cart_saves(const std::string& saves_dir, const std::string& cart_id) {
    if (saves_dir.empty() || !is_valid_cart_id(cart_id)) return false;
    const int32_t* slots = ec_saves();
    const int nslots = ec_save_count();
    if (!slots || nslots <= 0) return false;

    int last_nonzero = -1;
    for (int i = nslots - 1; i >= 0; --i) {
        if (slots[i] != 0) {
            last_nonzero = i;
            break;
        }
    }

    std::error_code ec;
    fs::create_directories(saves_dir, ec);
    if (ec) return false;

    fs::path final_path = fs::path(saves_dir) / (cart_id + ".sav");
    fs::path tmp_path = fs::path(saves_dir) / (cart_id + ".sav.tmp");

    std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
    if (!out) return false;

    out << "{\n"
        << "  \"format\": \"ember-pocket-saves\",\n"
        << "  \"version\": 1,\n"
        << "  \"saved\": \"\",\n"
        << "  \"carts\": [\n"
        << "    { \"id\": \"" << cart_id << "\", \"title\": \"" << cart_id << "\", \"slots\": [";
    for (int i = 0; i <= last_nonzero; ++i) {
        if (i > 0) out << ", ";
        out << slots[i];
    }
    out << "] }\n"
        << "  ]\n"
        << "}\n";
    out.flush();
    bool ok = !out.fail();
    out.close();
    if (!ok) {
        fs::remove(tmp_path, ec);
        return false;
    }
    fs::rename(tmp_path, final_path, ec);
    if (ec) {
        fs::remove(tmp_path, ec);
        return false;
    }
    return true;
}

// ---- Cart lookup & loading ----
struct CartSource {
    std::string id;
    std::string src;
    bool is_bootloader = false;
    bool from_disk_override = false;
    std::string override_dir;
    std::string override_path;
};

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
            out.id = cn;
            out.src.assign(sp, size_t(sl));
            out.is_bootloader = (cn == "launcher" || cn == "bootloader");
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
    };
    for (const fs::path& p : candidates) {
        std::error_code cand_ec;
        if (!fs::exists(p, cand_ec) || cand_ec) continue;
        const fs::path canon = fs::canonical(p, cand_ec);
        if (cand_ec || !path_strictly_within(root, canon)) continue;  // reject symlink escape
        if (fs::is_regular_file(canon, cand_ec) && !cand_ec) {
            std::string data;
            if (read_file_bytes(canon, data, size_t(ember::console::kMaxSourceBytes))) {
                out.id = sanitize_cart_id(name);
                out.src = std::move(data);
                out.is_bootloader = (name == "launcher" || name == "bootloader");
                out.from_disk_override = out.is_bootloader;
                out.override_dir = root.string();
                out.override_path = canon.string();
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

    // Direct .ember file path on disk.
    std::error_code ec;
    fs::path p(req);
    if (fs::is_regular_file(p, ec) && !ec) {
        std::string data;
        if (read_file_bytes(p, data, size_t(ember::console::kMaxSourceBytes))) {
            out.id = sanitize_cart_id(p.stem().string());
            out.src = std::move(data);
            out.is_bootloader = (out.id == "launcher" || out.id == "bootloader");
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

bool load_cart_into_core(const CartSource& cart, const std::string& saves_dir, bool quiet) {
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
    ec_set_bootloader_mode(cart.is_bootloader ? 1 : 0);
    if (cart.is_bootloader) {
        const auto hm = ember::console::parse_cart_header_meta(cart.src.data(), cart.src.size());
        if (hm.version_code > 0) ec_set_bootloader_version_code(hm.version_code);
    }
    load_cart_saves(saves_dir, cart.id);
    const int rc = ec_load(len, 1);  // FORCE_COLD
    if (rc != 0) {
        std::fprintf(stderr, "error: failed to load cart '%s' (rc=%d):\n%.*s\n",
                     cart.id.c_str(), rc, ec_diag_len(), ec_diag_ptr());
        return false;
    }
    if (!quiet) {
        std::printf("BOOT %s (%d bytes, catalog=%d)\n",
                    cart.id.c_str(), len, ec_catalog_count());
    }
    return true;
}

bool load_cart_with_watchdog(CartSource& cart, const std::string& saves_dir, bool quiet, bool& watchdog_armed) {
    watchdog_armed = false;
    if (cart.is_bootloader && cart.from_disk_override && !cart.override_dir.empty()) {
        const fs::path wd = bootloader_watchdog_path(cart.override_dir);
        std::ofstream wf(wd, std::ios::binary | std::ios::trunc);
        if (wf) wf << "booting\n";
        watchdog_armed = true;
        if (load_cart_into_core(cart, saves_dir, quiet)) {
            return true;
        }
        quarantine_bootloader_override(cart.override_dir, cart.override_path, quiet);
        watchdog_armed = false;
        CartSource fallback;
        if (!find_embedded_cart("launcher", fallback) && !find_embedded_cart("bootloader", fallback)) {
            return false;
        }
        cart = std::move(fallback);
        return load_cart_into_core(cart, saves_dir, quiet);
    }
    return load_cart_into_core(cart, saves_dir, quiet);
}

void clear_bootloader_watchdog(const CartSource& cart, bool& watchdog_armed) {
    if (!watchdog_armed) return;
    watchdog_armed = false;
    if (!cart.override_dir.empty()) {
        std::error_code ec;
        fs::remove(bootloader_watchdog_path(cart.override_dir), ec);
    }
}

void flush_console_log(bool quiet) {
    const int n = ec_log_len();
    const char* ptr = ec_log_ptr();
    if (ptr && n > 0 && !quiet) {
        std::fwrite(ptr, 1, size_t(n), stdout);
        if (ptr[n - 1] != '\n') std::fputc('\n', stdout);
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

#ifdef EMBER_LINUX_SDL2
// ---- Viewport scaling (R36S 640x480 4:3 -> 3x 480x432; ANS13 720x720 1:1 -> 4x 640x576) ----
struct ViewportRect {
    int x = 0, y = 0, w = 0, h = 0;
};

ViewportRect compute_viewport(int win_w, int win_h, int src_w, int src_h, bool fit_scale) {
    if (win_w <= 0 || win_h <= 0 || src_w <= 0 || src_h <= 0) return {0, 0, src_w, src_h};
    if (!fit_scale) {
        int scale = std::min(win_w / src_w, win_h / src_h);
        if (scale >= 1) {
            int dst_w = src_w * scale;
            int dst_h = src_h * scale;
            // Use exact integer scale when it fills at least 75% of the limiting dimension
            // (hits 3x = 480x432 on 640x480 R36S and 4x = 640x576 on 720x720 ANS13).
            bool good_fill = (dst_w * 4 >= win_w * 3) || (dst_h * 4 >= win_h * 3);
            if (good_fill) {
                return {(win_w - dst_w) / 2, (win_h - dst_h) / 2, dst_w, dst_h};
            }
        }
    }
    // Aspect-preserving letterbox/pillarbox scaling.
    double sx = double(win_w) / double(src_w);
    double sy = double(win_h) / double(src_h);
    double s = std::min(sx, sy);
    int dst_w = std::max(1, int(std::lround(double(src_w) * s)));
    int dst_h = std::max(1, int(std::lround(double(src_h) * s)));
    return {(win_w - dst_w) / 2, (win_h - dst_h) / 2, dst_w, dst_h};
}

// ---- Polyphonic chiptune audio synth (8 voices, matches web/console/audio.js) ----
struct Voice {
    bool active = false;
    bool is_music = false;
    int wave = 0;           // 0=square, 1=pulse(25%), 2=triangle, 3=saw, 4=noise
    double f0 = 440.0;
    double f1 = 440.0;
    double phase = 0.0;
    double elapsed = 0.0;
    double duration = 0.1;
    double peak = 0.15;
    uint32_t lfsr = 0xACE1u;
    uint64_t born = 0;
};

struct AudioSynth {
    static constexpr int kSampleRate = 44100;
    static constexpr int kMaxVoices = 8;

    std::mutex mtx;
    Voice voices[kMaxVoices];
    uint64_t seq = 0;
    SDL_AudioDeviceID dev = 0;
    std::atomic<bool> muted{false};

    bool init() {
        SDL_AudioSpec want{};
        want.freq = kSampleRate;
        want.format = AUDIO_F32SYS;
        want.channels = 1;
        want.samples = 512;
        want.callback = &AudioSynth::sdl_callback;
        want.userdata = this;
        dev = SDL_OpenAudioDevice(nullptr, 0, &want, nullptr, 0);
        if (dev == 0) return false;
        SDL_PauseAudioDevice(dev, 0);
        return true;
    }

    void shutdown() {
        if (dev != 0) {
            SDL_CloseAudioDevice(dev);
            dev = 0;
        }
    }

    void clear_voices() {
        std::lock_guard<std::mutex> lock(mtx);
        for (int i = 0; i < kMaxVoices; ++i) voices[i].active = false;
    }

    void queue_events(const int32_t* aq, int count, int music_from) {
        if (!aq || count <= 0 || dev == 0 || muted.load(std::memory_order_relaxed)) return;
        std::lock_guard<std::mutex> lock(mtx);
        for (int i = 0; i < count; ++i) {
            const int32_t* e = aq + i * ember::console::kAudioFields;
            const int wave = e[0];
            const double f0 = double(std::clamp(int(e[1]), 20, 20000));
            const double f1 = double(std::clamp(int(e[2]), 20, 20000));
            const double dur = double(std::clamp(int(e[3]), 1, 2000)) / 1000.0;
            const int vol = std::clamp(int(e[4]), 0, 15);
            const bool is_music = (i >= music_from);
            if (vol <= 0) continue;

            // Find free slot; otherwise steal oldest music voice, else oldest voice.
            int slot = -1;
            for (int v = 0; v < kMaxVoices; ++v) {
                if (!voices[v].active) { slot = v; break; }
            }
            if (slot < 0) {
                int oldest_music = -1, oldest_any = 0;
                for (int v = 0; v < kMaxVoices; ++v) {
                    if (voices[v].born < voices[oldest_any].born) oldest_any = v;
                    if (voices[v].is_music) {
                        if (oldest_music < 0 || voices[v].born < voices[oldest_music].born) {
                            oldest_music = v;
                        }
                    }
                }
                slot = (oldest_music >= 0) ? oldest_music : oldest_any;
            }

            Voice& dst = voices[slot];
            dst.active = true;
            dst.is_music = is_music;
            dst.wave = wave;
            dst.f0 = f0;
            dst.f1 = f1;
            dst.phase = 0.0;
            dst.elapsed = 0.0;
            dst.duration = dur;
            dst.peak = (double(vol) / 15.0) * 0.18;
            dst.lfsr = 0xACE1u ^ uint32_t(++seq * 2654435761u);
            if (dst.lfsr == 0) dst.lfsr = 0xACE1u;
            dst.born = seq;
        }
    }

    static void sdl_callback(void* userdata, Uint8* stream, int len) {
        if (!userdata || !stream || len <= 0) return;
        auto* self = static_cast<AudioSynth*>(userdata);
        auto* out = reinterpret_cast<float*>(stream);
        const int nsamples = len / int(sizeof(float));
        std::memset(out, 0, size_t(len));
        if (self->muted.load(std::memory_order_relaxed)) return;

        std::lock_guard<std::mutex> lock(self->mtx);
        const double dt = 1.0 / double(kSampleRate);
        for (int i = 0; i < nsamples; ++i) {
            double mix = 0.0;
            for (int v = 0; v < kMaxVoices; ++v) {
                Voice& vc = self->voices[v];
                if (!vc.active) continue;
                if (vc.elapsed >= vc.duration) {
                    vc.active = false;
                    continue;
                }
                const double u = vc.elapsed / vc.duration;
                const double freq = (vc.f0 == vc.f1)
                    ? vc.f0
                    : vc.f0 * std::pow(vc.f1 / vc.f0, u);
                vc.phase += freq * dt;
                if (vc.phase >= 1.0) vc.phase -= std::floor(vc.phase);

                double sample = 0.0;
                switch (vc.wave) {
                    case 1:  // 25% pulse
                        sample = (vc.phase < 0.25) ? 1.0 : -1.0;
                        break;
                    case 2:  // triangle
                        sample = 1.0 - 4.0 * std::fabs(vc.phase - 0.5);
                        break;
                    case 3:  // sawtooth
                        sample = 2.0 * vc.phase - 1.0;
                        break;
                    case 4:  // white noise (LFSR stepped with freq)
                        if (vc.phase < freq * dt * 2.0) {
                            uint32_t bit = ((vc.lfsr >> 0) ^ (vc.lfsr >> 2) ^
                                            (vc.lfsr >> 3) ^ (vc.lfsr >> 5)) & 1u;
                            vc.lfsr = (vc.lfsr >> 1) | (bit << 15);
                        }
                        sample = (vc.lfsr & 1u) ? 0.8 : -0.8;
                        break;
                    default: // 0: 50% square
                        sample = (vc.phase < 0.5) ? 1.0 : -1.0;
                        break;
                }

                // Envelope: 3ms attack, sustain to 70%, release to 100%.
                double env = 1.0;
                if (vc.elapsed < 0.003) {
                    env = vc.elapsed / 0.003;
                } else if (u > 0.7) {
                    env = (1.0 - u) / 0.3;
                }
                mix += sample * vc.peak * env;
                vc.elapsed += dt;
            }
            // Soft clip.
            if (mix > 0.95) mix = 0.95;
            if (mix < -0.95) mix = -0.95;
            out[i] = float(mix);
        }
    }
};

struct InputState {
    SDL_GameController* controller = nullptr;
    SDL_Joystick* joystick = nullptr;
    int key_bits = 0;

    void open_first_pad() {
        close_pad();
        const int n = SDL_NumJoysticks();
        for (int i = 0; i < n; ++i) {
            if (SDL_IsGameController(i)) {
                controller = SDL_GameControllerOpen(i);
                if (controller) return;
            }
        }
        if (n > 0) joystick = SDL_JoystickOpen(0);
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

    void handle_key(SDL_Scancode sc, bool down) {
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
            default: break;
        }
        if (bit) {
            if (down) key_bits |= bit;
            else key_bits &= ~bit;
        }
    }

    int poll_buttons() const {
        int bits = key_bits;
        constexpr int16_t kDeadzone = 12000;
        if (controller) {
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_LEFT))  bits |= kBtnLeft;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) bits |= kBtnRight;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_UP))    bits |= kBtnUp;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_DPAD_DOWN))  bits |= kBtnDown;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_A))          bits |= kBtnA;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_B))          bits |= kBtnB;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_START))      bits |= kBtnStart;
            if (SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_BACK))       bits |= kBtnSelect;

            int16_t lx = SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_LEFTX);
            int16_t ly = SDL_GameControllerGetAxis(controller, SDL_CONTROLLER_AXIS_LEFTY);
            if (lx < -kDeadzone) bits |= kBtnLeft;
            if (lx >  kDeadzone) bits |= kBtnRight;
            if (ly < -kDeadzone) bits |= kBtnUp;
            if (ly >  kDeadzone) bits |= kBtnDown;
        } else if (joystick) {
            Uint8 hat = SDL_JoystickGetHat(joystick, 0);
            if (hat & SDL_HAT_LEFT)  bits |= kBtnLeft;
            if (hat & SDL_HAT_RIGHT) bits |= kBtnRight;
            if (hat & SDL_HAT_UP)    bits |= kBtnUp;
            if (hat & SDL_HAT_DOWN)  bits |= kBtnDown;
            if (SDL_JoystickGetButton(joystick, 0)) bits |= kBtnA;
            if (SDL_JoystickGetButton(joystick, 1)) bits |= kBtnB;
            if (SDL_JoystickGetButton(joystick, 7)) bits |= kBtnStart;
            if (SDL_JoystickGetButton(joystick, 6)) bits |= kBtnSelect;
            int16_t ax = SDL_JoystickGetAxis(joystick, 0);
            int16_t ay = SDL_JoystickGetAxis(joystick, 1);
            if (ax < -kDeadzone) bits |= kBtnLeft;
            if (ax >  kDeadzone) bits |= kBtnRight;
            if (ay < -kDeadzone) bits |= kBtnUp;
            if (ay >  kDeadzone) bits |= kBtnDown;
        }
        return bits;
    }
    bool poll_guide() const {
        if (controller && SDL_GameControllerGetButton(controller, SDL_CONTROLLER_BUTTON_GUIDE)) {
            return true;
        }
        return false;
    }
};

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
        // SDL_PIXELFORMAT_ABGR8888 stores bytes as R, G, B, A in memory on little-endian.
        dst_rgba[i] = uint32_t(rgb[0]) |
                      (uint32_t(rgb[1]) << 8) |
                      (uint32_t(rgb[2]) << 16) |
                      (0xFFu << 24);
    }
}

int run_sdl(const Options& opt, CartSource& current, ember::linux_market::MarketHost& market, bool& watchdog_armed) {
    std::map<int, int> script;
    if (!parse_input_spec(opt.input_spec, script)) {
        std::fprintf(stderr, "error: invalid --input specification '%s'\n", opt.input_spec.c_str());
        return 2;
    }

    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    Uint32 init_flags = SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK;
    if (!opt.no_audio) init_flags |= SDL_INIT_AUDIO;
    if (SDL_Init(init_flags) != 0) {
        std::fprintf(stderr, "error: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    install_signal_handlers();

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");

    const int init_w = (opt.scale > 0) ? (ec_width() * opt.scale) : opt.win_w;
    const int init_h = (opt.scale > 0) ? (ec_height() * opt.scale) : opt.win_h;
    Uint32 win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
    if (opt.fullscreen) win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

    SDL_Window* win = SDL_CreateWindow("Ember Pocket",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, init_w, init_h, win_flags);
    if (!win) {
        std::fprintf(stderr, "error: SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    if (opt.fullscreen) SDL_ShowCursor(SDL_DISABLE);

    SDL_Renderer* ren = SDL_CreateRenderer(win, -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) {
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!ren) {
        std::fprintf(stderr, "error: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    const int fb_w = ec_width();
    const int fb_h = ec_height();
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888,
        SDL_TEXTUREACCESS_STREAMING, fb_w, fb_h);
    if (!tex) {
        std::fprintf(stderr, "error: SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }

    AudioSynth synth;
    if (!opt.no_audio && !synth.init() && !opt.quiet) {
        std::fprintf(stderr, "warning: SDL audio unavailable (%s); continuing muted\n",
                     SDL_GetError());
    }

    InputState input;
    input.open_first_pad();

    std::vector<uint32_t> rgba(size_t(fb_w) * size_t(fb_h));
    bool running = true;
    int chord_ticks = 0;
    bool wait_chord_release = false;
    int total_ticks = 0;
    int launch_count = 0;
    int scripted_buttons = 0;
    int exit_code = 0;

    const double tick_sec = 1.0 / double(kTargetFps);
    const uint64_t raw_freq = SDL_GetPerformanceFrequency();
    const double freq = (raw_freq > 0) ? double(raw_freq) : 1000000.0;
    uint64_t prev_counter = SDL_GetPerformanceCounter();
    double accum = 0.0;

    while (running && !g_quit_requested) {
        if (opt.explicit_ticks && total_ticks >= opt.ticks) break;

        bool request_menu_return = false;
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
                case SDL_QUIT:
                    running = false;
                    break;
                case SDL_WINDOWEVENT:
                    if (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                        input.key_bits = 0;
                    }
                    break;
                case SDL_KEYDOWN:
                    if (!ev.key.repeat) {
                        if (ev.key.keysym.scancode == SDL_SCANCODE_ESCAPE) {
                            running = false;
                        } else if (ev.key.keysym.scancode == SDL_SCANCODE_F1) {
                            request_menu_return = true;
                        } else if (ev.key.keysym.scancode == SDL_SCANCODE_F11) {
                            Uint32 f = SDL_GetWindowFlags(win);
                            const bool now_fs = (f & SDL_WINDOW_FULLSCREEN_DESKTOP) == 0;
                            SDL_SetWindowFullscreen(win, now_fs ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
                            SDL_ShowCursor(now_fs ? SDL_DISABLE : SDL_ENABLE);
                        } else if (ev.key.keysym.scancode == SDL_SCANCODE_M) {
                            synth.muted.store(!synth.muted.load(std::memory_order_relaxed),
                                              std::memory_order_relaxed);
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
                case SDL_CONTROLLERDEVICEREMOVED:
                case SDL_JOYDEVICEREMOVED:
                    input.open_first_pad();
                    break;
                default:
                    break;
            }
        }

        const uint64_t now = SDL_GetPerformanceCounter();
        double dt = double(now - prev_counter) / freq;
        prev_counter = now;
        if (dt > 0.1) dt = 0.1;
        accum += dt;

        int steps = 0;
        while (accum >= tick_sec && steps < 4 && running && !g_quit_requested) {
            if (opt.explicit_ticks && total_ticks >= opt.ticks) {
                running = false;
                break;
            }
            accum -= tick_sec;
            ++steps;

            auto sit = script.find(total_ticks);
            if (sit != script.end()) scripted_buttons = sit->second;

            const int buttons = input.poll_buttons() | scripted_buttons;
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
                chord_ticks = 0;
            }

            if (request_menu_return) {
                request_menu_return = false;
                chord_ticks = 0;
                wait_chord_release = true;
                if (ec_saves_dirty()) save_cart_saves(opt.saves_dir, current.id);
                if (current.is_bootloader) {
                    running = false;
                    break;
                }
                CartSource boot;
                if (resolve_bootloader_cart(opt.scripts_dir, market.install_dir(), boot, opt.quiet) && boot.is_bootloader) {
                    synth.clear_voices();
                    if (load_cart_with_watchdog(boot, opt.saves_dir, opt.quiet, watchdog_armed)) {
                        current = std::move(boot);
                    }
                } else {
                    running = false;
                }
                ++total_ticks;
                break;
            }

            // Mask the reserved Select+Start chord (and any held chord buttons right after a
            // bootloader return) so holding Select+Start never triggers START/launch in the menu.
            const int cart_buttons = (wait_chord_release || chord_held)
                ? (buttons & ~kBtnMenuChord)
                : buttons;

            const int trc = ec_tick(cart_buttons);
            flush_console_log(opt.quiet);
            if (!opt.no_audio) {
                synth.queue_events(ec_audio_ptr(), ec_audio_count(), ec_audio_music());
            }
            if (ec_saves_dirty()) {
                save_cart_saves(opt.saves_dir, current.id);
            }
            if (trc != 0) {
                if (watchdog_armed && current.is_bootloader && current.from_disk_override) {
                    quarantine_bootloader_override(current.override_dir, current.override_path, opt.quiet);
                    watchdog_armed = false;
                    CartSource fallback;
                    if (find_embedded_cart("launcher", fallback) || find_embedded_cart("bootloader", fallback)) {
                        synth.clear_voices();
                        if (load_cart_into_core(fallback, opt.saves_dir, opt.quiet)) {
                            current = std::move(fallback);
                            ++total_ticks;
                            continue;
                        }
                    }
                }
                std::fprintf(stderr, "trap in cart '%s': %.*s\n",
                             current.id.c_str(), ec_diag_len(), ec_diag_ptr());
                if (opt.explicit_ticks) {
                    exit_code = 70;
                    running = false;
                    break;
                }
            } else if (watchdog_armed) {
                clear_bootloader_watchdog(current, watchdog_armed);
            }

            market.poll();
            if (market.take_bootloader_reload()) {
                CartSource next_boot;
                if (resolve_bootloader_cart(opt.scripts_dir, market.install_dir(), next_boot, opt.quiet)) {
                    synth.clear_voices();
                    if (load_cart_with_watchdog(next_boot, opt.saves_dir, opt.quiet, watchdog_armed)) {
                        current = std::move(next_boot);
                    }
                }
            }

            if (ec_has_pending_launch()) {
                char name_buf[128] = {};
                const int idx = ec_take_pending_launch(name_buf, int(sizeof(name_buf)));
                if (idx >= 0) {
                    if (ec_saves_dirty()) save_cart_saves(opt.saves_dir, current.id);
                    CartSource next;
                    if (find_scripts_dir_file(opt.scripts_dir, name_buf, next) ||
                        find_catalog_cart_by_index(idx, next) ||
                        resolve_cart_request(name_buf, opt.scripts_dir, market.install_dir(), next, opt.quiet)) {
                        ++launch_count;
                        if (!opt.quiet) {
                            std::printf("LAUNCH t=%d target=%s idx=%d\n", total_ticks, next.id.c_str(), idx);
                        }
                        synth.clear_voices();
                        if (load_cart_with_watchdog(next, opt.saves_dir, opt.quiet, watchdog_armed)) {
                            current = std::move(next);
                        }
                    }
                }
            }
            ++total_ticks;
        }

        render_fb_rgba(rgba.data(), fb_w, fb_h);
        SDL_UpdateTexture(tex, nullptr, rgba.data(), fb_w * int(sizeof(uint32_t)));

        int out_w = init_w, out_h = init_h;
        SDL_GetRendererOutputSize(ren, &out_w, &out_h);
        ViewportRect vp = compute_viewport(out_w, out_h, fb_w, fb_h, opt.fit_scale);
        SDL_Rect dst{vp.x, vp.y, vp.w, vp.h};

        SDL_SetRenderDrawColor(ren, 11, 14, 20, 255);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, nullptr, &dst);
        SDL_RenderPresent(ren);

        if (steps == 0) SDL_Delay(1);
    }

    if (ec_saves_dirty()) save_cart_saves(opt.saves_dir, current.id);
    if (!opt.dump_ppm.empty() && !write_lit_ppm_3x(opt.dump_ppm)) {
        std::fprintf(stderr, "error: failed to write PPM '%s'\n", opt.dump_ppm.c_str());
        exit_code = 1;
    }

    if (opt.explicit_ticks && !opt.quiet) {
        const uint8_t* fb = ec_framebuffer();
        const uint32_t fb_hash = fb ? fnv1a_32(fb, size_t(fb_w) * size_t(fb_h)) : 0u;
        std::printf("DONE cart=%s ticks=%d launches=%d catalog=%d fb_fnv=%08x\n",
                    current.id.c_str(), total_ticks, launch_count, ec_catalog_count(), fb_hash);
    }

    input.close_pad();
    synth.shutdown();
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return exit_code;
}
#endif  // EMBER_LINUX_SDL2

int run_headless(const Options& opt, CartSource& current, ember::linux_market::MarketHost& market, bool& watchdog_armed) {
    std::map<int, int> script;
    if (!parse_input_spec(opt.input_spec, script)) {
        std::fprintf(stderr, "error: invalid --input specification '%s'\n", opt.input_spec.c_str());
        return 2;
    }

    int held_buttons = 0;
    int launch_count = 0;
    int completed_ticks = 0;

    for (int t = 0; t < opt.ticks && !g_quit_requested; ++t) {
        auto it = script.find(t);
        if (it != script.end()) held_buttons = it->second;

        const int trc = ec_tick(held_buttons);
        flush_console_log(opt.quiet);
        if (ec_saves_dirty()) {
            save_cart_saves(opt.saves_dir, current.id);
        }
        if (trc != 0) {
            if (watchdog_armed && current.is_bootloader && current.from_disk_override) {
                quarantine_bootloader_override(current.override_dir, current.override_path, opt.quiet);
                watchdog_armed = false;
                CartSource fallback;
                if (find_embedded_cart("launcher", fallback) || find_embedded_cart("bootloader", fallback)) {
                    if (load_cart_into_core(fallback, opt.saves_dir, opt.quiet)) {
                        current = std::move(fallback);
                        completed_ticks = t + 1;
                        continue;
                    }
                }
            }
            std::fprintf(stderr, "error: trap at tick %d in cart '%s': %.*s\n",
                         t, current.id.c_str(), ec_diag_len(), ec_diag_ptr());
            return 70;
        } else if (watchdog_armed) {
            clear_bootloader_watchdog(current, watchdog_armed);
        }

        market.poll();
        if (market.take_bootloader_reload()) {
            CartSource next_boot;
            if (resolve_bootloader_cart(opt.scripts_dir, market.install_dir(), next_boot, opt.quiet)) {
                if (load_cart_with_watchdog(next_boot, opt.saves_dir, opt.quiet, watchdog_armed)) {
                    current = std::move(next_boot);
                }
            }
        }

        if (ec_has_pending_launch()) {
            char name_buf[128] = {};
            const int idx = ec_take_pending_launch(name_buf, int(sizeof(name_buf)));
            if (idx >= 0) {
                if (ec_saves_dirty()) save_cart_saves(opt.saves_dir, current.id);
                CartSource next;
                if (!find_scripts_dir_file(opt.scripts_dir, name_buf, next) &&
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
                if (!load_cart_with_watchdog(next, opt.saves_dir, opt.quiet, watchdog_armed)) return 2;
                current = std::move(next);
            }
        }
        completed_ticks = t + 1;
    }

    if (ec_saves_dirty()) save_cart_saves(opt.saves_dir, current.id);
    if (!opt.dump_ppm.empty() && !write_lit_ppm_3x(opt.dump_ppm)) {
        std::fprintf(stderr, "error: failed to write PPM '%s'\n", opt.dump_ppm.c_str());
        return 1;
    }

    const uint8_t* fb = ec_framebuffer();
    const uint32_t fb_hash = fb ? fnv1a_32(fb, size_t(ec_width()) * size_t(ec_height())) : 0u;
    if (!opt.quiet) {
        std::printf("DONE cart=%s ticks=%d launches=%d catalog=%d fb_fnv=%08x\n",
                    current.id.c_str(), completed_ticks, launch_count, ec_catalog_count(), fb_hash);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    install_signal_handlers();

    Options opt;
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
        } else if (a == "--input") {
            opt.input_spec = need("--input");
        } else if (a == "--dump-ppm") {
            opt.dump_ppm = need("--dump-ppm");
        } else if (a == "--width") {
            if (!parse_int_arg(need("--width"), opt.win_w) || opt.win_w <= 0) {
                std::fprintf(stderr, "error: --width must be positive\n");
                return 2;
            }
        } else if (a == "--height") {
            if (!parse_int_arg(need("--height"), opt.win_h) || opt.win_h <= 0) {
                std::fprintf(stderr, "error: --height must be positive\n");
                return 2;
            }
        } else if (a == "--scale") {
            if (!parse_int_arg(need("--scale"), opt.scale) || opt.scale <= 0) {
                std::fprintf(stderr, "error: --scale must be positive\n");
                return 2;
            }
        } else if (a == "--fullscreen") {
            opt.fullscreen = true;
        } else if (a == "--fit") {
            opt.fit_scale = true;
        } else if (a == "--no-audio") {
            opt.no_audio = true;
        } else if (a == "--quiet") {
            opt.quiet = true;
        } else {
            std::fprintf(stderr, "error: unknown argument '%s'\n", a.c_str());
            print_usage(argv[0]);
            return 2;
        }
    }

    if (opt.saves_dir.empty()) opt.saves_dir = default_saves_dir();

    ec_set_seed(opt.seed);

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

    CartSource initial;
    if (!resolve_cart_request(opt.cart_id, opt.scripts_dir, market.install_dir(), initial, opt.quiet)) {
        std::fprintf(stderr, "error: could not resolve cart '%s'\n",
                     opt.cart_id.empty() ? "launcher" : opt.cart_id.c_str());
        return 2;
    }

    bool watchdog_armed = false;
    if (!load_cart_with_watchdog(initial, opt.saves_dir, opt.quiet, watchdog_armed)) return 2;

#ifdef EMBER_LINUX_SDL2
    if (!opt.headless) {
        return run_sdl(opt, initial, market, watchdog_armed);
    }
#else
    if (!opt.headless) {
        std::fprintf(stderr,
            "error: ember_pocket_native was built without SDL2; pass --headless or rebuild with SDL2\n");
        return 2;
    }
#endif

    return run_headless(opt, initial, market, watchdog_armed);
}
