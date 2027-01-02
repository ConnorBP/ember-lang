// console_abi.cpp - the `ec_*` C ABI (docs/planning/plan_RETRO_CONSOLE.md 2.15). Every export takes and
// returns only int or pointers; all memory is owned by the core. The same file compiles natively, so the
// native tests drive the exact ABI the page uses.
#include "console_carts.hpp"
#include "console_catalog.hpp"
#include "console_leaderboard.hpp"
#include "console_market.hpp"
#include "console_internal.hpp"
#include "console_shader.hpp"
#include "ember_console.hpp"
#include "console_blob.hpp"
#include "console_vox_region.hpp"
#include "cart_image.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::vector<char> g_src;       // the core-owned source buffer behind ec_src_buffer
int g_src_cap = -1;            // bytes JS may fill (the last ec_src_buffer request); -1 = none yet
std::string g_watch_name;      // the name ec_watch_buffer hands out
std::string g_watch_text;      // the answer of the last ec_watch
std::vector<uint8_t> g_mkt;    // the core-owned scratch buffer behind ec_market_buffer
constexpr int kMaxMarketBufBytes = ember::console::kMaxSourceBytes + 65536;
const char kEmpty[1] = {0};

const ember::console::EmbeddedCart* cart_at(int i) {
    if (i < 0 || i >= ember::console::kEmbeddedCartCount) return nullptr;
    return &ember::console::kEmbeddedCarts[i];
}

}  // namespace

EC_API int ec_abi_version(void) { return 1; }
EC_API int ec_width(void) { return ember::console::kScreenW; }
EC_API int ec_height(void) { return ember::console::kScreenH; }
EC_API const uint8_t* ec_palette_rgba(void) { return ember::console::device().pal_rgba; }
EC_API const uint8_t* ec_palette_glow(void) { return ember::console::device().pal_glow; }
EC_API const uint8_t* ec_framebuffer(void) { return ember::console::shade_visible_fb(); }

EC_API char* ec_src_buffer(int len) {
    if (len < 0 || len > ember::console::kMaxSourceBytes) return nullptr;
    g_src.assign(size_t(std::max(len, 1)), '\0');   // never empty: an emptied editor still loads
    g_src_cap = len;
    return g_src.data();
}

EC_API int ec_load(int len, int flags) {
    if (len < 0 || len > g_src_cap || g_src.empty()) return ember::console::runtime_load_bad_length();
    return ember::console::runtime_load(g_src.data(), size_t(len), flags);
}

#if defined(EMBER_CART_IMAGES) && defined(__EMSCRIPTEN__)
// The compiled form of a game (cart_image.hpp): the page fills ec_image_buffer(n) just before the ec_load of the same text, and has the one of the running game made by
// ec_image_step beside the game, to keep it for the next visit.
EC_API uint8_t* ec_image_buffer(int n) { return ember::console::image_buffer(n); }
EC_API int ec_image_step(int max_ms) { return ember::console::image_step(max_ms); }
EC_API const uint8_t* ec_image_made(void) { return ember::console::image_made(); }
EC_API void ec_image_drop(void) { ember::console::image_drop(); }
EC_API int ec_image_used(void) { return ember::console::image_used() ? 1 : 0; }
#endif

EC_API int ec_tick_ex(int buttons, int lx, int ly, int rx, int ry) {
    const int axes[4] = {lx, ly, rx, ry};
    return ember::console::runtime_tick(buttons & 0xFFFFF, axes);
}
EC_API int ec_tick(int buttons) { return ec_tick_ex(buttons & 0xFF, 0, 0, 0, 0); }
EC_API int ec_resume(void) { return ember::console::runtime_resume(); }
EC_API int ec_reset(void) { return ember::console::runtime_reset(); }
EC_API void ec_hold_start(int on) { ember::console::runtime_hold_start(on != 0); }
EC_API int ec_begin(void) { return ember::console::runtime_begin(); }
EC_API void ec_set_seed(int seed) { ember::console::device().host_seed = uint32_t(seed); }
EC_API void ec_set_limits(int tick_budget, int setup_budget, int max_depth) {
    ember::console::runtime_set_limits(tick_budget, setup_budget, max_depth);
}

