// console_market.cpp - Cart Market state, FIPS 180-4 SHA-256, RFC 8032 Ed25519 verification,
// dry-run compile check, and bootloader isolation for console/core.
#include "console_market.hpp"
#include "console_carts.hpp"
#include "console_internal.hpp"
#include "ed25519_ember.hpp"
#include "ember_console.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

namespace ember::console {

namespace {

// ------------------------------------------------------------------ FIPS 180-4 SHA-256
constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

inline uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

struct Sha256Ctx {
    uint32_t h[8];
    uint64_t total_len;
    uint8_t buf[64];
    size_t buf_len;

    void init() {
        h[0] = 0x6a09e667u; h[1] = 0xbb67ae85u; h[2] = 0x3c6ef372u; h[3] = 0xa54ff53au;
        h[4] = 0x510e527fu; h[5] = 0x9b05688cu; h[6] = 0x1f83d9abu; h[7] = 0x5be0cd19u;
        total_len = 0;
        buf_len = 0;
    }

    void compress(const uint8_t block[64]) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(block[i * 4 + 0]) << 24) | (uint32_t(block[i * 4 + 1]) << 16) |
                   (uint32_t(block[i * 4 + 2]) << 8) | uint32_t(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + S1 + ch + kSha256K[i] + w[i];
            const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;
            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    void update(const uint8_t* data, size_t len) {
        if (!data || len == 0) return;
        total_len += len;
        size_t off = 0;
        if (buf_len > 0) {
            const size_t take = std::min(len, 64 - buf_len);
            std::memcpy(buf + buf_len, data, take);
            buf_len += take;
            off += take;
            if (buf_len == 64) {
                compress(buf);
                buf_len = 0;
            }
        }
        while (off + 64 <= len) {
            compress(data + off);
            off += 64;
        }
        if (off < len) {
            buf_len = len - off;
            std::memcpy(buf, data + off, buf_len);
        }
    }

    void finish(uint8_t out[32]) {
        const uint64_t bits = total_len * 8ull;
        buf[buf_len++] = 0x80u;
        if (buf_len > 56) {
            std::memset(buf + buf_len, 0, 64 - buf_len);
            compress(buf);
            buf_len = 0;
        }
        std::memset(buf + buf_len, 0, 56 - buf_len);
        for (int i = 0; i < 8; ++i) {
            buf[56 + i] = uint8_t((bits >> (56 - i * 8)) & 0xFFu);
        }
        compress(buf);
        for (int i = 0; i < 8; ++i) {
            out[i * 4 + 0] = uint8_t((h[i] >> 24) & 0xFFu);
            out[i * 4 + 1] = uint8_t((h[i] >> 16) & 0xFFu);
            out[i * 4 + 2] = uint8_t((h[i] >> 8) & 0xFFu);
            out[i * 4 + 3] = uint8_t(h[i] & 0xFFu);
        }
    }
};

// ------------------------------------------------------------------ hex & validation helpers
int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool parse_hex_bytes(const std::string& hex, uint8_t* out, size_t nbytes) {
    if (hex.size() != nbytes * 2) return false;
    for (size_t i = 0; i < nbytes; ++i) {
        const int hi = hex_nibble(hex[i * 2 + 0]);
        const int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = uint8_t((hi << 4) | lo);
    }
    return true;
}

bool ct_equal(const uint8_t* a, const uint8_t* b, size_t len) {
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= uint8_t(a[i] ^ b[i]);
    return diff == 0;
}

bool ct_equal_str(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    return ct_equal(reinterpret_cast<const uint8_t*>(a.data()),
                    reinterpret_cast<const uint8_t*>(b.data()), a.size());
}

bool is_valid_market_slug(const std::string& s) {
    if (s.empty() || s.size() > 32) return false;
    if (!(s[0] >= 'a' && s[0] <= 'z')) return false;
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

std::string sanitize_ascii(const char* s, size_t max_len) {
    if (!s) return {};
    std::string out;
    for (size_t i = 0; s[i] != '\0' && out.size() < max_len; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c >= 0x20 && c <= 0x7E) out.push_back(char(c));
    }
    return out;
}

int detect_embedded_bootloader_version_code() {
    for (int i = 0; i < kEmbeddedCartCount; ++i) {
        const EmbeddedCart& ec = kEmbeddedCarts[i];
        if (!ec.name) continue;
        if (std::strcmp(ec.name, "launcher") == 0 || std::strcmp(ec.name, "bootloader") == 0) {
            if (ec.src && ec.len > 0) {
                const CartHeaderMeta hm = parse_cart_header_meta(ec.src, size_t(ec.len));
                if (hm.version_code > 0) return hm.version_code;
            }
            return 120;
        }
    }
    return 120;
}

struct MarketState {
    bool bootloader_mode = false;
    int bootloader_version_code = 0;
    bool bootloader_version_init = false;
    bool host_enabled = false;
    int state = kMarketIdle;
    int last_error = kMarketErrNone;
    int progress = 0;
    int latest_runtime_version = kRuntimeVersion;
    int last_installed_idx = -1;
    bool refresh_requested = false;
    int install_requested_idx = -1;
    bool has_dev_pubkey = false;
    ember::ed25519::PubKey dev_pubkey{};
    std::vector<MarketEntry> entries;
};

MarketState& mstate() {
    static MarketState s;
    if (!s.bootloader_version_init) {
        s.bootloader_version_code = detect_embedded_bootloader_version_code();
        s.bootloader_version_init = true;
    }
    return s;
}

bool verify_official_signature(const MarketState& s, const MarketEntry& e, const std::string& actual_sha256) {
    if (e.words_wrong) return false;
    if (e.pubkey_hex.size() != 64 || e.sig_hex.size() != 128) return false;
    ember::ed25519::PubKey pub{};
    ember::ed25519::Sig sig{};
    if (!parse_hex_bytes(e.pubkey_hex, pub.data(), 32)) return false;
    if (!parse_hex_bytes(e.sig_hex, sig.data(), 64)) return false;

    const bool is_pinned = ct_equal(pub.data(), kOfficialReleasePubKey, 32);
    const bool is_dev = s.has_dev_pubkey && ct_equal(pub.data(), s.dev_pubkey.data(), 32);
    if (!is_pinned && !is_dev) return false;

    const std::string payload = market_canonical_payload(
        e.kind, e.slug, e.version, e.version_code, e.min_runtime_version,
        actual_sha256, e.icon_sha256_hex.empty() ? "none" : e.icon_sha256_hex);

    return ember::ed25519::verify(
        sig, reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), pub);
}

// The payload of the second signature, the same text as metaPayload() in tools/market/crypto.cjs: the first payload and the words, each quoted as a JSON string. Words are
// printable ASCII (the Market refuses anything else), so only the quote and the backslash need an escape; any other byte is a word the signature cannot be for.
bool market_quote(const char* s, std::string* out) {
    out->push_back('"');
    for (const char* p = s ? s : ""; *p; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || c > 0x7E) return false;
        if (c == '"' || c == '\\') out->push_back('\\');
        out->push_back(char(c));
    }
    out->push_back('"');
    return true;
}

