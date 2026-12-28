// console_catalog.cpp - scoped read-only cart catalog, BMP icon decoder, and cart-launch handoff.
#include "console_catalog.hpp"
#include "console_carts.hpp"
#include "console_internal.hpp"
#include "console_market.hpp"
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
        e.version = "1.0.0";
        e.version_code = 100;
        e.min_runtime_version = 10000;
        e.preferred_shell = "pocket";
        if (ec.src && ec.len > 0) {
            const CartHeaderMeta hm = parse_cart_header_meta(ec.src, size_t(ec.len));
            if (!hm.version.empty()) e.version = hm.version;
            if (hm.version_code > 0) e.version_code = hm.version_code;
            if (hm.min_runtime_version > 0) e.min_runtime_version = hm.min_runtime_version;
            if (!hm.preferred_shell.empty()) e.preferred_shell = hm.preferred_shell;
        }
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

// .market_meta.json is one object of slug -> record, each record an object. These helpers read exactly that shape: a name counts only as a key at its
// own depth (never inside a text or a deeper object), so the record of one game cannot be made out of the text of another.
struct JsonSpan { size_t b = std::string::npos, e = std::string::npos; bool ok() const { return b != std::string::npos; } };
void json_ws(const std::string& j, size_t& p) { while (p < j.size() && (j[p] == ' ' || j[p] == '\t' || j[p] == '\n' || j[p] == '\r')) ++p; }
bool json_skip_string(const std::string& j, size_t& p) {   // p at the opening quote; after the closing one
    if (p >= j.size() || j[p] != '"') return false;
    for (++p; p < j.size(); ++p) {
        if (j[p] == '\\') { ++p; continue; }
        if (j[p] == '"') { ++p; return true; }
    }
    return false;
}
bool json_skip_value(const std::string& j, size_t& p) {   // one value of any kind; false when it is cut off or nested too deep
    json_ws(j, p);
    if (p >= j.size()) return false;
    int depth = 0;
    do {
        json_ws(j, p);
        if (p >= j.size()) return false;
        const char c = j[p];
        if (c == '"') { if (!json_skip_string(j, p)) return false; }
        else if (c == '{' || c == '[') { if (++depth > 32) return false; ++p; }
        else if (c == '}' || c == ']') { if (depth == 0) return false; --depth; ++p; }
        else if (c == ',' || c == ':') ++p;
        else { while (p < j.size() && !std::strchr(" \t\r\n,:{}[]\"", j[p])) ++p; }
    } while (depth > 0);
    return true;
}
// The value of member `key` of the object that starts at `obj.b`; not ok when there is none.
JsonSpan json_member(const std::string& j, const JsonSpan& obj, const std::string& key) {
    JsonSpan none;
    size_t p = obj.b;
    if (!obj.ok() || p >= j.size() || j[p] != '{') return none;
    ++p;
    for (;;) {
        json_ws(j, p);
        if (p >= j.size() || j[p] == '}') return none;
        if (j[p] == ',') { ++p; continue; }
        const size_t ks = p;
        if (!json_skip_string(j, p)) return none;
        const bool same = j.compare(ks, p - ks, "\"" + key + "\"") == 0;
        json_ws(j, p);
        if (p >= j.size() || j[p] != ':') return none;
        ++p;
        json_ws(j, p);
        JsonSpan v; v.b = p;
        if (!json_skip_value(j, p)) return none;
        v.e = p;
        if (same) return v;
    }
}
JsonSpan json_root(const std::string& j) {
    size_t p = 0;
    if (j.compare(0, 3, "\xEF\xBB\xBF") == 0) p = 3;
    json_ws(j, p);
    JsonSpan r;
    if (p < j.size() && j[p] == '{') r.b = p;
    return r;
}
JsonSpan meta_record_of(const std::string& json, const std::string& slug) {
    JsonSpan rec = json_member(json, json_root(json), slug);
    if (rec.ok() && json[rec.b] != '{') return JsonSpan();
    return rec;
}

