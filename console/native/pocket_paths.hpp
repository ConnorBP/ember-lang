// console/native/pocket_paths.hpp - SDL-free platform data directory and writable-sibling abstraction
// for the native Ember Pocket runtime (GA-POCKET-02).
//
// Explicit CLI/env overrides always win. When unset, hosts may inject a pref_path_fn hook (for
// example the windowed frontend's platform pref-path query) before falling back to XDG / HOME /
// "./saves". Sibling .epsav saves are used only when the cart's parent directory is writable;
// read-only directories (AppImage, /usr/share, sandboxed bundles) fall back to saves_dir().
#pragma once

#include "save_format.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <system_error>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace ember::pocket {

using PrefPathFn = std::function<std::string()>;

// Returns true when `dir` exists, is a directory, and accepts creating/removing a unique probe file.
// Uses access(W_OK | X_OK) as a fast path on POSIX so read-only directories are never touched, then
// confirms with an atomic unique temp-file probe (handles EROFS, ACLs, and sandboxed mounts).
inline bool dir_is_writable(const std::filesystem::path& dir) {
    namespace fs = std::filesystem;
    if (dir.empty()) return false;
    std::error_code ec;
    if (!fs::is_directory(dir, ec) || ec) return false;
#if defined(__unix__) || defined(__APPLE__)
    const std::string dir_s = dir.string();
    if (::access(dir_s.c_str(), W_OK | X_OK) != 0) return false;
    std::string tmpl = (dir / ".ember_write_probe.XXXXXX").string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    const int fd = ::mkstemp(buf.data());
    if (fd < 0) return false;
    ::close(fd);
    ::unlink(buf.data());
    return true;
#else
    static uint64_t seq = 0;
    const fs::path probe = dir / (".ember_write_probe." + std::to_string(++seq));
    if (fs::exists(probe, ec)) return false;
    std::FILE* f = std::fopen(probe.string().c_str(), "wb");
    if (!f) return false;
    const bool ok = (std::fclose(f) == 0);
    fs::remove(probe, ec);
    return ok;
#endif
}

inline std::string default_posix_data_root() {
    namespace fs = std::filesystem;
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg && *xdg) {
        return (fs::path(xdg) / "ember-pocket").string();
    }
    const char* home = std::getenv("HOME");
    if (home && *home) {
        return (fs::path(home) / ".local" / "share" / "ember-pocket").string();
    }
    return {};
}

inline std::string default_posix_cache_root() {
    namespace fs = std::filesystem;
    const char* xdg_cache = std::getenv("XDG_CACHE_HOME");
    if (xdg_cache && *xdg_cache) {
        return (fs::path(xdg_cache) / "ember-pocket").string();
    }
    return default_posix_data_root();
}

struct Paths {
    std::string saves_override;
    std::string cache_override;
    std::string scripts_override;
    PrefPathFn pref_path_fn;   // optional injected platform pref-path provider (empty = fall back)

    std::string pref_dir() const {
        if (!pref_path_fn) return {};
        return pref_path_fn();
    }

    std::string saves_dir() const {
        namespace fs = std::filesystem;
        if (!saves_override.empty()) return saves_override;
        const std::string pref = pref_dir();
        if (!pref.empty()) return (fs::path(pref) / "saves").string();
        const std::string root = default_posix_data_root();
        if (!root.empty()) return (fs::path(root) / "saves").string();
        return "./saves";
    }

    std::string cache_dir() const {
        namespace fs = std::filesystem;
        if (!cache_override.empty()) return cache_override;
        if (!saves_override.empty()) {
            const fs::path parent = fs::path(saves_override).parent_path();
            return parent.empty() ? std::string(".") : parent.string();
        }
        const std::string pref = pref_dir();
        if (!pref.empty()) return pref;
        const std::string root = default_posix_cache_root();
        if (!root.empty()) return root;
        return ".";
    }

    std::string scripts_dir() const { return scripts_override; }

    // Returns the sibling .epsav path for `cart_path` ONLY when its parent directory is writable.
    // Returns an empty string when `cart_path` is empty, invalid, or resides in a read-only directory.
    std::string sibling_save_path(const std::string& cart_path) const {
        namespace fs = std::filesystem;
        if (cart_path.empty()) return {};
        const fs::path sib = ember::linux_save::sibling_epsav_path(cart_path);
        if (sib.empty()) return {};
        fs::path parent = fs::path(cart_path).parent_path();
        if (parent.empty()) parent = ".";
        if (!dir_is_writable(parent)) return {};
        return sib.string();
    }

    // Builds a SaveTarget that writes next to disk-backed carts when writable, and otherwise falls
    // back to saves_dir() (still reading an existing sibling .epsav if present).
    ember::linux_save::SaveTarget make_save_target(const std::string& cart_id,
                                                   const std::string& script_path,
                                                   bool is_embedded_builtin,
                                                   bool is_official_market,
                                                   bool allow_legacy_fallback = true) const {
        ember::linux_save::SaveTarget t;
        t.cart_id = cart_id;
        t.script_path = script_path;
        t.saves_dir = saves_dir();
        t.is_embedded_builtin = is_embedded_builtin;
        t.is_official_market = is_official_market;
        t.allow_legacy_fallback = allow_legacy_fallback;
        if (!script_path.empty() && !(is_official_market && is_embedded_builtin)) {
            t.prefer_sibling = !sibling_save_path(script_path).empty();
        }
        return t;
    }
};

inline Paths posix_default_paths(const std::string& saves_override = {},
                                 const std::string& scripts_override = {},
                                 const std::string& cache_override = {},
                                 PrefPathFn pref_path_fn = nullptr) {
    Paths p;
    p.saves_override = saves_override;
    p.scripts_override = scripts_override;
    p.cache_override = cache_override;
    p.pref_path_fn = std::move(pref_path_fn);
    return p;
}

}  // namespace ember::pocket
