// console_bootloader_test.cpp - unit tests for scoped cart catalog FS, BMP icon decoding,
// and cart-launch handoff (both C ABI and Ember Pocket natives).
#include "console_catalog.hpp"
#include "console_internal.hpp"
#include "ember_console.hpp"

#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace ember::console;

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const std::string& msg) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "FAIL: %s\n", msg.c_str());
    }
}

void wr_u16(std::vector<uint8_t>& b, size_t off, uint16_t v) {
    b[off + 0] = uint8_t(v & 0xFF);
    b[off + 1] = uint8_t((v >> 8) & 0xFF);
}
void wr_u32(std::vector<uint8_t>& b, size_t off, uint32_t v) {
    b[off + 0] = uint8_t(v & 0xFF);
    b[off + 1] = uint8_t((v >> 8) & 0xFF);
    b[off + 2] = uint8_t((v >> 16) & 0xFF);
    b[off + 3] = uint8_t((v >> 24) & 0xFF);
}
void wr_i32(std::vector<uint8_t>& b, size_t off, int32_t v) {
    wr_u32(b, off, static_cast<uint32_t>(v));
}

// Helper: builds a valid uncompressed 24-bit bottom-up BMP filled with palette color `pal_idx`
// except pixel (0, 0) (top-left) which is magenta color-key transparent.
std::vector<uint8_t> make_bmp24(int w, int h, int pal_idx) {
    const uint32_t row_bytes = uint32_t(((w * 24 + 31) / 32) * 4);
    const uint32_t pix_bytes = row_bytes * uint32_t(h);
    const uint32_t total = 54 + pix_bytes;
    std::vector<uint8_t> b(total, 0);
    b[0] = 'B'; b[1] = 'M';
    wr_u32(b, 2, total);
    wr_u32(b, 10, 54);
    wr_u32(b, 14, 40);
    wr_i32(b, 18, w);
    wr_i32(b, 22, h);
    wr_u16(b, 26, 1);
    wr_u16(b, 28, 24);
    wr_u32(b, 30, 0);

    const uint8_t r = kPaletteRGBA[pal_idx * 4 + 0];
    const uint8_t g = kPaletteRGBA[pal_idx * 4 + 1];
    const uint8_t bl = kPaletteRGBA[pal_idx * 4 + 2];
    for (int y = 0; y < h; ++y) {
        const int src_y = h - 1 - y;
        uint8_t* row = b.data() + 54 + size_t(src_y) * row_bytes;
        for (int x = 0; x < w; ++x) {
            if (x == 0 && y == 0) {
                row[x * 3 + 0] = 255;
                row[x * 3 + 1] = 0;
                row[x * 3 + 2] = 255;
            } else {
                row[x * 3 + 0] = bl;
                row[x * 3 + 1] = g;
                row[x * 3 + 2] = r;
            }
        }
    }
    return b;
}

// Helper: builds a valid uncompressed 32-bit top-down BMP with alpha channel.
std::vector<uint8_t> make_bmp32_alpha(int w, int h, int pal_idx) {
    const uint32_t row_bytes = uint32_t(w * 4);
    const uint32_t pix_bytes = row_bytes * uint32_t(h);
    const uint32_t total = 54 + pix_bytes;
    std::vector<uint8_t> b(total, 0);
    b[0] = 'B'; b[1] = 'M';
    wr_u32(b, 2, total);
    wr_u32(b, 10, 54);
    wr_u32(b, 14, 40);
    wr_i32(b, 18, w);
    wr_i32(b, 22, -h);   // top-down
    wr_u16(b, 26, 1);
    wr_u16(b, 28, 32);
    wr_u32(b, 30, 0);

    const uint8_t r = kPaletteRGBA[pal_idx * 4 + 0];
    const uint8_t g = kPaletteRGBA[pal_idx * 4 + 1];
    const uint8_t bl = kPaletteRGBA[pal_idx * 4 + 2];
    for (int y = 0; y < h; ++y) {
        uint8_t* row = b.data() + 54 + size_t(y) * row_bytes;
        for (int x = 0; x < w; ++x) {
            row[x * 4 + 0] = bl;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = r;
            row[x * 4 + 3] = (x == 0 && y == 0) ? 0 : 255;
        }
    }
    return b;
}