// Parse optional version_code for `slug` from <scripts>/.market_meta.json.
int read_meta_version_code_from_json(const std::string& json, const std::string& slug) {
    const JsonSpan vc = json_member(json, meta_record_of(json, slug), "version_code");
    if (!vc.ok()) return 0;
    size_t p = vc.b;
    int val = 0;
    while (p < vc.e && json[p] >= '0' && json[p] <= '9') {
        if (val > 200000000) return 0;
        val = val * 10 + (json[p] - '0');
        ++p;
    }
    return val;
}

// The record of `slug` in .market_meta.json: whether there is one, and whether it says official.
void read_meta_record(const std::string& json, const std::string& slug, bool* has, bool* official) {
    *has = false;
    *official = false;
    const JsonSpan rec = meta_record_of(json, slug);
    if (!rec.ok()) return;
    *has = true;
    const JsonSpan o = json_member(json, rec, "official");
    *official = o.ok() && json.compare(o.b, 4, "true") == 0 && o.e - o.b == 4;
}

void populate_host_version(const fs::path& src_canon, const std::string& market_meta_json, CatalogEntry& e) {
    e.version = "1.0.0";
    int builtin_vc = 0;
    if (catalog_builtin_baseline(e.name.c_str(), e.name.size(), nullptr, nullptr, &builtin_vc)) {
        e.version_code = builtin_vc;
    } else {
        e.version_code = 1;
    }
    e.min_runtime_version = 10000;
    e.preferred_shell = "pocket";
    // Read first 4096 bytes of source to parse // @cart.* headers without loading full source eagerly.
    std::ifstream f(src_canon, std::ios::binary);
    if (f) {
        char head[4096];
        f.read(head, sizeof head);
        const std::streamsize got = f.gcount();
        if (got > 0) {
            const CartHeaderMeta hm = parse_cart_header_meta(head, size_t(got));
            if (!hm.version.empty()) e.version = hm.version;
            if (hm.version_code > 0) e.version_code = hm.version_code;
            if (hm.min_runtime_version > 0) e.min_runtime_version = hm.min_runtime_version;
            if (!hm.preferred_shell.empty()) e.preferred_shell = hm.preferred_shell;
        }
    }
    if (!market_meta_json.empty()) {
        const int mv = read_meta_version_code_from_json(market_meta_json, e.name);
        if (mv > e.version_code) e.version_code = mv;
        read_meta_record(market_meta_json, e.name, &e.market_record, &e.market_official);
    }
}
#endif

}  // namespace

