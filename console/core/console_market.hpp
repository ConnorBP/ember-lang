// console_market.hpp - Cart Market state, FIPS 180-4 SHA-256, Ed25519 signature verification,
// dry-run compile verification gate, and bootloader-mode isolation for console/core.
#pragma once

#include "console_catalog.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace ember::console {

constexpr int kMaxMarketEntries = 256;

// Market state values returned by market_state()
constexpr int kMarketIdle = 0;
constexpr int kMarketLoading = 1;
constexpr int kMarketReady = 2;
constexpr int kMarketError = 3;
constexpr int kMarketInstalling = 4;

// Market error codes returned by market_info(-1, 1) and ec_market_verify_download()
constexpr int kMarketErrNone = 0;
constexpr int kMarketErrNetwork = 1;
constexpr int kMarketErrBadJson = 2;
constexpr int kMarketErrHashMismatch = 3;
constexpr int kMarketErrBadSig = 4;
constexpr int kMarketErrNeedsNewerRuntime = 5;
constexpr int kMarketErrAntiRollback = 6;
constexpr int kMarketErrCompileFailed = 7;
constexpr int kMarketErrStorage = 8;

struct MarketEntry {
    int kind = 0;  // 0 = game, 1 = bootloader
    std::string slug;
    std::string title;
    std::string author;
    std::string tag;
    std::string version;
    int version_code = 0;
    int min_runtime_version = 10000;
    int size_bytes = 0;
    std::string sha256_hex;
    std::string icon_sha256_hex;
    std::string pubkey_hex;
    std::string sig_hex;
    std::string meta_sig_hex;   // the second signature (over the words), kept only when it checked out; empty when the entry had none
    bool official_verified = false;
    bool words_wrong = false;   // a second signature was present and did not check out: the entry is no official release in any rule (not shown as one, not installed as one)
    bool has_icon = false;
    DecodedIcon icon;
};

// FIPS 180-4 SHA-256 helpers
void sha256_compute(const uint8_t* data, size_t len, uint8_t out[32]);
std::string sha256_hex(const uint8_t* data, size_t len);

// Canonical signing payload ("ember-market-sig-v1\n...")
std::string market_canonical_payload(int kind, const std::string& slug, const std::string& version,
                                     int version_code, int min_runtime_version,
                                     const std::string& sha256_hex, const std::string& icon_sha256_hex);

// Bootloader mode & version
void market_set_bootloader_mode(bool enabled);
bool market_is_bootloader_mode();
int market_bootloader_version_code();
void market_set_bootloader_version_code(int version_code);

// Host-side market bridge
void market_reset();
void market_set_enabled(bool enabled);
bool market_is_enabled();
void market_set_state(int state, int err_code);
int market_get_state();
int market_get_last_error();
void market_set_progress(int pct);
int market_get_progress();
void market_set_latest_runtime(int version_code);
int market_get_latest_runtime();
int market_get_last_installed_idx();
void market_clear_entries();
int market_set_dev_pubkey(const uint8_t* pub32);

// What an installed cart's record keeps of the entry it was installed from: the fields the first signature covers, the key and the signature.
struct MarketRecordClaim {
    int kind = 0;
    std::string slug, version;
    int version_code = 0;
    int min_runtime_version = 10000;
    std::string icon_sha256_hex;   // "none" when the release has no picture
    std::string pubkey_hex, sig_hex;
};
// The words the second signature covers, as kept with the record.
struct MarketRecordWords {
    std::string title, author, tag, summary, changelog, shell, meta_sig_hex;
};
// True when the first signature of the record is right for the bytes on disk (`actual_sha256_hex` is their hash) and its key is the pinned (or the test) key. The answers are
// remembered per input, so the same file is checked once.
bool market_record_signature_ok(const MarketRecordClaim& c, const std::string& actual_sha256_hex);
// How many record checks were really made (not answered from the memory of earlier ones); for tests.
int market_record_checks_made();
// True when the second signature of the record covers exactly these words (and the key is an official one).
bool market_record_words_ok(const MarketRecordClaim& c, const std::string& actual_sha256_hex, const MarketRecordWords& w);

int market_add_entry(int kind, const char* slug, const char* title, const char* author,
                     const char* tag, const char* version, int version_code,
                     int min_runtime_version, int size_bytes, const char* sha256_hex,
                     const char* icon_sha256_hex, const char* pubkey_hex, const char* sig_hex);
// The words of an entry as the server delivered them (not shortened, not defaulted) and its second signature (meta_sig_hex, over title, author, tag, summary, changelog
// and shell, made with the same key as the first). Returns 0 when there is no second signature (the entry stays as it was), 1 when it checks out against the pinned (or
// the test) key, 2 when it is present and wrong and the entry was official (it no longer is), 3 when it is present and wrong and the entry was not official anyway.
// A second signature on an entry whose key is not an official one means nothing: 0.
int market_set_entry_words(int idx, const char* title, const char* author, const char* tag, const char* summary,
                           const char* changelog, const char* shell, const char* meta_sig_hex);
int market_set_entry_icon(int idx, const uint8_t* bmp_data, size_t bmp_len);
int market_verify_download(int idx, const char* src, size_t len);

int market_entry_count();
const MarketEntry* market_entry_at(int idx);
int market_installed_status(int idx);        // 0=[GET], 1=[PLAY]/[OK], 2=[UPD]
int market_installed_version_code(int idx);  // 0 if not installed

// Bootloader cart -> host async requests
int market_request_refresh();
int market_take_refresh_request();
int market_request_install(int idx);
int market_take_install_request();
int market_request_launch(int idx);

}  // namespace ember::console