// The pinned (or test) key of the entry, when it is one of those; false for any other key.
bool official_key_of(const MarketState& s, const MarketEntry& e, ember::ed25519::PubKey* pub) {
    if (e.pubkey_hex.size() != 64 || !parse_hex_bytes(e.pubkey_hex, pub->data(), 32)) return false;
    return ct_equal(pub->data(), kOfficialReleasePubKey, 32) || (s.has_dev_pubkey && ct_equal(pub->data(), s.dev_pubkey.data(), 32));
}

// The second signature of an entry over its words: true when it checks out against `pub` (the entry's own key, already known to be an official one).
bool meta_signature_good(const MarketEntry& e, const ember::ed25519::PubKey& pub, const char* title, const char* author, const char* tag, const char* summary,
                         const char* changelog, const char* shell, const char* meta_sig_hex) {
    ember::ed25519::Sig sig{};
    if (!meta_sig_hex || std::strlen(meta_sig_hex) != 128 || !parse_hex_bytes(meta_sig_hex, sig.data(), 64)) return false;
    std::string p = "ember-market-meta-v1\n" + market_canonical_payload(e.kind, e.slug, e.version, e.version_code, e.min_runtime_version, e.sha256_hex,
                                                                        e.icon_sha256_hex.empty() ? "none" : e.icon_sha256_hex);
    p += "title:";
    bool good = market_quote(title, &p);
    p += "\nauthor:";
    good = good && market_quote(author, &p);
    p += "\ntag:";
    good = good && market_quote(tag ? tag : (e.kind == 1 ? "SYSTEM" : "GAME"), &p);
    p += "\nsummary:";
    good = good && market_quote(summary, &p);
    p += "\nchangelog:";
    good = good && market_quote(changelog, &p);
    p += "\nshell:";
    if (shell && *shell && std::strcmp(shell, "plus") != 0 && std::strcmp(shell, "pocket") != 0) return false;   // an unknown shell is no entry of ours, not "pocket"
    p += (shell && std::strcmp(shell, "plus") == 0) ? "plus\n" : "pocket\n";
    return good && ember::ed25519::verify(sig, reinterpret_cast<const uint8_t*>(p.data()), p.size(), pub);
}

