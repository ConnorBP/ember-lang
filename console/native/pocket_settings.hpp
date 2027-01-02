// console/native/pocket_settings.hpp - the player's choices of the native Ember Pocket program, kept in one small text file
// beside the saves (SDL-free, game-free, header only).
//
// The file is "settings.txt" in the saves folder: one "key=value" line per choice,
//
//     volume=7        0 to 10 (7 is the loudness the program always had)
//     look=soft       off, crisp, soft or glow
//     border=full     handheld or full
//     calm=0          0 or 1
//     speed=0         0 or 1 (the speed counter)
//     glow=old        old (the way every driver draws that was not tried), try (the trial of the display is on) or again (a new trial at the next start)
//
// Rules (tested in console/tests/pocket_settings_test.cpp):
//   - a line this program does not know (a comment, a key of a newer version, plain text) is kept, in its place, when the file is written again;
//   - a value that is not valid for its key is ignored (that choice has its default); a file that is damaged as a whole (a control byte that is not text, or
//     more than kMaxBytes) means the defaults for every choice, and the next write replaces it;
//   - a write goes to a second file ("settings.txt.new") that is renamed over the first one when it is complete, so a cut (power, a killed
//     program) leaves the old file or the new one, never half of one;
//   - order of power: command line, environment, file, default (pick()).
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "side_file.hpp"

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ember::pocket {

inline constexpr size_t kSettingsMaxBytes = 4096;
inline constexpr int kVolumeMax = 10;
inline constexpr int kVolumeDefault = 7;   // the master gain the program always had (0.7 * 0.6) is volume 7 of 10

// The choices a file (or the screen) holds. Every one is either set or absent.
struct StoredSettings {
    std::optional<int> volume;          // 0..kVolumeMax
    std::optional<std::string> look;    // "off" "crisp" "soft" "glow"
    std::optional<std::string> border;  // "handheld" "full"
    std::optional<bool> calm;
    std::optional<bool> speed;
    std::optional<std::string> glow;    // "old" "try" "again"
};

namespace detail {
inline bool valid_value(const std::string& key, const std::string& v) {
    if (key == "volume") {
        if (v.empty() || v.size() > 2) return false;
        for (char c : v) if (c < '0' || c > '9') return false;
        return std::atoi(v.c_str()) <= kVolumeMax;
    }
    if (key == "look") return v == "off" || v == "crisp" || v == "soft" || v == "glow";
    if (key == "border") return v == "handheld" || v == "full";
    if (key == "calm" || key == "speed") return v == "0" || v == "1";
    if (key == "glow") return v == "old" || v == "try" || v == "again";
    return false;
}
inline bool known_key(const std::string& k) { return k == "volume" || k == "look" || k == "border" || k == "calm" || k == "speed" || k == "glow"; }
inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}
}  // namespace detail

// The text of a settings file, line by line: what to keep and what is ours.
class SettingsFile {
public:
    // Parse `text`. A damaged file (see above) leaves an empty file: the defaults, and nothing of it is kept.
    void parse(const std::string& text) {
        lines_.clear();
        damaged_ = false;
        if (text.size() > kSettingsMaxBytes) { damaged_ = true; return; }
        // Letters of other languages (bytes from 128, as an editor on a PC writes them into a comment) are text; control bytes are not.
        for (unsigned char c : text)
            if (c == 0 || (c < 32 && c != '\n' && c != '\r' && c != '\t') || c == 127) { damaged_ = true; return; }
        size_t i = 0;
        if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;   // the mark some PC editors put before the first line: not part of it, and not written back
        while (i < text.size()) {
            size_t e = text.find('\n', i);
            if (e == std::string::npos) e = text.size();
            std::string raw = text.substr(i, e - i);
            if (!raw.empty() && raw.back() == '\r') raw.pop_back();
            i = e + 1;
            Line l;
            l.raw = raw;
            const size_t eq = raw.find('=');
            if (eq != std::string::npos && raw.find_first_not_of(" \t") != std::string::npos && raw[raw.find_first_not_of(" \t")] != '#') {
                const std::string k = detail::trim(raw.substr(0, eq));
                if (detail::known_key(k)) { l.key = k; l.value = detail::trim(raw.substr(eq + 1)); }
            }
            lines_.push_back(std::move(l));
        }
    }
    bool damaged() const { return damaged_; }

    // The choices this file holds (invalid values are skipped; the last valid line of a key wins).
    StoredSettings values() const {
        StoredSettings s;
        for (const Line& l : lines_) {
            if (l.key.empty() || !detail::valid_value(l.key, l.value)) continue;
            if (l.key == "volume") s.volume = std::atoi(l.value.c_str());
            else if (l.key == "look") s.look = l.value;
            else if (l.key == "border") s.border = l.value;
            else if (l.key == "calm") s.calm = l.value == "1";
            else if (l.key == "speed") s.speed = l.value == "1";
            else if (l.key == "glow") s.glow = l.value;
        }
        return s;
    }
    // Set one choice: its line changes in place (the first one; a repeated key's later lines go), a missing one is appended.
    void set(const std::string& key, const std::string& value) {
        bool done = false;
        for (size_t i = 0; i < lines_.size();) {
            Line& l = lines_[i];
            if (l.key == key) {
                if (done) { lines_.erase(lines_.begin() + long(i)); continue; }
                l.value = value;
                l.raw = key + "=" + value;
                done = true;
            }
            ++i;
        }
        if (!done) { Line l; l.key = key; l.value = value; l.raw = key + "=" + value; lines_.push_back(std::move(l)); }
    }
    void set_all(const StoredSettings& s) {
        if (s.volume) set("volume", std::to_string(*s.volume));
        if (s.look) set("look", *s.look);
        if (s.border) set("border", *s.border);
        if (s.calm) set("calm", *s.calm ? "1" : "0");
        if (s.speed) set("speed", *s.speed ? "1" : "0");
        if (s.glow) set("glow", *s.glow);
    }
    std::string text() const {
        std::string t;
        for (const Line& l : lines_) { t += l.raw; t += '\n'; }
        return t;
    }
    // Lines this program does not own (kept on every write), for the tests.
    std::vector<std::string> kept_lines() const {
        std::vector<std::string> v;
        for (const Line& l : lines_) if (l.key.empty()) v.push_back(l.raw);
        return v;
    }

private:
    struct Line { std::string raw, key, value; };
    std::vector<Line> lines_;
    bool damaged_ = false;
};