EC_API const char* ec_diag_ptr(void) { return ember::console::runtime_diag().c_str(); }
EC_API int ec_diag_len(void) { return int(ember::console::runtime_diag().size()); }
EC_API const char* ec_log_ptr(void) { return ember::console::device().log.c_str(); }
EC_API int ec_log_len(void) { return int(ember::console::device().log.size()); }
EC_API void ec_log_clear(void) { ember::console::device_log_clear(); }

EC_API const int32_t* ec_audio_ptr(void) { return ember::console::device().aq; }
EC_API const int32_t* ec_audio_filters(void) { return ember::console::device().fltab; }
EC_API const int32_t* ec_audio_mix(void) { return ember::console::device().mixtab; }
EC_API int ec_audio_count(void) { return ember::console::device().aq_n; }
EC_API int ec_audio_music(void) {
    const ember::console::Device& d = ember::console::device();
    return d.aq_music < d.aq_n ? d.aq_music : d.aq_n;
}
EC_API int32_t* ec_saves(void) { return ember::console::device().saves; }
EC_API int ec_saves_dirty(void) {
    ember::console::Device& d = ember::console::device();
    const int v = d.save_dirty;
    d.save_dirty = 0;
    return v;
}
EC_API int ec_save_count(void) { return ember::console::kSaveSlots; }
EC_API const uint8_t* ec_display(void) { return ember::console::device().disp; }
// ---- big saves, the leaving flag and the pad facts (console_blob.hpp) ----
EC_API uint8_t* ec_blob_buffer(int slot) { return ember::console::blob::buffer(slot); }
EC_API void ec_blob_provide(int slot, int len, int state, int counter) { ember::console::blob::provide(slot, len, state, counter); }
EC_API int ec_blob_pending(int slot) { return ember::console::blob::pending(slot) ? 1 : 0; }
EC_API const uint8_t* ec_blob_data(int slot) { return ember::console::blob::data(slot); }
EC_API int ec_blob_len(int slot) { return ember::console::blob::length(slot); }
EC_API int ec_blob_counter(int slot) { return ember::console::blob::counter(slot); }
EC_API void ec_blob_taken(int slot) { ember::console::blob::taken(slot); }
EC_API void ec_blob_done(int slot, int counter, int ok) { ember::console::blob::done(slot, counter, ok != 0); }
EC_API int ec_blob_used(void) { return ember::console::blob::used() ? 1 : 0; }
EC_API int ec_blob_asks(void) { return ember::console::blob::asks() ? 1 : 0; }
EC_API void ec_set_leaving(int on) { ember::console::blob::set_leaving(on != 0); }
EC_API void ec_set_pad_caps(int bits) { ember::console::blob::set_pad_caps(bits); }
// ---- the regions of an endless block world (console_vox_region.hpp): a world is a 64 bit number, handed over as two halves
inline int64_t reg_world64(int lo, int hi) { return int64_t(uint64_t(uint32_t(lo)) | (uint64_t(uint32_t(hi)) << 32)); }
EC_API void ec_reg_attach(int on) { ember::console::vox::reg_attach(on != 0); }
EC_API int ec_reg_next(int* out) {
    int64_t o[6] = {0, 0, 0, 0, 0, 0};
    const int k = ember::console::vox::reg_next(o);
    if (k != 0 && out) {
        out[0] = int(uint32_t(uint64_t(o[0]))); out[1] = int(uint32_t(uint64_t(o[0]) >> 32));
        out[2] = int(o[1]); out[3] = int(o[2]); out[4] = int(o[3]); out[5] = int(o[4]);
    }
    return k;
}
// for a host that cannot pass a pointer to int (the web): the request is kept here
static int g_reg_req[6] = {0, 0, 0, 0, 0, 0};
EC_API int ec_reg_pull(void) { return ec_reg_next(&g_reg_req[0]); }
EC_API const int* ec_reg_req(void) { return &g_reg_req[0]; }
EC_API const uint8_t* ec_reg_data(void) { return ember::console::vox::reg_req_data(); }
EC_API uint8_t* ec_reg_buffer(void) { return ember::console::vox::reg_buffer(); }
EC_API void ec_reg_loaded(int wlo, int whi, int rx, int rz, int status, int len) { ember::console::vox::reg_loaded(reg_world64(wlo, whi), rx, rz, status, len); }
EC_API void ec_reg_written(int wlo, int whi, int rx, int rz, int counter, int status) { ember::console::vox::reg_written(reg_world64(wlo, whi), rx, rz, counter, status); }
EC_API void ec_reg_erased(int wlo, int whi, int ok) { ember::console::vox::reg_erased(reg_world64(wlo, whi), ok); }
EC_API void ec_reg_listed(int status, int count) { ember::console::vox::reg_listed(status, count); }
EC_API void ec_reg_flush(void) { ember::console::vox::reg_flush(); }
EC_API int ec_reg_busy(void) { return ember::console::vox::reg_busy() ? 1 : 0; }
EC_API int ec_reg_saved(void) { return int(ember::console::vox::reg_saved()); }
EC_API const uint8_t* ec_light_plane(void) { return ember::console::shade_visible_lp(); }
EC_API char* ec_watch_buffer(int len) {
    if (len < 0 || len > 256) return nullptr;
    g_watch_name.assign(size_t(len) + 1, '\0');
    return g_watch_name.data();
}
EC_API const char* ec_watch(int len) {
    if (len < 0 || size_t(len) >= g_watch_name.size()) return nullptr;
    if (!ember::console::debug::watch_any(std::string(g_watch_name.data(), size_t(len)).c_str(), &g_watch_text)) return nullptr;
    return g_watch_text.c_str();
}
EC_API int ec_stat(int which) { return ember::console::runtime_stat(which); }
EC_API void ec_set_backend(int backend) { ember::console::runtime_set_backend(backend); }
EC_NATIVE_API void ec_set_codegen_level(int level) { ember::console::runtime_set_codegen_level(level); }
EC_NATIVE_API int ec_set_codegen_spec(const char* spec) {
    std::string err;
    if (ember::console::runtime_set_codegen_spec(spec, &err)) return 0;
    std::fprintf(stderr, "console: %s\n", err.c_str());
    return -1;
}
EC_API const char* ec_backend_reason(void) { return ember::console::runtime_backend_reason(); }
EC_API int ec_wasm_step(int max_ms) { return ember::console::runtime_wasm_step(max_ms); }
EC_API int ec_wasm_stat(int which) { return ember::console::runtime_wasm_stat(which); }
EC_NATIVE_API const char* ec_wasm_check(const char* out_path) { return ember::console::runtime_wasm_check(out_path).c_str(); }