// Helper: builds a valid 8-bit indexed BMP with 2 palette entries (0 = magenta transparent, 1 = pal_idx).
std::vector<uint8_t> make_bmp8(int w, int h, int pal_idx) {
    const uint32_t row_bytes = uint32_t(((w * 8 + 31) / 32) * 4);
    const uint32_t pal_bytes = 2 * 4;
    const uint32_t off = 54 + pal_bytes;
    const uint32_t total = off + row_bytes * uint32_t(h);
    std::vector<uint8_t> b(total, 0);
    b[0] = 'B'; b[1] = 'M';
    wr_u32(b, 2, total);
    wr_u32(b, 10, off);
    wr_u32(b, 14, 40);
    wr_i32(b, 18, w);
    wr_i32(b, 22, h);
    wr_u16(b, 26, 1);
    wr_u16(b, 28, 8);
    wr_u32(b, 30, 0);
    wr_u32(b, 46, 2);   // biClrUsed = 2

    // Color 0: magenta (transparent)
    b[54 + 0] = 255; b[54 + 1] = 0; b[54 + 2] = 255; b[54 + 3] = 0;
    // Color 1: target Ember palette color
    b[58 + 0] = kPaletteRGBA[pal_idx * 4 + 2];
    b[58 + 1] = kPaletteRGBA[pal_idx * 4 + 1];
    b[58 + 2] = kPaletteRGBA[pal_idx * 4 + 0];
    b[58 + 3] = 0;

    for (int y = 0; y < h; ++y) {
        const int src_y = h - 1 - y;
        uint8_t* row = b.data() + off + size_t(src_y) * row_bytes;
        for (int x = 0; x < w; ++x) {
            row[x] = (x == 0 && y == 0) ? 0 : 1;
        }
    }
    return b;
}

int load_cart(const std::string& src) {
    char* buf = ec_src_buffer(int(src.size()));
    if (!buf) return -1;
    std::memcpy(buf, src.data(), src.size());
    return ec_load(int(src.size()), 1);
}

void write_bytes(const fs::path& p, const std::vector<uint8_t>& data) {
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
}

void write_text(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f.write(text.data(), std::streamsize(text.size()));
}