// The cart already on disk under this entry's slug in host mode (not a built-in), or null. A file the Market did not put there
// (no record) is the user's own: no entry may replace it. An official install is replaced only by an official, newer entry.
const CatalogEntry* installed_host_cart(const MarketEntry& e) {
    if (e.kind != 0) return nullptr;
    const int cidx = catalog_find_by_name(e.slug.c_str(), e.slug.size());
    const CatalogEntry* ce = cidx >= 0 ? catalog_at(cidx) : nullptr;
    return (ce && ce->from_host) ? ce : nullptr;
}

}  // namespace

// ------------------------------------------------------------------ SHA-256 public helpers
void sha256_compute(const uint8_t* data, size_t len, uint8_t out[32]) {
    Sha256Ctx ctx;
    ctx.init();
    ctx.update(data, len);
    ctx.finish(out);
}

std::string sha256_hex(const uint8_t* data, size_t len) {
    static constexpr char kHex[16] = {'0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'};
    uint8_t digest[32];
    sha256_compute(data, len, digest);
    std::string out;
    out.resize(64);
    for (int i = 0; i < 32; ++i) {
        out[size_t(i * 2 + 0)] = kHex[(digest[i] >> 4) & 0xFu];
        out[size_t(i * 2 + 1)] = kHex[digest[i] & 0xFu];
    }
    return out;
}

std::string market_canonical_payload(int kind, const std::string& slug, const std::string& version,
                                     int version_code, int min_runtime_version,
                                     const std::string& sha256_str, const std::string& icon_sha256_str) {
    const std::string icon_h = icon_sha256_str.empty() ? "none" : icon_sha256_str;
    std::string p;
    p.reserve(256);
    p += "ember-market-sig-v1\n";
    p += "kind:";
    p += (kind == 1 ? "bootloader" : "game");
    p += "\nslug:";
    p += slug;
    p += "\nversion:";
    p += version;
    p += "\nversion_code:";
    p += std::to_string(version_code);
    p += "\nmin_runtime_version:";
    p += std::to_string(min_runtime_version);
    p += "\nsha256:";
    p += sha256_str;
    p += "\nicon_sha256:";
    p += icon_h;
    p += "\n";
    return p;
}

