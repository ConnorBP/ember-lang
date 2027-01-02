// console/linux/save_format.hpp - Deterministic binary .epsav save format & per-cart path isolation.
//
// Binary format (.epsav, little-endian, 20-byte header + slot_count * 4-byte payload):
//   [0..3]   magic       "EPSV" (4 bytes)
//   [4..5]   version     uint16_t = 1 (LE)
//   [6..7]   flags       uint16_t = 0 (LE)
//   [8..11]  slot_count  uint32_t (LE, <= 64; 64 slots => 276 bytes total)
//   [12..15] reserved    uint32_t = 0 (LE)
//   [16..19] crc32       uint32_t (LE, IEEE 802.3 CRC-32 over bytes [0..15] || payload)
//   [20..]   slots       slot_count * int32_t (LE)
//
// Save isolation rules:
//   - Disk-backed local .ember script (/path/to/mygame.ember): sibling /path/to/mygame.epsav
//   - Market-installed cart (<market>/carts/<slug>/cart.ember): sibling <market>/carts/<slug>/cart.epsav
//   - Embedded built-in cart (no disk file): <saves_dir>/builtin/<cart_id>.epsav
//   - Official signed Market update overriding a built-in cart: shares <saves_dir>/builtin/<cart_id>.epsav
//   - A disk-backed game in a folder that cannot be written: <saves_dir>/<cart_id>.epsav. The save beside the game is read as well, and when the folder can be written again the one in
//     the saves folder is (two places, below): what was played in between is never forgotten
//   - Transparent read migration from legacy <saves_dir>/<cart_id>.sav (ember-pocket-saves v1 JSON)
#pragma once

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include "side_file.hpp"

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ember::linux_save {

namespace fs = std::filesystem;

inline constexpr uint8_t kMagic[4] = {'E', 'P', 'S', 'V'};
inline constexpr uint16_t kFormatVersion = 1;
inline constexpr uint16_t kDefaultFlags = 0;
inline constexpr uint32_t kMaxSlots = 64;
inline constexpr size_t kHeaderBytes = 20;
inline constexpr size_t kMaxBinarySaveBytes = kHeaderBytes + size_t(kMaxSlots) * 4;  // 276 bytes
inline constexpr size_t kMaxLegacyJsonBytes = 65536;

// ---- Endian-safe integer codecs (strictly little-endian, alignment-independent) ----
inline void write_u16_le(uint8_t* p, uint16_t v) {
    p[0] = uint8_t(v & 0xFFu);
    p[1] = uint8_t((v >> 8) & 0xFFu);
}

inline void write_u32_le(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v & 0xFFu);
    p[1] = uint8_t((v >> 8) & 0xFFu);
    p[2] = uint8_t((v >> 16) & 0xFFu);
    p[3] = uint8_t((v >> 24) & 0xFFu);
}

inline uint16_t read_u16_le(const uint8_t* p) {
    return uint16_t(p[0]) | uint16_t(uint16_t(p[1]) << 8);
}

inline uint32_t read_u32_le(const uint8_t* p) {
    return uint32_t(p[0]) |
           (uint32_t(p[1]) << 8) |
           (uint32_t(p[2]) << 16) |
           (uint32_t(p[3]) << 24);
}

// ---- IEEE 802.3 CRC-32 (reflected polynomial 0xEDB88320, matches zlib.crc32) ----
inline uint32_t crc32_update(uint32_t crc, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        crc ^= uint32_t(data[i]);
        for (int bit = 0; bit < 8; ++bit) {
            const uint32_t mask = uint32_t(-(int32_t(crc & 1u)));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return crc;
}

inline uint32_t crc32_header_and_payload(const uint8_t* buf, size_t total_len) {
    if (!buf || total_len < kHeaderBytes) return 0;
    uint32_t crc = 0xFFFFFFFFu;
    crc = crc32_update(crc, buf, 16);
    if (total_len > kHeaderBytes) {
        crc = crc32_update(crc, buf + kHeaderBytes, total_len - kHeaderBytes);
    }
    return crc ^ 0xFFFFFFFFu;
}

// ---- Strict cart id & path helpers ----
inline bool is_valid_cart_id(const std::string& id) {
    if (id.empty() || id.size() > 32) return false;
    const unsigned char c0 = static_cast<unsigned char>(id[0]);
    if (!(c0 >= 'a' && c0 <= 'z')) return false;
    for (size_t i = 1; i < id.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(id[i]);
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) return false;
    }
    return true;
}