void test_bmp_decoder() {
    DecodedIcon ic;

    // 1. Valid 24-bit BMP (4x4, color 11, (0,0) transparent)
    auto bmp24 = make_bmp24(4, 4, 11);
    check(decode_bmp_to_palette(bmp24.data(), bmp24.size(), ic), "bmp24 4x4 decodes");
    check(ic.w == 4 && ic.h == 4 && ic.px[0] == 255 && ic.px[1] == 11 && ic.px[15] == 11,
          "bmp24 pixels map accurately with magenta transparency");

    // 2. Valid 32-bit top-down BMP with alpha
    auto bmp32 = make_bmp32_alpha(5, 3, 15);
    check(decode_bmp_to_palette(bmp32.data(), bmp32.size(), ic), "bmp32 top-down decodes");
    check(ic.w == 5 && ic.h == 3 && ic.px[0] == 255 && ic.px[1] == 15 && ic.px[14] == 15,
          "bmp32 alpha transparency and top-down order work");

    // 3. Valid 8-bit indexed BMP
    auto bmp8 = make_bmp8(6, 6, 12);
    check(decode_bmp_to_palette(bmp8.data(), bmp8.size(), ic), "bmp8 6x6 decodes");
    check(ic.w == 6 && ic.h == 6 && ic.px[0] == 255 && ic.px[7] == 12, "bmp8 palette mapping works");

    // 4. Max size 48x48 succeeds, 49x48 fails
    auto bmp48 = make_bmp24(48, 48, 7);
    check(decode_bmp_to_palette(bmp48.data(), bmp48.size(), ic), "bmp24 48x48 accepted");
    auto bmp49 = make_bmp24(49, 48, 7);
    check(!decode_bmp_to_palette(bmp49.data(), bmp49.size(), ic), "bmp24 49x48 rejected as oversized");

    // 5. Truncated / malformed / overflow cases rejected safely
    check(!decode_bmp_to_palette(nullptr, 0, ic), "null BMP rejected");
    check(!decode_bmp_to_palette(bmp24.data(), 53, ic), "header < 54 bytes rejected");
    check(!decode_bmp_to_palette(bmp24.data(), bmp24.size() - 1, ic), "truncated pixel payload rejected");

    auto bad_magic = bmp24;
    bad_magic[0] = 'P';
    check(!decode_bmp_to_palette(bad_magic.data(), bad_magic.size(), ic), "bad magic rejected");

    auto compressed = bmp24;
    wr_u32(compressed, 30, 1);
    check(!decode_bmp_to_palette(compressed.data(), compressed.size(), ic), "compressed BMP rejected");

    auto min_height = bmp24;
    wr_i32(min_height, 22, INT32_MIN);
    check(!decode_bmp_to_palette(min_height.data(), min_height.size(), ic), "INT32_MIN height rejected without UB");

    auto huge_off = bmp24;
    wr_u32(huge_off, 10, 0xFFFFFFF0u);
    check(!decode_bmp_to_palette(huge_off.data(), huge_off.size(), ic), "overflowing bfOffBits rejected");

    auto bad_idx8 = bmp8;
    bad_idx8[62] = 99;   // pixel (0, h-1) at bfOffBits (54 + 8 = 62), out of range for biClrUsed == 2
    check(!decode_bmp_to_palette(bad_idx8.data(), bad_idx8.size(), ic), "8-bit out-of-range palette index rejected");
}

void test_path_validation() {
    check(is_safe_cart_name("last_ember", 10), "valid cart name accepted");
    check(is_safe_cart_name("game-01", 7), "hyphenated cart name accepted");
    check(!is_safe_cart_name("", 0), "empty cart name rejected");
    check(!is_safe_cart_name("..", 2), "dotdot cart name rejected");
    check(!is_safe_cart_name("../etc", 6), "traversal cart name rejected");
    check(!is_safe_cart_name("/etc/passwd", 11), "absolute path cart name rejected");
    const char nul_name[] = {'a', '\0', 'b'};
    check(!is_safe_cart_name(nul_name, 3), "NUL in cart name rejected");

    check(is_safe_rel_filename("icon.bmp", 8), "valid rel filename accepted");
    check(!is_safe_rel_filename("../secret.txt", 13), "../ rejected");
    check(!is_safe_rel_filename("/etc/passwd", 11), "/etc/passwd rejected");
    check(!is_safe_rel_filename("a\\b.bmp", 7), "backslash rejected");
    check(!is_safe_rel_filename("a..b.bmp", 8), "embedded .. rejected");
    const char nul_fn[] = {'a', '.', 'b', '\0', 'p'};
    check(!is_safe_rel_filename(nul_fn, 5), "NUL in filename rejected");
}