// ------------------------------------------------------------------ bootloader mode & state
void market_set_bootloader_mode(bool enabled) {
    MarketState& s = mstate();
    s.bootloader_mode = enabled;
    if (!enabled) {
        s.refresh_requested = false;
        s.install_requested_idx = -1;
    }
}

bool market_is_bootloader_mode() {
    return mstate().bootloader_mode;
}

int market_bootloader_version_code() {
    return mstate().bootloader_version_code;
}

void market_set_bootloader_version_code(int version_code) {
    if (version_code > 0) {
        mstate().bootloader_version_code = version_code;
    }
}

void market_reset() {
    MarketState& s = mstate();
    s.state = kMarketIdle;
    s.last_error = kMarketErrNone;
    s.progress = 0;
    s.latest_runtime_version = kRuntimeVersion;
    s.last_installed_idx = -1;
    s.refresh_requested = false;
    s.install_requested_idx = -1;
    s.entries.clear();
}

void market_set_enabled(bool enabled) {
    mstate().host_enabled = enabled;
}

bool market_is_enabled() {
    return mstate().host_enabled;
}

void market_set_state(int state, int err_code) {
    MarketState& s = mstate();
    if (state < kMarketIdle || state > kMarketInstalling) state = kMarketError;
    s.state = state;
    s.last_error = err_code;
    if (state != kMarketInstalling) s.progress = (state == kMarketReady ? 100 : 0);
}

int market_get_state() { return mstate().state; }
int market_get_last_error() { return mstate().last_error; }

void market_set_progress(int pct) {
    mstate().progress = std::clamp(pct, 0, 100);
}
int market_get_progress() { return mstate().progress; }

void market_set_latest_runtime(int version_code) {
    if (version_code > 0) mstate().latest_runtime_version = version_code;
}
int market_get_latest_runtime() { return mstate().latest_runtime_version; }
int market_get_last_installed_idx() { return mstate().last_installed_idx; }

void market_clear_entries() {
    MarketState& s = mstate();
    s.entries.clear();
    s.last_installed_idx = -1;
    s.install_requested_idx = -1;
}

int market_set_dev_pubkey(const uint8_t* pub32) {
    MarketState& s = mstate();
    if (!pub32) {
        s.has_dev_pubkey = false;
        s.dev_pubkey.fill(0);
        return 1;
    }
    std::memcpy(s.dev_pubkey.data(), pub32, 32);
    s.has_dev_pubkey = true;
    return 1;
}