inline std::string settings_path(const std::string& saves_dir) {
    return (std::filesystem::path(saves_dir) / "settings.txt").string();
}

inline bool read_settings_text(const std::string& path, std::string& out) {
    out.clear();
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[1024];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
        out.append(buf, n);
        if (out.size() > kSettingsMaxBytes + 1) break;   // far too big: parse() calls it damaged
    }
    std::fclose(f);
    return true;
}

// Load the file at `path`: what it holds (nothing for a missing or damaged one). `file` keeps the lines for the next write.
inline StoredSettings load_settings(const std::string& path, SettingsFile* file = nullptr) {
    std::string text;
    SettingsFile local;
    SettingsFile& f = file ? *file : local;
    if (!read_settings_text(path, text)) { f.parse(std::string()); return StoredSettings{}; }
    f.parse(text);
    return f.values();
}

// Write `text` to `path`: to "path.new" first, then renamed over `path`. `cut` (tests): asked once the new file is complete and before the
// rename; true means the program was cut right there, so nothing more happens. With EMBER_SETTINGS_CONTROL_INPLACE (the test's control, never a
// build of the program) the file is written in place, and `cut` is asked after the first half of the bytes.
inline bool write_settings_text(const std::string& path, const std::string& text, const std::function<bool()>& cut = nullptr) {
#ifdef EMBER_SETTINGS_CONTROL_INPLACE
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t half = text.size() / 2;
    std::fwrite(text.data(), 1, half, f);
    std::fflush(f);
    if (cut && cut()) { std::fclose(f); return false; }
    std::fwrite(text.data() + half, 1, text.size() - half, f);
    std::fclose(f);
    return true;
#else
    const std::string tmp = path + ".new";
#ifndef _WIN32
    const int fd = ember::linux_save::open_side_file(tmp.c_str());
    std::FILE* f = fd >= 0 ? ::fdopen(fd, "wb") : nullptr;
    if (!f && fd >= 0) ::close(fd);
#else
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
#endif
    if (!f) return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = std::fflush(f) == 0 && ok;
#ifndef _WIN32
    if (ok) ::fsync(::fileno(f));
#endif
    ok = std::fclose(f) == 0 && ok;
    if (!ok) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp, rm_ec);
        return false;
    }
    if (cut && cut()) return false;   // cut between the complete write and the rename
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp, rm_ec);
        return false;
    }
#ifndef _WIN32
    {
        const std::filesystem::path dir = std::filesystem::path(path).parent_path();
        const std::string dir_s = dir.empty() ? std::string(".") : dir.string();
        const int dfd = ::open(dir_s.c_str(), O_RDONLY);
        if (dfd >= 0) { ::fsync(dfd); ::close(dfd); }
    }
#endif
    return true;
#endif
}

// Write the choices of `s` into the file at `path`, keeping its other lines (`file` is what load_settings kept; a damaged one is replaced).
inline bool save_settings(const std::string& path, const StoredSettings& s, SettingsFile& file, const std::function<bool()>& cut = nullptr) {
    if (file.damaged()) file.parse(std::string());
    file.set_all(s);
    return write_settings_text(path, file.text(), cut);
}

// One choice, in the order of power: the command line, the environment, the file, the default.
template <class T>
inline T pick(const std::optional<T>& cli, const std::optional<T>& env, const std::optional<T>& file, const T& def) {
    if (cli) return *cli;
    if (env) return *env;
    if (file) return *file;
    return def;
}

// A lost window focus pauses the game only where there is a window system to lose it to. The handhelds' own video drivers (kmsdrm, mali and the
// like) have no windows: a focus event there is false, and a pause by it would stop a game for nothing.
inline bool focus_pause_applies(const char* video_driver) {
    if (!video_driver) return false;
    std::string d;
    for (const char* p = video_driver; *p; ++p) d.push_back(char((*p >= 'A' && *p <= 'Z') ? *p - 'A' + 'a' : *p));
    static const char* const none[] = {"kmsdrm", "mali", "rpi", "vivante", "fbcon", "directfb", "evdev", "psp", "vita", "n3ds", "ps2"};
    for (const char* n : none) if (d == n) return false;
    return !d.empty();
}

// The master gain the loudness choice means: volume 7 is exactly 1.0 (the program's old loudness, so its sound pins stay).
inline float volume_gain(int volume) {
    if (volume < 0) volume = 0;
    if (volume > kVolumeMax) volume = kVolumeMax;
    return volume == kVolumeDefault ? 1.0f : float(volume) / float(kVolumeDefault);
}

}  // namespace ember::pocket