void test_embedded_catalog_and_launch() {
    check(ec_set_scripts_dir(nullptr) == 1, "revert to embedded catalog");
    const int n = ec_catalog_count();
    check(n > 0, "embedded catalog has carts");
    check(ec_catalog_name_len(-1) == 0 && ec_catalog_name_len(n) == 0, "out-of-range catalog name empty");
    check(ec_catalog_src_len(0) > 0, "catalog cart 0 has source");

    // Register a custom BMP icon for cart 0
    const std::string cart0(ec_catalog_name_ptr(0), size_t(ec_catalog_name_len(0)));
    auto icon16 = make_bmp24(16, 16, 12);
    check(ec_register_cart_icon(cart0.c_str(), icon16.data(), int(icon16.size())) == 1,
          "ec_register_cart_icon accepts valid BMP");
    check(ec_register_cart_icon("../evil", icon16.data(), int(icon16.size())) == 0,
          "ec_register_cart_icon rejects traversal name");

    // Run a mini Ember bootloader cart using the new natives
    const std::string boot_src = R"(
@entry
fn setup() {
    cls(0);
    color(7);
    cursor(4, 4);
    cart_draw_name(0);
    cart_draw_icon(0, 10, 20);
    if (cart_has_icon(0)) {
        cart_load_icon(0, 5);
        spr(5, 40, 20, 0);
    }
}
@on_tick
fn tick() {
    if (btnp(4)) {
        cart_launch(0);
    }
}
)";
    check(load_cart(boot_src) == 0, "bootloader test cart compiles and loads");
    check(ec_has_pending_launch() == 0, "no pending launch before button press");

    // Verify icon was blitted at (10, 20): (10, 20) is transparent (stays 0), (11, 20) is palette 12
    const uint8_t* fb = ec_framebuffer();
    check(fb[20 * 160 + 10] == 0 && fb[20 * 160 + 11] == 12,
          "cart_draw_icon blits pixels with transparency preserved");
    // Verify sprite slot 5 drawn at (40, 20) matches
    check(fb[20 * 160 + 40] == 0 && fb[20 * 160 + 41] == 12,
          "cart_load_icon + spr draws decoded BMP icon");

    // Press button 4 (A) to trigger cart_launch(0)
    check(ec_tick(1 << 4) == 0, "tick with A button succeeds");
    check(ec_has_pending_launch() == 1, "cart_launch(0) sets pending launch");

    char name_buf[64] = {};
    const int launched = ec_take_pending_launch(name_buf, sizeof name_buf);
    check(launched == 0 && std::string(name_buf) == cart0, "ec_take_pending_launch returns idx 0 and name");
    check(ec_has_pending_launch() == 0, "pending launch cleared after take");
    check(std::string(ec_pending_launch_ptr(), size_t(ec_pending_launch_len())) == cart0,
          "ec_pending_launch_ptr/len exposes last taken name");
    check(ec_take_pending_launch(name_buf, sizeof name_buf) == -1 && name_buf[0] == '\0',
          "second take returns -1");

    // Test cart_launch_name and ec_reset clearing pending launch
    const std::string launch_by_name =
        "@on_tick\nfn tick() { cart_launch_name(\"" + cart0 + "\"); cart_launch_name(\"../bad\"); }\n";
    check(load_cart(launch_by_name) == 0, "cart_launch_name test cart loads");
    check(ec_tick(0) == 0 && ec_has_pending_launch() == 1, "cart_launch_name sets pending launch");
    check(ec_reset() == 0 && ec_has_pending_launch() == 0, "ec_reset clears pending launch");
}