int market_add_entry(int kind, const char* slug, const char* title, const char* author,
                     const char* tag, const char* version, int version_code,
                     int min_runtime_version, int size_bytes, const char* sha256_str,
                     const char* icon_sha256_str, const char* pubkey_str, const char* sig_str) {
    MarketState& s = mstate();
    if (int(s.entries.size()) >= kMaxMarketEntries) return -1;
    if (kind != 0 && kind != 1) return -1;
    if (!slug || !title || !version || !sha256_str) return -1;
    if (version_code <= 0 || min_runtime_version <= 0 || size_bytes <= 0 || size_bytes > kMaxSourceBytes) return -1;

    MarketEntry e;
    e.kind = kind;
    e.slug = slug;
    if (!is_valid_market_slug(e.slug)) return -1;
    if (kind == 1 && e.slug != "launcher") return -1;
    if (kind == 0 && (e.slug == "launcher" || e.slug == "bootloader")) return -1;

    e.title = sanitize_ascii(title, 32);
    if (e.title.empty()) return -1;
    e.author = sanitize_ascii(author ? author : "Community", 20);
    if (e.author.empty()) e.author = "Community";
    e.tag = sanitize_ascii(tag ? tag : (kind == 1 ? "SYSTEM" : "GAME"), 10);
    if (e.tag.empty()) e.tag = (kind == 1 ? "SYSTEM" : "GAME");
    e.version = sanitize_ascii(version, 16);
    if (e.version.empty()) return -1;

    e.version_code = version_code;
    e.min_runtime_version = min_runtime_version;
    e.size_bytes = size_bytes;

    e.sha256_hex = sha256_str;
    uint8_t dummy32[32];
    if (!parse_hex_bytes(e.sha256_hex, dummy32, 32)) return -1;

    if (icon_sha256_str && icon_sha256_str[0] != '\0' && std::strcmp(icon_sha256_str, "none") != 0) {
        e.icon_sha256_hex = icon_sha256_str;
        if (!parse_hex_bytes(e.icon_sha256_hex, dummy32, 32)) return -1;
    } else {
        e.icon_sha256_hex = "none";
    }

    if (pubkey_str && pubkey_str[0] != '\0') e.pubkey_hex = pubkey_str;
    if (sig_str && sig_str[0] != '\0') e.sig_hex = sig_str;

    e.official_verified = verify_official_signature(s, e, e.sha256_hex);

    // Pre-loaded official shipped carts linked in the catalog verify as official at their compiled-in baseline hash.
    if (!e.official_verified && e.kind == 0) {
        int bvc = 0;
        std::string bsha;
        if (catalog_builtin_baseline(e.slug.c_str(), e.slug.size(), nullptr, nullptr, &bvc) &&
            e.version_code == bvc && catalog_baseline_sha(e.slug.c_str(), e.slug.size(), bsha) &&
            ct_equal_str(bsha, e.sha256_hex)) {
            e.official_verified = true;
        }
    }

    // Bootloader entries MUST carry a valid official signature to enter the catalog.
    if (e.kind == 1 && !e.official_verified) return -1;

    const int idx = int(s.entries.size());
    s.entries.push_back(std::move(e));
    return idx;
}

// ---- the record of an installed cart proves itself: the same two signatures, checked again over what is on disk ----
namespace {
std::mutex g_record_mtx;
std::atomic<int> g_record_checks{0};
std::map<std::string, int> g_record_cache;   // inputs of a check -> 1 right, 0 wrong; one entry per file hash and record, so a start does not check twice

MarketEntry entry_of_claim(const MarketRecordClaim& c, const std::string& sha) {
    MarketEntry e;
    e.kind = c.kind;
    e.slug = c.slug;
    e.version = c.version;
    e.version_code = c.version_code;
    e.min_runtime_version = c.min_runtime_version;
    e.sha256_hex = sha;
    e.icon_sha256_hex = c.icon_sha256_hex.empty() ? "none" : c.icon_sha256_hex;
    e.pubkey_hex = c.pubkey_hex;
    e.sig_hex = c.sig_hex;
    return e;
}
std::string claim_key(const MarketState& s, const MarketRecordClaim& c, const std::string& sha, const std::string& words) {
    std::string k = std::to_string(c.kind) + "|" + c.slug + "|" + c.version + "|" + std::to_string(c.version_code) + "|" + std::to_string(c.min_runtime_version) + "|" + sha + "|" +
                    c.icon_sha256_hex + "|" + c.pubkey_hex + "|" + c.sig_hex + "|dev:";
    if (s.has_dev_pubkey) k.append(reinterpret_cast<const char*>(s.dev_pubkey.data()), 32);
    return k + "|" + words;
}
int cached_check(const std::string& key, int (*compute)(const void*), const void* arg) {
    {
        std::lock_guard<std::mutex> lk(g_record_mtx);
        const auto it = g_record_cache.find(key);
        if (it != g_record_cache.end()) return it->second;
    }
    const int r = compute(arg);
    ++g_record_checks;
    std::lock_guard<std::mutex> lk(g_record_mtx);
    if (g_record_cache.size() > 512) g_record_cache.clear();
    g_record_cache[key] = r;
    return r;
}
}  // namespace

int market_record_checks_made() { return g_record_checks.load(); }