// ------------------------------------------------------------------ @cart.* header parser
CartHeaderMeta parse_cart_header_meta(const char* src, size_t len) {
    CartHeaderMeta out;
    if (!src || len == 0) return out;
    size_t pos = 0;
    int line_no = 0;
    while (pos < len && line_no < 32) {
        size_t eol = pos;
        while (eol < len && src[eol] != '\n' && src[eol] != '\r') ++eol;
        size_t p = pos;
        while (p < eol && (src[p] == ' ' || src[p] == '\t')) ++p;
        if (p + 8 < eol && src[p] == '/' && src[p + 1] == '/') {
            p += 2;
            while (p < eol && (src[p] == ' ' || src[p] == '\t')) ++p;
            if (p + 6 < eol && std::memcmp(src + p, "@cart.", 6) == 0) {
                p += 6;
                size_t kstart = p;
                while (p < eol && src[p] != ':' && src[p] != ' ' && src[p] != '\t') ++p;
                const std::string key(src + kstart, p - kstart);
                while (p < eol && (src[p] == ' ' || src[p] == '\t')) ++p;
                if (p < eol && src[p] == ':') {
                    ++p;
                    while (p < eol && (src[p] == ' ' || src[p] == '\t')) ++p;
                    size_t vend = eol;
                    while (vend > p && (src[vend - 1] == ' ' || src[vend - 1] == '\t')) --vend;
                    const std::string val(src + p, vend - p);
                    if (key == "version" && val.size() <= 16) {
                        out.version = val;
                    } else if (key == "shell") {
                        std::string lower;
                        lower.reserve(val.size());
                        for (char c : val) {
                            lower.push_back(char(std::tolower(static_cast<unsigned char>(c))));
                        }
                        if (lower == "pocket" || lower == "plus") {
                            out.preferred_shell = lower;
                        }
                    } else if (key == "version_code" || key == "min_runtime_version") {
                        int v = 0;
                        bool ok = !val.empty();
                        for (char c : val) {
                            if (c < '0' || c > '9' || v > 200000000) { ok = false; break; }
                            v = v * 10 + (c - '0');
                        }
                        if (ok && v > 0) {
                            if (key == "version_code") out.version_code = v;
                            else out.min_runtime_version = v;
                        }
                    }
                }
            }
        }
        pos = eol;
        if (pos < len && src[pos] == '\r') ++pos;
        if (pos < len && src[pos] == '\n') ++pos;
        ++line_no;
    }
    return out;
}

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

    std::string market_meta_json;
    {
        std::vector<uint8_t> mb;
        const fs::path mp = root / ".market_meta.json";
        std::error_code mec;
        if (fs::exists(mp, mec) && !mec) {
            const fs::path mc = fs::canonical(mp, mec);
            if (!mec && path_strictly_within(root, mc) && read_regular_file_bounded(mc, 262144, mb)) {
                market_meta_json.assign(reinterpret_cast<const char*>(mb.data()), mb.size());
            }
        }
    }

    std::unordered_map<std::string, CatalogEntry> found;
    // Step with increment(ec): a read error part-way through the folder (a failing card) ends the walk
    // and keeps what was found, where the range-for form would throw out of the program.
    for (fs::directory_iterator dit(root, ec), dend; !ec && dit != dend; dit.increment(ec)) {
        const fs::directory_entry& de = *dit;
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
            populate_host_version(entry_canon, market_meta_json, e);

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
            populate_host_version(src_canon, market_meta_json, e);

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
                if (ec.src && ec.len > 0 && ec.full_len == 0) e.src_cache.assign(ec.src, size_t(ec.len));   // a text kept outside the program is not here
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

int catalog_upsert_cart(const char* name, const char* title, const char* src, size_t src_len,
                        int version_code, const uint8_t* icon_bmp, size_t icon_len) {
    ensure_initialized();
    if (!name || !src || src_len == 0 || src_len > size_t(kMaxSourceBytes)) return 0;
    const size_t nlen = std::strlen(name);
    if (!is_safe_cart_name(name, nlen)) return 0;
    if (is_bootloader_id(name)) return 0;

    DecodedIcon dec;
    bool has_dec = false;
    if (icon_bmp && icon_len > 0) {
        if (decode_bmp_to_palette(icon_bmp, icon_len, dec, kMaxBmpDim)) {
            has_dec = true;
        }
    }

    CatalogState& s = state();
    std::string key(name, nlen);
    std::string ttl = (title && title[0] != '\0') ? std::string(title) : format_title(key);
    const CartHeaderMeta hm = parse_cart_header_meta(src, src_len);
    const int vc = version_code > 0 ? version_code : (hm.version_code > 0 ? hm.version_code : 1);

    if (has_dec) {
        s.registered_icons[key] = dec;
    }

    for (CatalogEntry& e : s.entries) {
        if (e.name == key) {
            e.title = ttl;
            e.from_host = false;
            e.embedded_index = -1;
            e.src_cache.assign(src, src_len);
            e.src_loaded = true;
            e.version = hm.version.empty() ? "1.0.0" : hm.version;
            e.version_code = vc;
            if (hm.min_runtime_version > 0) e.min_runtime_version = hm.min_runtime_version;
            e.preferred_shell = hm.preferred_shell.empty() ? "pocket" : hm.preferred_shell;
            if (has_dec) {
                e.has_icon = true;
                e.icon = dec;
            }
            return 1;
        }
    }

    if (int(s.entries.size()) >= kMaxCatalogCarts) return 0;
    CatalogEntry e;
    e.name = key;
    e.title = ttl;
    e.from_host = false;
    e.embedded_index = -1;
    e.src_cache.assign(src, src_len);
    e.src_loaded = true;
    e.version = hm.version.empty() ? "1.0.0" : hm.version;
    e.version_code = vc;
    e.min_runtime_version = hm.min_runtime_version > 0 ? hm.min_runtime_version : 10000;
    e.preferred_shell = hm.preferred_shell.empty() ? "pocket" : hm.preferred_shell;
    if (has_dec) {
        e.has_icon = true;
        e.icon = std::move(dec);
    } else {
        auto it = s.registered_icons.find(key);
        if (it != s.registered_icons.end() && it->second.valid()) {
            e.has_icon = true;
            e.icon = it->second;
        }
    }
    s.entries.push_back(std::move(e));
    return 1;
}

int catalog_cart_version_code(int idx) {
    const CatalogEntry* e = catalog_at(idx);
    return e ? e->version_code : 0;
}

bool catalog_builtin_baseline(const char* name, size_t len,
                              const char** out_src, size_t* out_src_len, int* out_version_code) {
    if (!name || len == 0) return false;
    for (int i = 0; i < kEmbeddedCartCount; ++i) {
        const EmbeddedCart& ec = kEmbeddedCarts[i];
        if (!ec.name || is_bootloader_id(ec.name)) continue;
        if (std::strlen(ec.name) == len && std::memcmp(ec.name, name, len) == 0) {
            int vc = 100;
            if (ec.src && ec.len > 0) {
                const CartHeaderMeta hm = parse_cart_header_meta(ec.src, size_t(ec.len));
                if (hm.version_code > 0) vc = hm.version_code;
            }
            const bool whole = ec.full_len == 0;   // only the head of the text is here otherwise: no baseline to hash
            if (out_src) *out_src = whole ? ec.src : nullptr;
            if (out_src_len) *out_src_len = whole && ec.len > 0 ? size_t(ec.len) : 0;
            if (out_version_code) *out_version_code = vc;
            return true;
        }
    }
    return false;
}

namespace {
std::unordered_map<std::string, std::string>& baseline_shas() {
    static std::unordered_map<std::string, std::string> m;
    return m;
}
}  // namespace

bool catalog_set_baseline_sha(const char* name, size_t len, const char* sha_hex) {
    if (!name || len == 0 || !sha_hex) return false;
    if (std::strlen(sha_hex) != 64) return false;
    for (int i = 0; i < 64; ++i) {
        const char c = sha_hex[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    for (int i = 0; i < kEmbeddedCartCount; ++i) {
        const EmbeddedCart& ec = kEmbeddedCarts[i];
        if (!ec.name || is_bootloader_id(ec.name) || ec.full_len == 0) continue;   // only a text that is kept outside the program
        if (std::strlen(ec.name) == len && std::memcmp(ec.name, name, len) == 0) {
            baseline_shas()[std::string(name, len)] = std::string(sha_hex, 64);
            return true;
        }
    }
    return false;
}

bool catalog_baseline_sha(const char* name, size_t len, std::string& out_hex) {
    const char* src = nullptr;
    size_t slen = 0;
    if (!catalog_builtin_baseline(name, len, &src, &slen, nullptr)) return false;
    if (src && slen > 0) {
        out_hex = sha256_hex(reinterpret_cast<const uint8_t*>(src), slen);
        return true;
    }
    auto it = baseline_shas().find(std::string(name, len));
    if (it == baseline_shas().end()) return false;
    out_hex = it->second;
    return true;
}

bool catalog_is_builtin_cart(const char* name, size_t len) {
    return catalog_builtin_baseline(name, len, nullptr, nullptr, nullptr);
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
