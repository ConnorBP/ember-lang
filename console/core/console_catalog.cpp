// console_catalog.cpp - scoped read-only cart catalog, BMP icon decoder, and cart-launch handoff.
#include "console_catalog.hpp"
#include "console_carts.hpp"
#include "console_internal.hpp"
#include "ember_console.hpp"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstring>
#include <fstream>
#include <unordered_map>

#if !defined(__EMSCRIPTEN__)
#include <filesystem>
#endif

namespace ember::console {

namespace {

// ------------------------------------------------------------------ little-endian readers (zero UB)
inline uint16_t rd_u16(const uint8_t* p) {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}
inline uint32_t rd_u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
           (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline int32_t rd_i32(const uint8_t* p) {
    return static_cast<int32_t>(rd_u32(p));
}

// Nearest Ember Pocket palette index (0..15) using weighted squared RGB distance.
// Exact palette colors always have distance 0 and map 1:1.
uint8_t map_rgb_to_palette(uint8_t r, uint8_t g, uint8_t b) {
    uint32_t best_dist = UINT32_MAX;
    uint8_t best_idx = 0;
    for (int i = 0; i < kPaletteSize; ++i) {
        const int dr = int(r) - int(kPaletteRGBA[i * 4 + 0]);
        const int dg = int(g) - int(kPaletteRGBA[i * 4 + 1]);
        const int db = int(b) - int(kPaletteRGBA[i * 4 + 2]);
        const uint32_t dist = uint32_t(2 * dr * dr + 4 * dg * dg + 3 * db * db);
        if (dist < best_dist) {
            best_dist = dist;
            best_idx = uint8_t(i);
            if (dist == 0) break;
        }
    }
    return best_idx;
}

inline bool is_colorkey_magenta(uint8_t r, uint8_t g, uint8_t b) {
    return r == 255 && g == 0 && b == 255;
}

std::string format_title(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    bool cap_next = true;
    for (char c : name) {
        if (c == '_' || c == '-') {
            out.push_back(' ');
            cap_next = true;
        } else {
            const unsigned char u = static_cast<unsigned char>(c);
            out.push_back(cap_next ? char(std::toupper(u)) : c);
            cap_next = false;
        }
    }
    return out;
}

// ------------------------------------------------------------------ catalog state
struct CatalogState {
    bool initialized = false;
    bool host_mode = false;
    std::string host_root_canon;
    std::vector<CatalogEntry> entries;
    std::unordered_map<std::string, DecodedIcon> registered_icons;
    int pending_idx = -1;
    std::string pending_name;
    std::string last_taken_name;
    std::string empty_str;
};

CatalogState& state() {
    static CatalogState s;
    return s;
}

bool is_bootloader_id(const char* name) {
    return std::strcmp(name, "bootloader") == 0 || std::strcmp(name, "launcher") == 0;
}

void build_embedded_catalog(CatalogState& s) {
    s.host_mode = false;
    s.host_root_canon.clear();
    s.entries.clear();
    for (int i = 0; i < kEmbeddedCartCount && int(s.entries.size()) < kMaxCatalogCarts; ++i) {
        const EmbeddedCart& ec = kEmbeddedCarts[i];
        if (!ec.name) continue;
        const size_t nlen = std::strlen(ec.name);
        if (!is_safe_cart_name(ec.name, nlen)) continue;
        if (is_bootloader_id(ec.name)) continue;
        CatalogEntry e;
        e.name.assign(ec.name, nlen);
        e.title = format_title(e.name);
        e.from_host = false;
        e.embedded_index = i;
        if (ec.icon && ec.icon_len > 0) {
            DecodedIcon dec;
            if (decode_bmp_to_palette(ec.icon, size_t(ec.icon_len), dec, kMaxBmpDim)) {
                e.has_icon = true;
                e.icon = std::move(dec);
            }
        }
        auto it = s.registered_icons.find(e.name);
        if (it != s.registered_icons.end() && it->second.valid()) {
            e.has_icon = true;
            e.icon = it->second;
        }
        s.entries.push_back(std::move(e));
    }
    // Keep flagship games front-and-center in the embedded bootloader grid by placing the starter "hello" cart last.
    std::stable_partition(s.entries.begin(), s.entries.end(), [](const CatalogEntry& e) {
        return e.name != "hello";
    });
    s.initialized = true;
}

void ensure_initialized() {
    CatalogState& s = state();
    if (!s.initialized) build_embedded_catalog(s);
}

#if !defined(__EMSCRIPTEN__)
namespace fs = std::filesystem;

// Component-by-component containment check: returns true iff `child` is strictly inside `root`
// (both must already be canonical absolute paths).
bool path_strictly_within(const fs::path& root, const fs::path& child) {
    auto ri = root.begin();
    auto ci = child.begin();
    for (; ri != root.end(); ++ri, ++ci) {
        if (ci == child.end() || *ri != *ci) return false;
    }
    return ci != child.end();
}

// Same as above, allowing `child == root` as well.
bool path_within_or_equal(const fs::path& root, const fs::path& child) {
    auto ri = root.begin();
    auto ci = child.begin();
    for (; ri != root.end(); ++ri, ++ci) {
        if (ci == child.end() || *ri != *ci) return false;
    }
    return true;
}

bool read_regular_file_bounded(const fs::path& canon_path, size_t max_bytes, std::vector<uint8_t>& out) {
    std::error_code ec;
    if (!fs::is_regular_file(canon_path, ec) || ec) return false;
    const uintmax_t sz = fs::file_size(canon_path, ec);
    if (ec || sz > max_bytes) return false;
    std::ifstream f(canon_path, std::ios::binary);
    if (!f) return false;
    out.resize(size_t(sz));
    if (sz > 0) {
        f.read(reinterpret_cast<char*>(out.data()), std::streamsize(sz));
        if (!f || size_t(f.gcount()) != size_t(sz)) {
            out.clear();
            return false;
        }
    }
    return true;
}

bool try_load_host_icon(const fs::path& scope_root, const fs::path& candidate, DecodedIcon& out) {
    std::error_code ec;
    if (!fs::exists(candidate, ec) || ec) return false;
    const fs::path canon = fs::canonical(candidate, ec);
    if (ec || !path_strictly_within(scope_root, canon)) return false;
    std::vector<uint8_t> bytes;
    if (!read_regular_file_bounded(canon, kMaxBmpBytes, bytes)) return false;
    return decode_bmp_to_palette(bytes.data(), bytes.size(), out, kMaxBmpDim);
}
#endif

}  // namespace

// ------------------------------------------------------------------ validation
bool is_safe_cart_name(const char* p, size_t len) {
    if (!p || len == 0 || len > 64) return false;
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool is_safe_rel_filename(const char* p, size_t len) {
    if (!p || len == 0 || len > 128) return false;
    if ((len == 1 && p[0] == '.') || (len == 2 && p[0] == '.' && p[1] == '.')) return false;
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        if (c == 0 || c == '/' || c == '\\' || c == ':') return false;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
        if (c == '.' && i + 1 < len && p[i + 1] == '.') return false;
    }
    return true;
}

// ------------------------------------------------------------------ BMP decoder
bool decode_bmp_to_palette(const uint8_t* data, size_t len, DecodedIcon& out, int max_dim) {
    out = DecodedIcon{};
    if (!data || len < 54 || len > kMaxBmpBytes) return false;
    if (max_dim <= 0 || max_dim > kMaxBmpDim) max_dim = kMaxBmpDim;

    if (data[0] != 'B' || data[1] != 'M') return false;

    const uint32_t bf_off = rd_u32(data + 10);
    const uint32_t bi_size = rd_u32(data + 14);
    if (bi_size < 40) return false;
    if (14ull + uint64_t(bi_size) > uint64_t(len)) return false;
    if (uint64_t(bf_off) < 14ull + uint64_t(bi_size) || uint64_t(bf_off) >= uint64_t(len)) return false;

    const int32_t w_raw = rd_i32(data + 18);
    const int32_t h_raw = rd_i32(data + 22);
    const int64_t w64 = int64_t(w_raw);
    const bool top_down = h_raw < 0;
    const int64_t h64 = top_down ? -int64_t(h_raw) : int64_t(h_raw);
    if (w64 <= 0 || w64 > max_dim || h64 <= 0 || h64 > max_dim) return false;

    const uint16_t planes = rd_u16(data + 26);
    const uint16_t bpp = rd_u16(data + 28);
    const uint32_t compression = rd_u32(data + 30);
    if (planes != 1) return false;
    if (bpp != 8 && bpp != 24 && bpp != 32) return false;
    if (compression != 0) return false;   // BI_RGB only

    const uint64_t row_bytes = ((uint64_t(w64) * uint64_t(bpp) + 31ull) / 32ull) * 4ull;
    const uint64_t pixel_bytes = row_bytes * uint64_t(h64);
    if (uint64_t(bf_off) + pixel_bytes > uint64_t(len)) return false;

    const int w = int(w64);
    const int h = int(h64);
    std::vector<uint8_t> px(size_t(w) * size_t(h), 255);

    if (bpp == 8) {
        const uint32_t clr_used = rd_u32(data + 46);
        const uint32_t num_colors = (clr_used == 0) ? 256u : clr_used;
        if (num_colors == 0 || num_colors > 256u) return false;
        const uint64_t pal_off = 14ull + uint64_t(bi_size);
        if (pal_off + uint64_t(num_colors) * 4ull > uint64_t(bf_off)) return false;

        uint8_t lut[256];
        for (uint32_t i = 0; i < num_colors; ++i) {
            const uint8_t* c = data + pal_off + i * 4u;
            const uint8_t b = c[0], g = c[1], r = c[2];
            lut[i] = is_colorkey_magenta(r, g, b) ? 255 : map_rgb_to_palette(r, g, b);
        }
        for (int y = 0; y < h; ++y) {
            const int src_y = top_down ? y : (h - 1 - y);
            const uint8_t* row = data + bf_off + uint64_t(src_y) * row_bytes;
            for (int x = 0; x < w; ++x) {
                const uint8_t idx = row[x];
                if (uint32_t(idx) >= num_colors) return false;
                px[size_t(y) * size_t(w) + size_t(x)] = lut[idx];
            }
        }
    } else if (bpp == 24) {
        for (int y = 0; y < h; ++y) {
            const int src_y = top_down ? y : (h - 1 - y);
            const uint8_t* row = data + bf_off + uint64_t(src_y) * row_bytes;
            for (int x = 0; x < w; ++x) {
                const uint8_t b = row[x * 3 + 0];
                const uint8_t g = row[x * 3 + 1];
                const uint8_t r = row[x * 3 + 2];
                px[size_t(y) * size_t(w) + size_t(x)] =
                    is_colorkey_magenta(r, g, b) ? 255 : map_rgb_to_palette(r, g, b);
            }
        }
    } else {   // bpp == 32
        bool has_alpha = false;
        for (int y = 0; y < h && !has_alpha; ++y) {
            const uint8_t* row = data + bf_off + uint64_t(y) * row_bytes;
            for (int x = 0; x < w; ++x) {
                if (row[x * 4 + 3] != 0) { has_alpha = true; break; }
            }
        }
        for (int y = 0; y < h; ++y) {
            const int src_y = top_down ? y : (h - 1 - y);
            const uint8_t* row = data + bf_off + uint64_t(src_y) * row_bytes;
            for (int x = 0; x < w; ++x) {
                const uint8_t b = row[x * 4 + 0];
                const uint8_t g = row[x * 4 + 1];
                const uint8_t r = row[x * 4 + 2];
                const uint8_t a = row[x * 4 + 3];
                if (has_alpha) {
                    px[size_t(y) * size_t(w) + size_t(x)] = (a < 128) ? 255 : map_rgb_to_palette(r, g, b);
                } else {
                    px[size_t(y) * size_t(w) + size_t(x)] =
                        is_colorkey_magenta(r, g, b) ? 255 : map_rgb_to_palette(r, g, b);
                }
            }
        }
    }

    out.w = w;
    out.h = h;
    out.px = std::move(px);
    return true;
}

// ------------------------------------------------------------------ catalog API
int catalog_set_scripts_dir(const char* path) {
    CatalogState& s = state();
    s.pending_idx = -1;
    s.pending_name.clear();

    if (!path || path[0] == '\0') {
        build_embedded_catalog(s);
        return 1;
    }

#if defined(__EMSCRIPTEN__)
    (void)path;
    return 0;
#else
    std::error_code ec;
    const fs::path root = fs::canonical(fs::path(path), ec);
    if (ec || !fs::is_directory(root, ec) || ec) return 0;

    std::unordered_map<std::string, CatalogEntry> found;
    for (const fs::directory_entry& de : fs::directory_iterator(root, ec)) {
        if (ec) break;
        const std::string fname = de.path().filename().string();
        if (fname.empty() || fname[0] == '.') continue;

        std::error_code entry_ec;
        const fs::path entry_canon = fs::canonical(de.path(), entry_ec);
        if (entry_ec || !path_strictly_within(root, entry_canon)) continue;   // reject symlink escape

        if (fs::is_regular_file(entry_canon, entry_ec) && !entry_ec) {
            if (fname.size() <= 6 || fname.compare(fname.size() - 6, 6, ".ember") != 0) continue;
            const std::string stem = fname.substr(0, fname.size() - 6);
            if (!is_safe_cart_name(stem.data(), stem.size())) continue;
            if (is_bootloader_id(stem.c_str())) continue;

            CatalogEntry e;
            e.name = stem;
            e.title = format_title(stem);
            e.from_host = true;
            e.host_src_path = entry_canon.string();
            e.host_dir_path = root.string();
            e.is_dir_cart = false;

            DecodedIcon dec;
            if (try_load_host_icon(root, root / (stem + ".bmp"), dec) ||
                try_load_host_icon(root, root / stem / "icon.bmp", dec)) {
                e.has_icon = true;
                e.icon = std::move(dec);
            }
            // Flat bundled <stem>.ember takes precedence over a same-named directory cart.
            found[stem] = std::move(e);
        } else if (fs::is_directory(entry_canon, entry_ec) && !entry_ec) {
            const std::string stem = fname;
            if (!is_safe_cart_name(stem.data(), stem.size())) continue;
            if (is_bootloader_id(stem.c_str())) continue;
            if (found.count(stem) != 0) continue;

            fs::path src_cand = entry_canon / "main.ember";
            if (!fs::exists(src_cand, entry_ec) || entry_ec) {
                src_cand = entry_canon / (stem + ".ember");
                if (!fs::exists(src_cand, entry_ec) || entry_ec) continue;
            }
            const fs::path src_canon = fs::canonical(src_cand, entry_ec);
            if (entry_ec || !path_strictly_within(entry_canon, src_canon) ||
                !fs::is_regular_file(src_canon, entry_ec) || entry_ec) {
                continue;
            }

            CatalogEntry e;
            e.name = stem;
            e.title = format_title(stem);
            e.from_host = true;
            e.host_src_path = src_canon.string();
            e.host_dir_path = entry_canon.string();
            e.is_dir_cart = true;

            DecodedIcon dec;
            if (try_load_host_icon(entry_canon, entry_canon / "icon.bmp", dec) ||
                try_load_host_icon(entry_canon, entry_canon / (stem + ".bmp"), dec)) {
                e.has_icon = true;
                e.icon = std::move(dec);
            }
            found.emplace(stem, std::move(e));
        }
    }

    std::vector<CatalogEntry> list;
    list.reserve(found.size());
    for (auto& kv : found) {
        auto it = s.registered_icons.find(kv.second.name);
        if (it != s.registered_icons.end() && it->second.valid()) {
            kv.second.has_icon = true;
            kv.second.icon = it->second;
        }
        list.push_back(std::move(kv.second));
    }
    std::sort(list.begin(), list.end(), [](const CatalogEntry& a, const CatalogEntry& b) {
        return a.name < b.name;
    });
    if (int(list.size()) > kMaxCatalogCarts) list.resize(size_t(kMaxCatalogCarts));

    s.host_mode = true;
    s.host_root_canon = root.string();
    s.entries = std::move(list);
    s.initialized = true;
    return 1;
#endif
}

int catalog_count() {
    ensure_initialized();
    return int(state().entries.size());
}

const CatalogEntry* catalog_at(int idx) {
    ensure_initialized();
    const auto& entries = state().entries;
    if (idx < 0 || idx >= int(entries.size())) return nullptr;
    return &entries[size_t(idx)];
}

int catalog_find_by_name(const char* name, size_t len) {
    ensure_initialized();
    if (!is_safe_cart_name(name, len)) return -1;
    const auto& entries = state().entries;
    for (int i = 0; i < int(entries.size()); ++i) {
        if (entries[size_t(i)].name.size() == len &&
            std::memcmp(entries[size_t(i)].name.data(), name, len) == 0) {
            return i;
        }
    }
    return -1;
}

const std::string& catalog_source(int idx) {
    ensure_initialized();
    CatalogState& s = state();
    if (idx < 0 || idx >= int(s.entries.size())) return s.empty_str;
    const CatalogEntry& e = s.entries[size_t(idx)];
    if (!e.from_host) {
        if (!e.src_loaded) {
            if (e.embedded_index >= 0 && e.embedded_index < kEmbeddedCartCount) {
                const EmbeddedCart& ec = kEmbeddedCarts[e.embedded_index];
                if (ec.src && ec.len > 0) e.src_cache.assign(ec.src, size_t(ec.len));
            }
            e.src_loaded = true;
        }
        return e.src_cache;
    }
#if !defined(__EMSCRIPTEN__)
    if (!e.src_loaded) {
        std::vector<uint8_t> bytes;
        if (read_regular_file_bounded(fs::path(e.host_src_path), size_t(kMaxSourceBytes), bytes)) {
            e.src_cache.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }
        e.src_loaded = true;
    }
    return e.src_cache;
#else
    return s.empty_str;
#endif
}

int catalog_register_icon(const char* name, const uint8_t* bmp_data, size_t bmp_len) {
    ensure_initialized();
    if (!name) return 0;
    const size_t nlen = std::strlen(name);
    if (!is_safe_cart_name(name, nlen)) return 0;
    DecodedIcon dec;
    if (!decode_bmp_to_palette(bmp_data, bmp_len, dec, kMaxBmpDim)) return 0;

    CatalogState& s = state();
    std::string key(name, nlen);
    s.registered_icons[key] = dec;
    for (CatalogEntry& e : s.entries) {
        if (e.name == key) {
            e.has_icon = true;
            e.icon = dec;
        }
    }
    return 1;
}

bool catalog_read_scoped_file(int idx, const char* rel_filename, size_t len,
                              std::vector<uint8_t>& out, size_t max_bytes) {
    out.clear();
    const CatalogEntry* e = catalog_at(idx);
    if (!e) return false;
    if (!is_safe_rel_filename(rel_filename, len)) return false;
    if (max_bytes == 0 || max_bytes > size_t(kMaxSourceBytes)) max_bytes = kMaxBmpBytes;

    const std::string fname(rel_filename, len);
    if (!e->from_host) {
        if (fname == "icon.bmp" && e->embedded_index >= 0 && e->embedded_index < kEmbeddedCartCount) {
            const EmbeddedCart& ec = kEmbeddedCarts[e->embedded_index];
            if (ec.icon && ec.icon_len > 0 && size_t(ec.icon_len) <= max_bytes) {
                out.assign(ec.icon, ec.icon + ec.icon_len);
                return true;
            }
        }
        return false;
    }

#if defined(__EMSCRIPTEN__)
    return false;
#else
    // Flat carts (<scripts>/<name>.ember) are only allowed to read their own sibling <name>.bmp / <name>.ember.
    if (!e->is_dir_cart) {
        if (fname != e->name + ".bmp" && fname != e->name + ".ember") return false;
    }
    std::error_code ec;
    const fs::path scope_dir = fs::canonical(fs::path(e->host_dir_path), ec);
    if (ec) return false;
    const fs::path root_canon(state().host_root_canon);
    if (!path_within_or_equal(root_canon, scope_dir)) return false;

    const fs::path candidate = scope_dir / fname;
    const fs::path resolved = fs::canonical(candidate, ec);
    if (ec) return false;
    if (!path_strictly_within(scope_dir, resolved)) return false;
    return read_regular_file_bounded(resolved, max_bytes, out);
#endif
}

// ------------------------------------------------------------------ launch handoff
int catalog_request_launch(int idx) {
    const CatalogEntry* e = catalog_at(idx);
    if (!e) return 0;
    CatalogState& s = state();
    s.pending_idx = idx;
    s.pending_name = e->name;
    return 1;
}

int catalog_request_launch_name(const char* name, size_t len) {
    const int idx = catalog_find_by_name(name, len);
    if (idx < 0) return 0;
    return catalog_request_launch(idx);
}

void catalog_clear_pending_launch() {
    CatalogState& s = state();
    s.pending_idx = -1;
    s.pending_name.clear();
}

int catalog_has_pending_launch() {
    return state().pending_idx >= 0 ? 1 : 0;
}

int catalog_take_pending_launch(char* name_buf, int buf_cap) {
    CatalogState& s = state();
    if (s.pending_idx < 0) {
        if (name_buf && buf_cap > 0) name_buf[0] = '\0';
        return -1;
    }
    const int idx = s.pending_idx;
    s.last_taken_name = s.pending_name;
    s.pending_idx = -1;
    s.pending_name.clear();
    if (name_buf && buf_cap > 0) {
        const size_t n = std::min(s.last_taken_name.size(), size_t(buf_cap - 1));
        if (n > 0) std::memcpy(name_buf, s.last_taken_name.data(), n);
        name_buf[n] = '\0';
    }
    return idx;
}

const char* catalog_pending_launch_ptr() {
    const CatalogState& s = state();
    if (s.pending_idx >= 0) return s.pending_name.c_str();
    return s.last_taken_name.c_str();
}

int catalog_pending_launch_len() {
    const CatalogState& s = state();
    if (s.pending_idx >= 0) return int(s.pending_name.size());
    return int(s.last_taken_name.size());
}

}  // namespace ember::console