bool market_record_signature_ok(const MarketRecordClaim& c, const std::string& actual_sha256_hex) {
    MarketState& s = mstate();
    struct Arg { const MarketState* s; const MarketRecordClaim* c; const std::string* sha; } a{&s, &c, &actual_sha256_hex};
    return cached_check(claim_key(s, c, actual_sha256_hex, std::string()), [](const void* p) {
        const Arg& x = *static_cast<const Arg*>(p);
        const MarketEntry e = entry_of_claim(*x.c, *x.sha);
        return verify_official_signature(*x.s, e, *x.sha) ? 1 : 0;
    }, &a) == 1;
}

bool market_record_words_ok(const MarketRecordClaim& c, const std::string& actual_sha256_hex, const MarketRecordWords& w) {
    MarketState& s = mstate();
    struct Arg { const MarketState* s; const MarketRecordClaim* c; const std::string* sha; const MarketRecordWords* w; } a{&s, &c, &actual_sha256_hex, &w};
    const std::string words = w.title + "\x1f" + w.author + "\x1f" + w.tag + "\x1f" + w.summary + "\x1f" + w.changelog + "\x1f" + w.shell + "\x1f" + w.meta_sig_hex;
    return cached_check(claim_key(s, c, actual_sha256_hex, words), [](const void* p) {
        const Arg& x = *static_cast<const Arg*>(p);
        const MarketEntry e = entry_of_claim(*x.c, *x.sha);
        ember::ed25519::PubKey pub{};
        if (!official_key_of(*x.s, e, &pub)) return 0;
        const MarketRecordWords& w2 = *x.w;
        return meta_signature_good(e, pub, w2.title.c_str(), w2.author.c_str(), w2.tag.c_str(), w2.summary.c_str(), w2.changelog.c_str(), w2.shell.c_str(), w2.meta_sig_hex.c_str()) ? 1 : 0;
    }, &a) == 1;
}

int market_set_entry_words(int idx, const char* title, const char* author, const char* tag, const char* summary,
                           const char* changelog, const char* shell, const char* meta_sig_hex) {
    MarketState& s = mstate();
    if (idx < 0 || idx >= int(s.entries.size())) return 0;
    MarketEntry& e = s.entries[size_t(idx)];
    e.meta_sig_hex.clear();
    e.words_wrong = false;
    if (!meta_sig_hex || meta_sig_hex[0] == '\0') return 0;      // none: as it was (older entries have none)
    ember::ed25519::PubKey pub{};
    if (!official_key_of(s, e, &pub)) return 0;                  // not an official key: the words are nobody's to vouch for
    const bool good = meta_signature_good(e, pub, title, author, tag, summary, changelog, shell, meta_sig_hex);
    if (good) { e.meta_sig_hex = meta_sig_hex; return 1; }
    const bool was = e.official_verified;
    e.words_wrong = true;
    e.official_verified = false;   // wins over every other way an entry got to be official
    return was ? 2 : 3;
}

int market_set_entry_icon(int idx, const uint8_t* bmp_data, size_t bmp_len) {
    MarketState& s = mstate();
    if (idx < 0 || idx >= int(s.entries.size())) return 0;
    if (!bmp_data || bmp_len < 54 || bmp_len > kMaxBmpBytes) return 0;
    MarketEntry& e = s.entries[size_t(idx)];

    if (!e.icon_sha256_hex.empty() && e.icon_sha256_hex != "none") {
        const std::string got = sha256_hex(bmp_data, bmp_len);
        if (!ct_equal_str(got, e.icon_sha256_hex)) return 0;
    }

    DecodedIcon dec;
    if (!decode_bmp_to_palette(bmp_data, bmp_len, dec, kMaxSpriteDim)) return 0;
    if (dec.w != 24 || dec.h != 24) return 0;

    e.has_icon = true;
    e.icon = std::move(dec);
    return 1;
}