inline fs::path sibling_epsav_path(const std::string& script_path) {
    if (script_path.empty() || script_path.find('\0') != std::string::npos) return {};
    fs::path p(script_path);
    const fs::path fn = p.filename();
    if (fn.empty() || fn == "." || fn == "..") return {};
    p.replace_extension(".epsav");
    return p;
}

// ---- Binary .epsav encode / decode ----
inline bool encode_epsav(const int32_t* slots, uint32_t slot_count, std::vector<uint8_t>& out) {
    out.clear();
    if (slot_count > kMaxSlots) return false;
    if (slot_count > 0 && !slots) return false;

    const size_t total = kHeaderBytes + size_t(slot_count) * 4;
    out.assign(total, 0);

    out[0] = kMagic[0];
    out[1] = kMagic[1];
    out[2] = kMagic[2];
    out[3] = kMagic[3];
    write_u16_le(out.data() + 4, kFormatVersion);
    write_u16_le(out.data() + 6, kDefaultFlags);
    write_u32_le(out.data() + 8, slot_count);
    write_u32_le(out.data() + 12, 0u);  // reserved

    for (uint32_t i = 0; i < slot_count; ++i) {
        write_u32_le(out.data() + kHeaderBytes + size_t(i) * 4, uint32_t(slots[i]));
    }
    const uint32_t crc = crc32_header_and_payload(out.data(), total);
    write_u32_le(out.data() + 16, crc);
    return true;
}

inline bool decode_epsav(const uint8_t* data, size_t len, int32_t* out_slots, int dst_count,
                         uint32_t* out_slot_count = nullptr) {
    if (!data || len < kHeaderBytes || len > kMaxBinarySaveBytes) return false;
    if (dst_count < 0 || (dst_count > 0 && !out_slots)) return false;

    if (data[0] != kMagic[0] || data[1] != kMagic[1] || data[2] != kMagic[2] || data[3] != kMagic[3]) {
        return false;
    }
    const uint16_t version = read_u16_le(data + 4);
    const uint16_t flags = read_u16_le(data + 6);
    const uint32_t slot_count = read_u32_le(data + 8);
    const uint32_t reserved = read_u32_le(data + 12);
    const uint32_t stored_crc = read_u32_le(data + 16);

    if (version != kFormatVersion || flags != kDefaultFlags || slot_count > kMaxSlots || reserved != 0u) {
        return false;
    }
    const size_t expected_len = kHeaderBytes + size_t(slot_count) * 4;
    if (len != expected_len) return false;

    const uint32_t calc_crc = crc32_header_and_payload(data, len);
    if (calc_crc != stored_crc) return false;

    for (int i = 0; i < dst_count; ++i) out_slots[i] = 0;
    const uint32_t copy_n = (uint32_t(dst_count) < slot_count) ? uint32_t(dst_count) : slot_count;
    for (uint32_t i = 0; i < copy_n; ++i) {
        out_slots[i] = int32_t(read_u32_le(data + kHeaderBytes + size_t(i) * 4));
    }
    if (out_slot_count) *out_slot_count = slot_count;
    return true;
}

// ---- Bounded file read & atomic write (tmp -> fsync -> rename) ----
inline bool read_bounded_bytes(const fs::path& p, std::vector<uint8_t>& out, size_t max_bytes) {
    out.clear();
    if (p.empty()) return false;
    std::error_code ec;
    if (!fs::is_regular_file(p, ec) || ec) return false;
    const uintmax_t sz = fs::file_size(p, ec);
    if (ec || sz > max_bytes) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    out.resize(size_t(sz));
    if (sz > 0) {
        in.read(reinterpret_cast<char*>(out.data()), std::streamsize(sz));
        if (!in || size_t(in.gcount()) != size_t(sz)) {
            out.clear();
            return false;
        }
    }
    return true;
}

