// console_abi.cpp - the `ec_*` C ABI (docs/planning/plan_RETRO_CONSOLE.md 2.15). Every export takes and
// returns only int or pointers; all memory is owned by the core. The same file compiles natively, so the
// native tests drive the exact ABI the page uses.
#include "console_carts.hpp"
#include "console_catalog.hpp"
#include "console_internal.hpp"
#include "ember_console.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

std::vector<char> g_src;       // the core-owned source buffer behind ec_src_buffer
int g_src_cap = -1;            // bytes JS may fill (the last ec_src_buffer request); -1 = none yet
const char kEmpty[1] = {0};

const ember::console::EmbeddedCart* cart_at(int i) {
    if (i < 0 || i >= ember::console::kEmbeddedCartCount) return nullptr;
    return &ember::console::kEmbeddedCarts[i];
}

}  // namespace

EC_API int ec_abi_version(void) { return 1; }
EC_API int ec_width(void) { return ember::console::kScreenW; }
EC_API int ec_height(void) { return ember::console::kScreenH; }
EC_API const uint8_t* ec_palette_rgba(void) { return ember::console::kPaletteRGBA; }
EC_API const uint8_t* ec_framebuffer(void) { return ember::console::device().fb; }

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

EC_API int ec_tick(int buttons) { return ember::console::runtime_tick(buttons); }
EC_API int ec_resume(void) { return ember::console::runtime_resume(); }
EC_API int ec_reset(void) { return ember::console::runtime_reset(); }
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
EC_API const uint8_t* ec_light_plane(void) { return ember::console::device().lp; }
EC_API int ec_stat(int which) { return ember::console::runtime_stat(which); }

EC_API int ec_cart_count(void) { return ember::console::kEmbeddedCartCount; }
EC_API const char* ec_cart_name_ptr(int i) {
    const auto* c = cart_at(i);
    return c ? c->name : kEmpty;
}
EC_API int ec_cart_name_len(int i) {
    const auto* c = cart_at(i);
    return c ? int(std::strlen(c->name)) : 0;
}
EC_API const char* ec_cart_src_ptr(int i) {
    const auto* c = cart_at(i);
    return c ? c->src : kEmpty;
}
EC_API int ec_cart_src_len(int i) {
    const auto* c = cart_at(i);
    return c ? c->len : 0;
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