EC_API int ec_cart_count(void) { return ember::console::kEmbeddedCartCount; }
EC_API const char* ec_cart_name_ptr(int i) {
    const auto* c = cart_at(i);
    return c ? c->name : kEmpty;
}
EC_API int ec_cart_name_len(int i) {
    const auto* c = cart_at(i);
    return c ? int(std::strlen(c->name)) : 0;
}
// A cart whose text the page fetches (the web module) answers an empty text here.
EC_API const char* ec_cart_src_ptr(int i) {
    const auto* c = cart_at(i);
    return c && c->full_len == 0 ? c->src : kEmpty;
}
EC_API int ec_cart_src_len(int i) {
    const auto* c = cart_at(i);
    return c && c->full_len == 0 ? c->len : 0;
}

EC_API int ec_set_scripts_dir(const char* path) {
    return ember::console::catalog_set_scripts_dir(path);
}
EC_API int ec_catalog_count(void) {
    return ember::console::catalog_count();
}
EC_API const char* ec_catalog_name_ptr(int i) {
    const auto* e = ember::console::catalog_at(i);
    return e ? e->name.c_str() : kEmpty;
}
EC_API int ec_catalog_name_len(int i) {
    const auto* e = ember::console::catalog_at(i);
    return e ? int(e->name.size()) : 0;
}
EC_API const char* ec_catalog_title_ptr(int i) {
    const auto* e = ember::console::catalog_at(i);
    return e ? e->title.c_str() : kEmpty;
}
EC_API int ec_catalog_title_len(int i) {
    const auto* e = ember::console::catalog_at(i);
    return e ? int(e->title.size()) : 0;
}
EC_API const char* ec_catalog_src_ptr(int i) {
    const std::string& src = ember::console::catalog_source(i);
    return src.empty() ? kEmpty : src.c_str();
}
EC_API int ec_catalog_src_len(int i) {
    return int(ember::console::catalog_source(i).size());
}
EC_API int ec_register_cart_icon(const char* name, const uint8_t* bmp_data, int bmp_len) {
    if (!name || !bmp_data || bmp_len <= 0) return 0;
    return ember::console::catalog_register_icon(name, bmp_data, size_t(bmp_len));
}
EC_API int ec_has_pending_launch(void) {
    return ember::console::catalog_has_pending_launch();
}
EC_API int ec_take_pending_launch(char* name_buf, int buf_cap) {
    return ember::console::catalog_take_pending_launch(name_buf, buf_cap);
}
EC_API const char* ec_pending_launch_ptr(void) {
    return ember::console::catalog_pending_launch_ptr();
}
EC_API int ec_pending_launch_len(void) {
    return ember::console::catalog_pending_launch_len();
}