int market_verify_download(int idx, const char* src, size_t len) {
    MarketState& s = mstate();
    if (idx < 0 || idx >= int(s.entries.size())) {
        s.last_error = kMarketErrBadJson;
        return kMarketErrBadJson;
    }
    const MarketEntry& e = s.entries[size_t(idx)];
    if (!src || len == 0 || len > size_t(kMaxSourceBytes)) {
        s.last_error = kMarketErrHashMismatch;
        return kMarketErrHashMismatch;
    }
    if (e.min_runtime_version > kRuntimeVersion) {
        s.last_error = kMarketErrNeedsNewerRuntime;
        return kMarketErrNeedsNewerRuntime;
    }
    for (size_t i = 0; i < len; ++i) {
        if (src[i] == '\0') {
            s.last_error = kMarketErrCompileFailed;
            return kMarketErrCompileFailed;
        }
    }

    const std::string got_sha = sha256_hex(reinterpret_cast<const uint8_t*>(src), len);
    if (!ct_equal_str(got_sha, e.sha256_hex)) {
        s.last_error = kMarketErrHashMismatch;
        return kMarketErrHashMismatch;
    }

    if (e.kind == 1) {
        if (!verify_official_signature(s, e, got_sha)) {
            s.last_error = kMarketErrBadSig;
            return kMarketErrBadSig;
        }
        if (e.version_code <= s.bootloader_version_code) {
            s.last_error = kMarketErrAntiRollback;
            return kMarketErrAntiRollback;
        }
    } else if (catalog_is_builtin_cart(e.slug.c_str(), e.slug.size())) {
        // Updates over a pre-loaded official cart MUST carry a valid official Ed25519 signature and higher version_code.
        const int cidx = catalog_find_by_name(e.slug.c_str(), e.slug.size());
        const int local_vc = cidx >= 0 ? catalog_cart_version_code(cidx) : 0;
        if (!verify_official_signature(s, e, got_sha)) {
            s.last_error = kMarketErrBadSig;
            return kMarketErrBadSig;
        }
        if (local_vc > 0 && e.version_code <= local_vc) {
            s.last_error = kMarketErrAntiRollback;
            return kMarketErrAntiRollback;
        }
    } else if (const CatalogEntry* ce = installed_host_cart(e)) {
        if (!ce->market_record) {   // a file of the user's own is in the way
            s.last_error = kMarketErrBadSig;
            return kMarketErrBadSig;
        }
        if (ce->market_official) {
            if (!verify_official_signature(s, e, got_sha)) {
                s.last_error = kMarketErrBadSig;
                return kMarketErrBadSig;
            }
            if (e.version_code <= ce->version_code) {
                s.last_error = kMarketErrAntiRollback;
                return kMarketErrAntiRollback;
            }
        } else if (e.official_verified && !verify_official_signature(s, e, got_sha)) {
            s.last_error = kMarketErrBadSig;
            return kMarketErrBadSig;
        }
    } else if (e.official_verified) {
        if (!verify_official_signature(s, e, got_sha)) {
            s.last_error = kMarketErrBadSig;
            return kMarketErrBadSig;
        }
    }

    if (!runtime_validate_source(src, len)) {
        s.last_error = kMarketErrCompileFailed;
        return kMarketErrCompileFailed;
    }

    s.last_error = kMarketErrNone;
    s.last_installed_idx = idx;
    return kMarketErrNone;
}

int market_entry_count() {
    return int(mstate().entries.size());
}

const MarketEntry* market_entry_at(int idx) {
    const MarketState& s = mstate();
    if (idx < 0 || idx >= int(s.entries.size())) return nullptr;
    return &s.entries[size_t(idx)];
}

int market_installed_version_code(int idx) {
    const MarketState& s = mstate();
    if (idx < 0 || idx >= int(s.entries.size())) return 0;
    const MarketEntry& e = s.entries[size_t(idx)];
    if (e.kind == 1) return s.bootloader_version_code;
    const int cidx = catalog_find_by_name(e.slug.c_str(), e.slug.size());
    if (cidx < 0) return 0;
    return catalog_cart_version_code(cidx);
}

