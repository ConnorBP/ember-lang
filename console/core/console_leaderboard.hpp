// console_leaderboard.hpp - Global leaderboard state, strict character-limited player ID
// validation, market-synced cart gate, and async host bridge for console/core.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace ember::console {

constexpr int kLbMaxEntries = 50;
constexpr int kLbMinTagLen = 3;
constexpr int kLbMaxTagLen = 8;
constexpr int kLbMaxBoardLen = 16;
constexpr int64_t kLbMinScore = -2000000000LL;
constexpr int64_t kLbMaxScore = 2000000000LL;

// Leaderboard status values returned by lb_status()
constexpr int kLbStatusIdle = 0;
constexpr int kLbStatusBusy = 1;
constexpr int kLbStatusReady = 2;
constexpr int kLbStatusError = 3;

// Pending host request kinds returned by ec_lb_take_request()
constexpr int kLbReqNone = 0;
constexpr int kLbReqFetch = 1;
constexpr int kLbReqSubmit = 2;

struct LbEntry {
    int rank = 0;
    std::string tag;   // 3..8 uppercase ASCII [A-Z0-9_-]
    int64_t score = 0;
};

struct LbPendingRequest {
    int type = kLbReqNone;
    std::string slug;
    std::string board;
    std::string tag;
    int64_t score = 0;
    std::string cart_sha256;
    int version_code = 0;
};

// Pure strict ASCII validators (shared by natives, ABI, and unit tests).
// Player ID: 3..8 chars, auto-uppercased [A-Z0-9_-]; rejects any other byte.
bool lb_validate_and_normalize_tag(const char* p, size_t len, std::string& out);
// Board ID: 1..16 chars, strictly lowercase [a-z0-9_-].
bool lb_is_valid_board(const char* p, size_t len);
// Market game slug: 1..32 chars, ^[a-z][a-z0-9_-]{0,31}$, excluding bootloader slugs.
bool lb_is_valid_game_slug(const char* p, size_t len);
// Score: bounded integer [-2000000000, 2000000000].
bool lb_is_valid_score(int64_t score);

// Host-side bridge
void lb_reset();
void lb_set_enabled(bool enabled);
bool lb_is_enabled();
int lb_set_cart(const char* slug, const char* cart_sha256, int version_code);
void lb_clear_cart();
const std::string& lb_active_slug();
bool lb_is_available();   // true iff host enabled && linked market game slug && !bootloader_mode

void lb_set_status(int status);
int lb_get_status();
void lb_set_my_rank(int rank);
int lb_get_my_rank();
void lb_clear_entries();
int lb_add_entry(int rank, const char* tag, int64_t score);

int lb_entry_count();
const LbEntry* lb_entry_at(int idx);

// Cart-side requests
int lb_set_board(const char* p, size_t len);
const std::string& lb_active_board();
int lb_request_fetch(const char* board_p, size_t board_len);
int lb_request_submit(const char* tag_p, size_t tag_len, int64_t score);

// Host-side request polling
int lb_take_request();
const LbPendingRequest& lb_last_taken_request();

}  // namespace ember::console
