// console_leaderboard.cpp - Global leaderboard state, strict character-limited player ID
// validation, market-synced cart gate, and async host bridge for console/core.
#include "console_leaderboard.hpp"
#include "console_market.hpp"

#include <cstring>
#include <vector>

namespace ember::console {

namespace {

bool is_valid_sha256_hex(const char* p, size_t len) {
    if (!p || len != 64) return false;
    for (size_t i = 0; i < 64; ++i) {
        const char c = p[i];
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) return false;
    }
    return true;
}

struct LbState {
    bool host_enabled = false;
    std::string active_slug;
    std::string active_sha256;
    int active_version_code = 0;
    std::string active_board = "main";

    int status = kLbStatusIdle;
    int my_rank = 0;
    std::vector<LbEntry> entries;

    LbPendingRequest pending;
    LbPendingRequest last_taken;
};

LbState& lbstate() {
    static LbState s;
    return s;
}

}  // namespace

bool lb_validate_and_normalize_tag(const char* p, size_t len, std::string& out) {
    out.clear();
    if (!p || len < size_t(kLbMinTagLen) || len > size_t(kLbMaxTagLen)) return false;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(p[i]);
        if (c >= 'a' && c <= 'z') {
            c = static_cast<unsigned char>(c - 'a' + 'A');
        }
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            out.clear();
            return false;
        }
        out.push_back(char(c));
    }
    return true;
}