void test_host_scripts_dir_and_sandbox() {
    const fs::path base = fs::temp_directory_path() / "ember_bootloader_test_fs";
    std::error_code ec;
    fs::remove_all(base, ec);
    const fs::path scripts = base / "scripts";
    const fs::path outside = base / "outside";
    fs::create_directories(scripts / "alpha", ec);
    fs::create_directories(outside, ec);

    // Outside secret file
    write_text(outside / "secret.txt", "TOP_SECRET");
    write_text(outside / "evil.ember", "@on_tick\nfn tick() {}\n");

    // 1. Directory cart: alpha/main.ember + alpha/icon.bmp (48x48) + alpha/note.txt
    write_text(scripts / "alpha" / "main.ember", "@on_tick\nfn tick() { cls(1) }\n");
    write_bytes(scripts / "alpha" / "icon.bmp", make_bmp24(48, 48, 10));
    write_text(scripts / "alpha" / "note.txt", "hello-alpha");
    // Symlink inside alpha pointing outside root
    fs::create_symlink(outside / "secret.txt", scripts / "alpha" / "escape.txt", ec);

    // 2. Flat cart: zeta.ember + zeta.bmp (16x16 32-bit)
    write_text(scripts / "zeta.ember", "@on_tick\nfn tick() { cls(2) }\n");
    write_bytes(scripts / "zeta.bmp", make_bmp32_alpha(16, 16, 14));

    // 3. Bootloader / launcher carts (must be excluded from catalog)
    write_text(scripts / "bootloader.ember", "@on_tick\nfn tick() { cls(0) }\n");
    write_text(scripts / "launcher.ember", "@on_tick\nfn tick() { cls(0) }\n");

    // 4. Symlink cart pointing outside root (must be rejected)
    fs::create_symlink(outside / "evil.ember", scripts / "evil.ember", ec);

    check(ec_set_scripts_dir((base / "does_not_exist").string().c_str()) == 0,
          "nonexistent scripts dir rejected");
    check(ec_set_scripts_dir(scripts.string().c_str()) == 1,
          "valid host scripts dir accepted");
    check(ec_catalog_count() == 2, "host catalog has 2 carts (alpha, zeta; bootloader & symlink excluded)");

    const std::string n0(ec_catalog_name_ptr(0), size_t(ec_catalog_name_len(0)));
    const std::string n1(ec_catalog_name_ptr(1), size_t(ec_catalog_name_len(1)));
    check(n0 == "alpha" && n1 == "zeta", "host catalog sorted deterministically");
    check(std::string(ec_catalog_title_ptr(0), size_t(ec_catalog_title_len(0))) == "Alpha",
          "host catalog title formatted");
    check(std::string(ec_catalog_src_ptr(0), size_t(ec_catalog_src_len(0))).find("cls(1)") != std::string::npos,
          "host catalog reads cart source");

    // Scoped file read tests
    std::vector<uint8_t> data;
    check(catalog_read_scoped_file(0, "note.txt", 8, data) &&
              std::string(data.begin(), data.end()) == "hello-alpha",
          "scoped read inside cart dir succeeds");
    check(!catalog_read_scoped_file(0, "../outside/secret.txt", 21, data),
          "scoped read rejects ../ traversal");
    check(!catalog_read_scoped_file(0, "/etc/passwd", 11, data),
          "scoped read rejects /etc/passwd");
    check(!catalog_read_scoped_file(0, "escape.txt", 10, data),
          "scoped read rejects symlink escaping cart dir");
    check(!catalog_read_scoped_file(1, "alpha", 5, data),
          "flat cart cannot read other files in scripts dir");
    check(catalog_read_scoped_file(1, "zeta.bmp", 8, data) && !data.empty(),
          "flat cart can read its own sibling bmp");

    // Test 48x48 icon in alpha: cart_load_icon rejects (>32x32), cart_draw_icon succeeds!
    const std::string icon_test = R"(
global g_load0: i64 = -1;
global g_draw0: i64 = -1;
global g_load1: i64 = -1;
@entry
fn setup() {
    cls(0);
    g_load0 = cart_load_icon(0, 1);
    g_draw0 = cart_draw_icon(0, 2, 2);
    g_load1 = cart_load_icon(1, 2);
}
@on_tick
fn tick() {}
)";
    check(load_cart(icon_test) == 0, "host icon test cart loads");
    int64_t l0 = -1, d0 = -1, l1 = -1;
    check(debug::read_global_i64("g_load0", &l0) && l0 == 0, "cart_load_icon rejects 48x48 (>32x32)");
    check(debug::read_global_i64("g_draw0", &d0) && d0 == 1, "cart_draw_icon draws 48x48 icon");
    check(debug::read_global_i64("g_load1", &l1) && l1 == 1, "cart_load_icon loads 16x16 icon");
    const uint8_t* fb = ec_framebuffer();
    check(fb[2 * 160 + 2] == 0 && fb[2 * 160 + 3] == 10, "48x48 icon blitted accurately");

    // Clean up and revert to embedded mode
    check(ec_set_scripts_dir("") == 1, "empty scripts dir reverts to embedded mode");
    fs::remove_all(base, ec);
}

}  // namespace

int main() {
    std::string why;
    check(debug::validate_native_shapes(&why), "validate_native_shapes: " + why);
    check(debug::console_native_names().size() == 55, "55 console natives registered");
    test_bmp_decoder();
    test_path_validation();
    test_embedded_catalog_and_launch();
    test_host_scripts_dir_and_sandbox();
    std::printf("console_bootloader_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