EC_API int ec_runtime_version(void) {
    return ember::console::kRuntimeVersion;
}
EC_API const char* ec_runtime_version_ptr(void) {
    return ember::console::kRuntimeVersionStr;
}
EC_API int ec_runtime_version_len(void) {
    return int(std::strlen(ember::console::kRuntimeVersionStr));
}
EC_API void ec_set_bootloader_mode(int enabled) {
    ember::console::market_set_bootloader_mode(enabled != 0);
}
EC_API int ec_bootloader_mode(void) {
    return ember::console::market_is_bootloader_mode() ? 1 : 0;
}
EC_API int ec_bootloader_version_code(void) {
    return ember::console::market_bootloader_version_code();
}
EC_API void ec_set_bootloader_version_code(int version_code) {
    ember::console::market_set_bootloader_version_code(version_code);
}
EC_API int ec_catalog_upsert_cart(const char* name, const char* title, const char* src, int src_len,
                                  int version_code, const uint8_t* icon_bmp, int icon_len) {
    if (!name || !src || src_len <= 0) return 0;
    const size_t ilen = (icon_bmp && icon_len > 0) ? size_t(icon_len) : 0;
    return ember::console::catalog_upsert_cart(name, title, src, size_t(src_len), version_code, icon_bmp, ilen);
}
EC_API int ec_catalog_baseline_sha(const char* name, const char* sha256_hex) {
    if (!name || !sha256_hex) return 0;
    return ember::console::catalog_set_baseline_sha(name, std::strlen(name), sha256_hex) ? 1 : 0;
}
EC_API int ec_catalog_cart_version_code(int i) {
    return ember::console::catalog_cart_version_code(i);
}

EC_API uint8_t* ec_market_buffer(int len) {
    if (len < 0 || len > kMaxMarketBufBytes) return nullptr;
    g_mkt.assign(size_t(std::max(len, 1)), 0);
    return g_mkt.data();
}
EC_API void ec_market_reset(void) {
    ember::console::market_reset();
}
EC_API void ec_market_set_enabled(int enabled) {
    ember::console::market_set_enabled(enabled != 0);
}
EC_API void ec_market_set_state(int state, int err_code) {
    ember::console::market_set_state(state, err_code);
}
EC_API void ec_market_set_progress(int pct) {
    ember::console::market_set_progress(pct);
}
EC_API void ec_market_set_latest_runtime(int version_code) {
    ember::console::market_set_latest_runtime(version_code);
}
EC_API void ec_market_clear_entries(void) {
    ember::console::market_clear_entries();
}
EC_API int ec_market_set_dev_pubkey(const uint8_t* pub32) {
    return ember::console::market_set_dev_pubkey(pub32);
}
EC_API int ec_market_add_entry(int kind, const char* slug, const char* title, const char* author,
                               const char* tag, const char* version, int version_code,
                               int min_runtime_version, int size_bytes, const char* sha256_hex,
                               const char* icon_sha256_hex, const char* pubkey_hex, const char* sig_hex) {
    return ember::console::market_add_entry(kind, slug, title, author, tag, version, version_code,
                                            min_runtime_version, size_bytes, sha256_hex,
                                            icon_sha256_hex, pubkey_hex, sig_hex);
}
EC_API int ec_market_set_entry_words(int idx, const char* title, const char* author, const char* tag, const char* summary,
                                     const char* changelog, const char* shell, const char* meta_sig_hex) {
    return ember::console::market_set_entry_words(idx, title, author, tag, summary, changelog, shell, meta_sig_hex);
}
EC_API const char* ec_market_entry_meta_sig(int idx) {
    const auto* e = ember::console::market_entry_at(idx);
    return e ? e->meta_sig_hex.c_str() : "";
}
EC_API int ec_market_set_entry_icon(int idx, const uint8_t* bmp_data, int bmp_len) {
    if (!bmp_data || bmp_len <= 0) return 0;
    return ember::console::market_set_entry_icon(idx, bmp_data, size_t(bmp_len));
}
EC_API int ec_market_verify_download(int idx, const char* src, int len) {
    if (!src || len <= 0) return ember::console::kMarketErrHashMismatch;
    return ember::console::market_verify_download(idx, src, size_t(len));
}
EC_API int ec_market_take_refresh_request(void) {
    return ember::console::market_take_refresh_request();
}
EC_API int ec_market_take_install_request(void) {
    return ember::console::market_take_install_request();
}
EC_API int ec_market_entry_count(void) {
    return ember::console::market_entry_count();
}
EC_API const char* ec_market_entry_slug_ptr(int idx) {
    const auto* e = ember::console::market_entry_at(idx);
    return e ? e->slug.c_str() : kEmpty;
}
EC_API int ec_market_entry_slug_len(int idx) {
    const auto* e = ember::console::market_entry_at(idx);
    return e ? int(e->slug.size()) : 0;
}
EC_API int ec_market_entry_kind(int idx) {
    const auto* e = ember::console::market_entry_at(idx);
    return e ? e->kind : -1;
}
EC_API int ec_market_entry_official(int idx) {
    const auto* e = ember::console::market_entry_at(idx);
    return (e && e->official_verified) ? 1 : 0;
}
EC_API int ec_market_entry_version_code(int idx) {
    const auto* e = ember::console::market_entry_at(idx);
    return e ? e->version_code : 0;
}