bool lb_is_valid_board(const char* p, size_t len) {
    if (!p || len == 0 || len > size_t(kLbMaxBoardLen)) return false;
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool lb_is_valid_game_slug(const char* p, size_t len) {
    if (!p || len == 0 || len > 32) return false;
    if (!(p[0] >= 'a' && p[0] <= 'z')) return false;
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    if ((len == 8 && std::memcmp(p, "launcher", 8) == 0) ||
        (len == 10 && std::memcmp(p, "bootloader", 10) == 0)) {
        return false;
    }
    return true;
}

bool lb_is_valid_score(int64_t score) {
    return score >= kLbMinScore && score <= kLbMaxScore;
}

void lb_reset() {
    LbState& s = lbstate();
    s.active_slug.clear();
    s.active_sha256.clear();
    s.active_version_code = 0;
    s.active_board = "main";
    s.status = kLbStatusIdle;
    s.my_rank = 0;
    s.entries.clear();
    s.pending = LbPendingRequest{};
    s.last_taken = LbPendingRequest{};
}

void lb_set_enabled(bool enabled) {
    LbState& s = lbstate();
    s.host_enabled = enabled;
    if (!enabled) {
        s.pending = LbPendingRequest{};
        if (s.status == kLbStatusBusy) s.status = kLbStatusIdle;
    }
}

bool lb_is_enabled() {
    return lbstate().host_enabled;
}

int lb_set_cart(const char* slug, const char* cart_sha256, int version_code) {
    LbState& s = lbstate();
    if (!slug || slug[0] == '\0') {
        lb_clear_cart();
        return 0;
    }
    const size_t slen = std::strlen(slug);
    if (!lb_is_valid_game_slug(slug, slen)) {
        lb_clear_cart();
        return 0;
    }
    const std::string new_slug(slug, slen);
    if (s.active_slug != new_slug) {
        s.entries.clear();
        s.status = kLbStatusIdle;
        s.my_rank = 0;
        s.active_board = "main";
        s.pending = LbPendingRequest{};
    }
    s.active_slug = new_slug;
    if (cart_sha256 && is_valid_sha256_hex(cart_sha256, std::strlen(cart_sha256))) {
        s.active_sha256 = cart_sha256;
    } else {
        s.active_sha256.clear();
    }
    s.active_version_code = version_code > 0 ? version_code : 0;
    return 1;
}

void lb_clear_cart() {
    LbState& s = lbstate();
    s.active_slug.clear();
    s.active_sha256.clear();
    s.active_version_code = 0;
    s.active_board = "main";
    s.status = kLbStatusIdle;
    s.my_rank = 0;
    s.entries.clear();
    s.pending = LbPendingRequest{};
}

const std::string& lb_active_slug() {
    return lbstate().active_slug;
}

bool lb_is_available() {
    const LbState& s = lbstate();
    if (market_is_bootloader_mode()) return false;
    return s.host_enabled && !s.active_slug.empty();
}

void lb_set_status(int status) {
    LbState& s = lbstate();
    if (status < kLbStatusIdle || status > kLbStatusError) status = kLbStatusError;
    s.status = status;
}

int lb_get_status() {
    return lbstate().status;
}

void lb_set_my_rank(int rank) {
    lbstate().my_rank = rank > 0 ? rank : 0;
}

int lb_get_my_rank() {
    return lbstate().my_rank;
}

void lb_clear_entries() {
    lbstate().entries.clear();
}

int lb_add_entry(int rank, const char* tag, int64_t score) {
    LbState& s = lbstate();
    if (int(s.entries.size()) >= kLbMaxEntries) return -1;
    if (rank <= 0 || !tag || !lb_is_valid_score(score)) return -1;
    std::string norm_tag;
    if (!lb_validate_and_normalize_tag(tag, std::strlen(tag), norm_tag)) return -1;
    LbEntry e;
    e.rank = rank;
    e.tag = std::move(norm_tag);
    e.score = score;
    const int idx = int(s.entries.size());
    s.entries.push_back(std::move(e));
    return idx;
}

int lb_entry_count() {
    return int(lbstate().entries.size());
}

const LbEntry* lb_entry_at(int idx) {
    const LbState& s = lbstate();
    if (idx < 0 || idx >= int(s.entries.size())) return nullptr;
    return &s.entries[size_t(idx)];
}

int lb_set_board(const char* p, size_t len) {
    LbState& s = lbstate();
    if (!p || len == 0) {
        s.active_board = "main";
        return 1;
    }
    if (!lb_is_valid_board(p, len)) return 0;
    s.active_board.assign(p, len);
    return 1;
}

const std::string& lb_active_board() {
    return lbstate().active_board;
}

int lb_request_fetch(const char* board_p, size_t board_len) {
    LbState& s = lbstate();
    if (!lb_is_available()) return 0;
    std::string board = s.active_board.empty() ? "main" : s.active_board;
    if (board_p && board_len > 0) {
        if (!lb_is_valid_board(board_p, board_len)) return 0;
        board.assign(board_p, board_len);
        s.active_board = board;
    }
    s.status = kLbStatusBusy;
    s.pending.type = kLbReqFetch;
    s.pending.slug = s.active_slug;
    s.pending.board = board;
    s.pending.tag.clear();
    s.pending.score = 0;
    s.pending.cart_sha256 = s.active_sha256;
    s.pending.version_code = s.active_version_code;
    return 1;
}

int lb_request_submit(const char* tag_p, size_t tag_len, int64_t score) {
    LbState& s = lbstate();
    if (!lb_is_available()) return 0;
    if (!lb_is_valid_score(score)) return 0;
    std::string norm_tag;
    if (!lb_validate_and_normalize_tag(tag_p, tag_len, norm_tag)) return 0;
    const std::string board = s.active_board.empty() ? "main" : s.active_board;
    s.status = kLbStatusBusy;
    s.pending.type = kLbReqSubmit;
    s.pending.slug = s.active_slug;
    s.pending.board = board;
    s.pending.tag = std::move(norm_tag);
    s.pending.score = score;
    s.pending.cart_sha256 = s.active_sha256;
    s.pending.version_code = s.active_version_code;
    return 1;
}

int lb_take_request() {
    LbState& s = lbstate();
    if (s.pending.type == kLbReqNone) return kLbReqNone;
    s.last_taken = std::move(s.pending);
    s.pending = LbPendingRequest{};
    return s.last_taken.type;
}

const LbPendingRequest& lb_last_taken_request() {
    return lbstate().last_taken;
}

}  // namespace ember::console