int market_installed_status(int idx) {
    const MarketState& s = mstate();
    if (idx < 0 || idx >= int(s.entries.size())) return 0;
    const MarketEntry& e = s.entries[size_t(idx)];
    if (e.kind == 1) {
        return (e.version_code > s.bootloader_version_code) ? 2 : 1;
    }
    const int cidx = catalog_find_by_name(e.slug.c_str(), e.slug.size());
    if (cidx < 0) return 0;
    const int local_vc = catalog_cart_version_code(cidx);
    // Unsigned community entries must never advertise an update over a pre-loaded official cart.
    if (catalog_is_builtin_cart(e.slug.c_str(), e.slug.size()) && !e.official_verified) {
        return 1;
    }
    // Nor over a cart of the user's own, nor over an official install unless the entry is official.
    if (const CatalogEntry* ce = installed_host_cart(e)) {
        if (!ce->market_record || (ce->market_official && !e.official_verified)) return 1;
    }
    return (e.version_code > local_vc) ? 2 : 1;
}

int market_request_refresh() {
    MarketState& s = mstate();
    if (!s.bootloader_mode || !s.host_enabled) return 0;
    s.state = kMarketLoading;
    s.last_error = kMarketErrNone;
    s.progress = 0;
    s.refresh_requested = true;
    return 1;
}

int market_take_refresh_request() {
    MarketState& s = mstate();
    if (!s.refresh_requested) return 0;
    s.refresh_requested = false;
    return 1;
}

int market_request_install(int idx) {
    MarketState& s = mstate();
    if (!s.bootloader_mode || !s.host_enabled) return 0;
    if (idx < 0 || idx >= int(s.entries.size())) return 0;
    const MarketEntry& e = s.entries[size_t(idx)];
    if (e.min_runtime_version > kRuntimeVersion) {
        s.last_error = kMarketErrNeedsNewerRuntime;
        return 0;
    }
    if (e.kind == 1) {
        if (!e.official_verified) {
            s.last_error = kMarketErrBadSig;
            return 0;
        }
        if (e.version_code <= s.bootloader_version_code) {
            s.last_error = kMarketErrAntiRollback;
            return 0;
        }
    } else if (catalog_is_builtin_cart(e.slug.c_str(), e.slug.size())) {
        const int cidx = catalog_find_by_name(e.slug.c_str(), e.slug.size());
        const int local_vc = cidx >= 0 ? catalog_cart_version_code(cidx) : 0;
        if (!e.official_verified) {
            s.last_error = kMarketErrBadSig;
            return 0;
        }
        if (local_vc > 0 && e.version_code <= local_vc) {
            s.last_error = kMarketErrAntiRollback;
            return 0;
        }
    } else if (const CatalogEntry* ce = installed_host_cart(e)) {
        if (!ce->market_record || (ce->market_official && !e.official_verified)) {
            s.last_error = kMarketErrBadSig;
            return 0;
        }
        if (ce->market_official && e.version_code <= ce->version_code) {
            s.last_error = kMarketErrAntiRollback;
            return 0;
        }
    }
    s.state = kMarketInstalling;
    s.last_error = kMarketErrNone;
    s.progress = 0;
    s.install_requested_idx = idx;
    return 1;
}

int market_take_install_request() {
    MarketState& s = mstate();
    if (s.install_requested_idx < 0) return -1;
    const int idx = s.install_requested_idx;
    s.install_requested_idx = -1;
    return idx;
}

int market_request_launch(int idx) {
    MarketState& s = mstate();
    if (!s.bootloader_mode || !s.host_enabled) return 0;
    if (idx < 0 || idx >= int(s.entries.size())) return 0;
    const MarketEntry& e = s.entries[size_t(idx)];
    if (e.kind != 0) return 0;
    return catalog_request_launch_name(e.slug.c_str(), e.slug.size());
}

}  // namespace ember::console
