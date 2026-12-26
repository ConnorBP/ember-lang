// console_catalog.hpp - scoped read-only cart catalog, BMP icon decoder, and cart-launch handoff.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ember::console {

constexpr int kMaxCatalogCarts = 256;
constexpr int kMaxBmpDim = 48;
constexpr size_t kMaxBmpBytes = 262144;   // 256 KiB cap for icon BMPs

// Pinned official Ember Pocket Ed25519 release public key (32 bytes, private key held offline).
inline constexpr uint8_t kOfficialReleasePubKey[32] = {
    0x2e, 0xd6, 0xaa, 0x1a, 0x25, 0xf9, 0xc5, 0x6e,
    0xac, 0x83, 0xff, 0x62, 0xda, 0x85, 0xbc, 0x54,
    0x2d, 0x29, 0x19, 0x21, 0x92, 0x9f, 0x66, 0x9b,
    0x07, 0x68, 0x52, 0x5b, 0xed, 0xd3, 0x1a, 0x56,
};

struct DecodedIcon {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> px;   // w * h palette indices (0..15) or 255 = transparent
    bool valid() const { return w > 0 && h > 0 && px.size() == size_t(w) * size_t(h); }
};

struct CatalogEntry {
    std::string name;     // cart id (e.g. "last_ember")
    std::string title;    // display title (e.g. "Last Ember")
    std::string version = "1.0.0";
    int version_code = 100;
    int min_runtime_version = 10000;
    std::string preferred_shell = "pocket";   // "pocket" or "plus"
    bool from_host = false;
    int embedded_index = -1;
    std::string host_src_path;   // canonical path to .ember file (host mode only)
    std::string host_dir_path;   // canonical scoped directory for this cart (host mode only)
    bool is_dir_cart = false;    // true if <scripts>/<name>/main.ember, false if flat <scripts>/<name>.ember
    bool market_record = false;      // host mode: <scripts>/.market_meta.json has a record for this cart (it was installed by the Market)
    bool market_official = false;    // ... and that record says official
    mutable bool src_loaded = false;
    mutable std::string src_cache;
    bool has_icon = false;
    DecodedIcon icon;
};

struct CartHeaderMeta {
    std::string version;
    int version_code = 0;
    int min_runtime_version = 0;
    std::string preferred_shell;   // "pocket" or "plus", empty if omitted/invalid
};

// Scans the first 32 lines of Ember source for // @cart.version:, // @cart.version_code:, // @cart.min_runtime_version:, // @cart.shell:.
CartHeaderMeta parse_cart_header_meta(const char* src, size_t len);

// Validates a cart identifier (strictly [A-Za-z0-9_-], 1..64 bytes, no NUL/slashes/dots).
bool is_safe_cart_name(const char* p, size_t len);

// Validates a single scoped filename (strictly [A-Za-z0-9._-], 1..128 bytes, no NUL, '/', '\', ':', or "..").
bool is_safe_rel_filename(const char* p, size_t len);

// Decodes an uncompressed 8-bit, 24-bit, or 32-bit BMP into Ember Pocket palette indices (0..15, 255=transparent).
// Strict bounds and overflow checks; returns false on any malformed, truncated, compressed, or oversized input.
bool decode_bmp_to_palette(const uint8_t* data, size_t len, DecodedIcon& out, int max_dim = kMaxBmpDim);

// Catalog management (active catalog is either host scripts dir or embedded carts excluding "bootloader").
int catalog_set_scripts_dir(const char* path);
int catalog_count();
const CatalogEntry* catalog_at(int idx);
int catalog_find_by_name(const char* name, size_t len);
const std::string& catalog_source(int idx);
int catalog_register_icon(const char* name, const uint8_t* bmp_data, size_t bmp_len);
int catalog_upsert_cart(const char* name, const char* title, const char* src, size_t src_len,
                        int version_code, const uint8_t* icon_bmp, size_t icon_len);
int catalog_cart_version_code(int idx);
bool catalog_is_builtin_cart(const char* name, size_t len);
bool catalog_builtin_baseline(const char* name, size_t len,
                              const char** out_src, size_t* out_src_len, int* out_version_code);
// A shipped game whose text is not in the program (the web module: the page fetches it) has its baseline hash given by the page, from the list that
// it checks the fetched texts against. Set: only for such a game, 64 lower case hex digits. Get: the hash of the baseline text, from the embedded text
// or from what was set; false when there is none.
bool catalog_set_baseline_sha(const char* name, size_t len, const char* sha_hex);
bool catalog_baseline_sha(const char* name, size_t len, std::string& out_hex);

// Scoped read-only file read confined strictly to catalog entry `idx`'s directory.
bool catalog_read_scoped_file(int idx, const char* rel_filename, size_t len,
                              std::vector<uint8_t>& out, size_t max_bytes = kMaxBmpBytes);

// Pending cart-launch handoff state.
int catalog_request_launch(int idx);
int catalog_request_launch_name(const char* name, size_t len);
void catalog_clear_pending_launch();
int catalog_has_pending_launch();
int catalog_take_pending_launch(char* name_buf, int buf_cap);
const char* catalog_pending_launch_ptr();
int catalog_pending_launch_len();

}  // namespace ember::console