EC_API void ec_lb_reset(void) {
    ember::console::lb_reset();
}
EC_API void ec_lb_set_enabled(int enabled) {
    ember::console::lb_set_enabled(enabled != 0);
}
EC_API int ec_lb_available(void) {
    return ember::console::lb_is_available() ? 1 : 0;
}
EC_API int ec_lb_set_cart(const char* slug, const char* cart_sha256, int version_code) {
    return ember::console::lb_set_cart(slug, cart_sha256, version_code);
}
EC_API void ec_lb_clear_cart(void) {
    ember::console::lb_clear_cart();
}
EC_API void ec_lb_set_status(int status) {
    ember::console::lb_set_status(status);
}
EC_API void ec_lb_set_my_rank(int rank) {
    ember::console::lb_set_my_rank(rank);
}
EC_API void ec_lb_clear_entries(void) {
    ember::console::lb_clear_entries();
}
EC_API int ec_lb_add_entry(int rank, const char* tag, int score) {
    return ember::console::lb_add_entry(rank, tag, int64_t(score));
}
EC_API int ec_lb_take_request(void) {
    return ember::console::lb_take_request();
}
EC_API const char* ec_lb_req_slug_ptr(void) {
    const auto& r = ember::console::lb_last_taken_request();
    return r.slug.empty() ? kEmpty : r.slug.c_str();
}
EC_API int ec_lb_req_slug_len(void) {
    return int(ember::console::lb_last_taken_request().slug.size());
}
EC_API const char* ec_lb_req_board_ptr(void) {
    const auto& r = ember::console::lb_last_taken_request();
    return r.board.empty() ? kEmpty : r.board.c_str();
}
EC_API int ec_lb_req_board_len(void) {
    return int(ember::console::lb_last_taken_request().board.size());
}
EC_API const char* ec_lb_req_tag_ptr(void) {
    const auto& r = ember::console::lb_last_taken_request();
    return r.tag.empty() ? kEmpty : r.tag.c_str();
}
EC_API int ec_lb_req_tag_len(void) {
    return int(ember::console::lb_last_taken_request().tag.size());
}
EC_API int ec_lb_req_score(void) {
    return int(ember::console::lb_last_taken_request().score);
}
EC_API const char* ec_lb_req_sha256_ptr(void) {
    const auto& r = ember::console::lb_last_taken_request();
    return r.cart_sha256.empty() ? kEmpty : r.cart_sha256.c_str();
}
EC_API int ec_lb_req_sha256_len(void) {
    return int(ember::console::lb_last_taken_request().cart_sha256.size());
}
EC_API int ec_lb_req_version_code(void) {
    return ember::console::lb_last_taken_request().version_code;
}