inline bool atomic_write_file(const fs::path& dest, const uint8_t* data, size_t len) {
    if (dest.empty()) return false;
    std::error_code ec;
    if (dest.has_parent_path() && !dest.parent_path().empty()) {
        fs::create_directories(dest.parent_path(), ec);
        if (ec) return false;
    }
    fs::path tmp = dest;
    tmp += ".tmp";

#if defined(__unix__) || defined(__APPLE__)
    const std::string tmp_str = tmp.string();
    const int fd = open_side_file(tmp_str.c_str());
    if (fd < 0) return false;

    size_t written = 0;
    bool ok = true;
    while (written < len) {
        const ssize_t n = ::write(fd, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        if (n == 0) {
            ok = false;
            break;
        }
        written += size_t(n);
    }
    if (ok && ::fsync(fd) != 0) {
        // EINVAL/EROFS/ENOTSUP can occur on special filesystems (e.g. tmpfs/pipes); tolerate only EINVAL.
        if (errno != EINVAL) ok = false;
    }
    if (::close(fd) != 0) ok = false;
    if (!ok) {
        ::unlink(tmp_str.c_str());
        return false;
    }
#else
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        if (len > 0) out.write(reinterpret_cast<const char*>(data), std::streamsize(len));
        out.flush();
        if (!out) {
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
#endif

    fs::rename(tmp, dest, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

inline bool read_epsav_file(const fs::path& path, int32_t* out_slots, int dst_count,
                            uint32_t* out_slot_count = nullptr) {
    std::vector<uint8_t> raw;
    if (!read_bounded_bytes(path, raw, kMaxBinarySaveBytes)) return false;
    return decode_epsav(raw.data(), raw.size(), out_slots, dst_count, out_slot_count);
}

inline bool write_epsav_file(const fs::path& path, const int32_t* slots, int slot_count) {
    if (slot_count < 0 || uint32_t(slot_count) > kMaxSlots) return false;
    std::vector<uint8_t> buf;
    if (!encode_epsav(slots, uint32_t(slot_count), buf)) return false;
    return atomic_write_file(path, buf.data(), buf.size());
}

// ---- Legacy ember-pocket-saves v1 JSON reader (backwards-compatible read migration) ----
inline size_t find_legacy_cart_slots_array(const std::string& text, const std::string& cart_id) {
    const std::string id_needle = "\"" + cart_id + "\"";
    size_t search_from = 0;
    bool saw_any_id = false;
    while (true) {
        const size_t id_key = text.find("\"id\"", search_from);
        if (id_key == std::string::npos) break;
        saw_any_id = true;
        const size_t colon = text.find(':', id_key + 4);
        if (colon == std::string::npos) break;
        const size_t obj_end = text.find('}', colon);
        size_t val_pos = colon + 1;
        while (val_pos < text.size() && (text[val_pos] == ' ' || text[val_pos] == '\t' ||
                                         text[val_pos] == '\n' || text[val_pos] == '\r')) {
            ++val_pos;
        }
        if (val_pos + id_needle.size() <= text.size() &&
            text.compare(val_pos, id_needle.size(), id_needle) == 0) {
            const size_t slots_pos = text.find("\"slots\"", val_pos + id_needle.size());
            if (slots_pos != std::string::npos && (obj_end == std::string::npos || slots_pos < obj_end)) {
                const size_t bracket = text.find('[', slots_pos + 7);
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

inline bool read_legacy_json_file(const fs::path& path, const std::string& cart_id,
                                  int32_t* out_slots, int dst_count) {
    if (path.empty() || !is_valid_cart_id(cart_id) || dst_count <= 0 || !out_slots) return false;
    std::vector<uint8_t> raw;
    if (!read_bounded_bytes(path, raw, kMaxLegacyJsonBytes)) return false;
    const std::string text(reinterpret_cast<const char*>(raw.data()), raw.size());
    if (text.find("\"ember-pocket-saves\"") == std::string::npos) return false;
    size_t pos = find_legacy_cart_slots_array(text, cart_id);
    if (pos == std::string::npos) return false;

    for (int i = 0; i < dst_count; ++i) out_slots[i] = 0;
    int idx = 0;
    while (pos < text.size() && idx < dst_count) {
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
        out_slots[idx++] = int32_t(val);
        pos = size_t(end - text.c_str());
    }
    return true;
}

// ---- Per-cart save path resolution ----
struct SaveTarget {
    std::string cart_id;
    std::string script_path;          // Disk path to .ember file, or empty for embedded built-in cart
    std::string saves_dir;            // Built-in & legacy saves root (e.g. ~/.local/share/ember-pocket/saves)
    bool is_embedded_builtin = false; // True if cart_id matches an embedded built-in cart
    bool is_official_market = false;  // True if loaded from a signed official market release
    bool allow_legacy_fallback = true;
    bool prefer_sibling = true;       // False when script_path's parent dir is read-only -> fall back to saves_dir
};

struct SavePaths {
    fs::path primary;                 // Primary .epsav path (read first, always written on save)
    fs::path secondary_epsav;         // Optional secondary .epsav migration path (official market update)
    fs::path legacy_json;             // Optional legacy <saves_dir>/<cart_id>.sav JSON fallback on read
};

inline SavePaths resolve_save_paths(const SaveTarget& target) {
    SavePaths out;
    const bool valid_id = is_valid_cart_id(target.cart_id);
    const bool has_saves_dir = !target.saves_dir.empty();

    if (target.script_path.empty()) {
        // Embedded built-in cart: <saves_dir>/builtin/<cart_id>.epsav
        if (has_saves_dir && valid_id) {
            out.primary = fs::path(target.saves_dir) / "builtin" / (target.cart_id + ".epsav");
            if (target.allow_legacy_fallback) {
                out.legacy_json = fs::path(target.saves_dir) / (target.cart_id + ".sav");
            }
        }
        return out;
    }

    const fs::path sibling = sibling_epsav_path(target.script_path);
    if (target.is_official_market && target.is_embedded_builtin && has_saves_dir && valid_id) {
        // Official signed Market update overriding a built-in cart: share linked builtin save slot.
        out.primary = fs::path(target.saves_dir) / "builtin" / (target.cart_id + ".epsav");
        out.secondary_epsav = sibling;
        if (target.allow_legacy_fallback) {
            out.legacy_json = fs::path(target.saves_dir) / (target.cart_id + ".sav");
        }
        return out;
    }

    if (!target.prefer_sibling) {
        // Disk-backed cart in a read-only directory (e.g. AppImage, /usr/share, sandboxed bundle):
        // write to <saves_dir>/<cart_id>.epsav while still reading an existing sibling .epsav if present.
        if (has_saves_dir && valid_id) {
            out.primary = fs::path(target.saves_dir) / (target.cart_id + ".epsav");
        }
        out.secondary_epsav = sibling;
        if (target.allow_legacy_fallback && !target.is_embedded_builtin && has_saves_dir && valid_id) {
            out.legacy_json = fs::path(target.saves_dir) / (target.cart_id + ".sav");
        }
        return out;
    }

    // Disk-backed local .ember script or community/non-builtin Market cart: save right next to script!
    out.primary = sibling;
    if (target.allow_legacy_fallback && !target.is_embedded_builtin && has_saves_dir && valid_id) {
        out.legacy_json = fs::path(target.saves_dir) / (target.cart_id + ".sav");
    }
    return out;
}

// ---- Two places for the saves of a game on disk: beside the game, and in the saves folder while the game's own folder cannot be written ----
// A card that is mounted read-only for a while: the game goes on from the save beside it and saves into the saves folder; once the card can be written again it saves beside the game.
// So both places are read. Big saves and regions have numbers that go on over both places (blob_store.hpp, region_store.hpp): the higher one is the newer. The small save has none, and the
// clock of a handheld is not to be trusted: a note in the saves folder (<cart_id>.from) says which game its saves belong to (two folders can hold games of one name) and which save beside
// the game they go on from. While that one still lies there unchanged, the saves folder holds the newer one.
inline bool has_two_places(const SaveTarget& t) {
    return !t.script_path.empty() && !t.saves_dir.empty() && is_valid_cart_id(t.cart_id) && !(t.is_official_market && t.is_embedded_builtin) && !sibling_epsav_path(t.script_path).empty();
}
inline fs::path saves_folder_base(const SaveTarget& t) { return fs::path(t.saves_dir) / (t.cart_id + ".epsav"); }

struct SaveNote { bool any = false; std::string game, follows; };
inline fs::path save_note_path(const fs::path& base) { fs::path p = base; p.replace_extension(".from"); return p; }
inline SaveNote read_save_note(const fs::path& base) {
    SaveNote n;
    std::vector<uint8_t> raw;
    if (!read_bounded_bytes(save_note_path(base), raw, 8192)) return n;
    const std::string t(raw.begin(), raw.end());
    const size_t a = t.find('\n'), b = a == std::string::npos ? a : t.find('\n', a + 1);
    if (b == std::string::npos || b + 1 != t.size()) return n;
    n.any = true; n.game = t.substr(0, a); n.follows = t.substr(a + 1, b - a - 1);
    return n;
}
// Worlds that were erased while the game's folder could not be written (region_store.hpp): the markers beside the note, `<stem>.epr<world>_erased`, and their worlds.
inline std::string region_stem(int64_t world) { return ".epr" + std::to_string(world) + "_"; }
inline fs::path region_erased_marker(const fs::path& base, int64_t world) { fs::path p = base; p.replace_extension(region_stem(world) + "erased"); return p; }
inline std::vector<int64_t> region_erased_worlds(const fs::path& base) {
    fs::path probe = base;
    probe.replace_extension(".epr");
    const fs::path dir = probe.has_parent_path() ? probe.parent_path() : fs::path(".");
    const std::string head = probe.filename().string(), tail = "_erased";
    std::vector<int64_t> worlds;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.size() <= head.size() + tail.size() || name.compare(0, head.size(), head) != 0 || name.compare(name.size() - tail.size(), tail.size(), tail) != 0) continue;
        const std::string num = name.substr(head.size(), name.size() - head.size() - tail.size());
        errno = 0;
        const long long w = std::strtoll(num.c_str(), nullptr, 10);
        if (errno == 0 && std::to_string(w) == num) worlds.push_back(int64_t(w));
    }
    return worlds;
}
// A note that passes to another game, or that is made where none was, first takes the markers away: one counts only as long as the note beside it has said without a break whose it is.
// (The game it came from may have been built on since, in land that no marker of before knows about.)
inline bool write_save_note(const fs::path& base, const std::string& game, const std::string& follows) {
    if (const SaveNote n = read_save_note(base); !n.any || n.game != game)
        for (int64_t w : region_erased_worlds(base)) { std::error_code ec; fs::remove(region_erased_marker(base, w), ec); }
    const std::string t = game + "\n" + follows + "\n";
    return atomic_write_file(save_note_path(base), reinterpret_cast<const uint8_t*>(t.data()), t.size());
}
inline std::mutex& save_note_mutex() { static std::mutex m; return m; }   // (the stores' threads and the main thread write it)
inline const char* const kFollowsNothing = "-";   // the small save in the saves folder is not the newer one (the one beside the game has gone on)
inline std::string save_mark(const fs::path& epsav) {   // what lies there, as the note names it
    std::error_code ec;
    if (!fs::exists(epsav, ec)) return "none";
    std::vector<uint8_t> raw;
    if (!read_bounded_bytes(epsav, raw, kMaxBinarySaveBytes)) return "unreadable";
    return std::to_string(crc32_update(0xFFFFFFFFu, raw.data(), raw.size()) ^ 0xFFFFFFFFu);
}
inline std::string game_path_of(const SaveTarget& t) {
    std::error_code ec;
    const fs::path p = fs::weakly_canonical(fs::path(t.script_path), ec);
    return ec ? t.script_path : p.string();
}
// The place that is not written now and may hold newer saves of this very game, as a base; empty when there is none.
inline fs::path other_save_base(const SaveTarget& t) {
    if (!has_two_places(t)) return {};
    if (!t.prefer_sibling) return sibling_epsav_path(t.script_path);
    const SaveNote n = read_save_note(saves_folder_base(t));
    return n.any && n.game == game_path_of(t) ? saves_folder_base(t) : fs::path();
}
struct SavePlaces { fs::path base, other; bool other_fixed = false; std::string game; };   // base: where saves are written; other: see other_save_base; other_fixed: that place cannot be written; game: its path, as the note names it
inline SavePlaces save_places(const SaveTarget& t) { return SavePlaces{resolve_save_paths(t).primary, other_save_base(t), !t.prefer_sibling, game_path_of(t)}; }
// Saves of this game are being written into the saves folder: the note says whose they are. (A save that lies there without a note, from a version before the notes, counts as the newer one
// as it did then.) True: the note is this game's now.
inline bool note_saves_folder(const SavePlaces& p) {
    if (!p.other_fixed || p.other.empty()) return false;
    std::lock_guard<std::mutex> lk(save_note_mutex());
    const SaveNote n = read_save_note(p.base);
    if (n.any && n.game == p.game) return true;
    std::error_code ec;
    return write_save_note(p.base, p.game, !n.any && fs::exists(p.base, ec) ? save_mark(p.other) : kFollowsNothing);
}
inline void note_saves_folder(const SaveTarget& t) { if (!t.prefer_sibling && has_two_places(t)) note_saves_folder(save_places(t)); }

// from_other (may be null): the newer save was the one in the place that is not written now.
inline bool load_save_slots(const SaveTarget& target, int32_t* out_slots, int nslots, bool* from_other = nullptr) {
    if (from_other) *from_other = false;
    if (!out_slots || nslots <= 0) return false;
    for (int i = 0; i < nslots; ++i) out_slots[i] = 0;

    const SavePaths paths = resolve_save_paths(target);
    if (const fs::path other = other_save_base(target); !other.empty()) {
        std::vector<int32_t> o(size_t(nslots), 0);
        if (read_epsav_file(other, o.data(), nslots)) {
            const fs::path beside = sibling_epsav_path(target.script_path), folder = saves_folder_base(target);
            const bool have = read_epsav_file(paths.primary, out_slots, nslots);
            const SaveNote n = read_save_note(folder);
            const bool folder_newer = n.any ? n.game == game_path_of(target) && n.follows == save_mark(beside) : true;
            if (!have || folder_newer == target.prefer_sibling) {
                std::copy(o.begin(), o.end(), out_slots);
                if (from_other) *from_other = true;
            }
            return true;
        }
    }
    if (!paths.primary.empty() && read_epsav_file(paths.primary, out_slots, nslots)) {
        return true;
    }
    if (!paths.secondary_epsav.empty() && read_epsav_file(paths.secondary_epsav, out_slots, nslots)) {
        return true;
    }
    if (!paths.legacy_json.empty() && read_legacy_json_file(paths.legacy_json, target.cart_id, out_slots, nslots)) {
        return true;
    }
    return false;
}

inline bool save_save_slots(const SaveTarget& target, const int32_t* slots, int nslots) {
    if (!slots || nslots <= 0 || uint32_t(nslots) > kMaxSlots) return false;
    const SavePaths paths = resolve_save_paths(target);
    if (paths.primary.empty()) return false;
    if (!has_two_places(target)) return write_epsav_file(paths.primary, slots, nslots);
    std::lock_guard<std::mutex> lk(save_note_mutex());
    const fs::path folder = saves_folder_base(target);
    std::error_code ec;
    const bool first = !target.prefer_sibling && !fs::exists(folder, ec);
    if (!first && !write_epsav_file(paths.primary, slots, nslots)) return false;
    // the note, after the save (before the first one, which nothing speaks for yet): a program that ends between the two has lost this one save at most, and never takes one from long ago
    // for the newest
    const SaveNote n = read_save_note(folder);
    const std::string game = game_path_of(target);
    const bool mine = n.any && n.game == game;
    const std::string follows = target.prefer_sibling ? std::string(kFollowsNothing) : save_mark(sibling_epsav_path(target.script_path));
    if (target.prefer_sibling ? mine && n.follows != follows : !mine || n.follows != follows) write_save_note(folder, game, follows);
    return !first || write_epsav_file(paths.primary, slots, nslots);
}

}  // namespace ember::linux_save
