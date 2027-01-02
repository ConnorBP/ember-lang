// console_bootloader_test.cpp - unit tests for scoped cart catalog FS, BMP icon decoding,
// and cart-launch handoff (both C ABI and Ember Pocket natives).
#include "console_catalog.hpp"
#include "console_leaderboard.hpp"
#include "console_market.hpp"
#include "console_internal.hpp"
#include "ed25519_ember.hpp"
#include "ember_console.hpp"

#include <array>
#include <climits>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <cctype>
#include <chrono>
#include <iterator>

#if defined(__linux__) && defined(__GLIBC__) && !defined(EMBER_NO_READDIR_HOOK)
#include <dirent.h>
#include <dlfcn.h>
#include <cerrno>
// A card that stops answering part-way through a folder: while g_readdir_fail_after >= 0, the readdir calls after that many fail with EIO.
// (The C++ library reaches readdir through the dynamic symbol, so this definition stands in for it in this test program only.)
static int g_readdir_fail_after = -1;
static int g_readdir_calls = 0;
#define EMBER_READDIR_HOOK 1
extern "C" struct dirent* readdir(DIR* d) {
    static struct dirent* (*real)(DIR*) = reinterpret_cast<struct dirent* (*)(DIR*)>(dlsym(RTLD_NEXT, "readdir"));
    if (g_readdir_fail_after >= 0 && ++g_readdir_calls > g_readdir_fail_after) { errno = EIO; return nullptr; }
    return real(d);
}
extern "C" struct dirent64* readdir64(DIR* d) {
    static struct dirent64* (*real)(DIR*) = reinterpret_cast<struct dirent64* (*)(DIR*)>(dlsym(RTLD_NEXT, "readdir64"));
    if (g_readdir_fail_after >= 0 && ++g_readdir_calls > g_readdir_fail_after) { errno = EIO; return nullptr; }
    return real(d);
}
#endif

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

std::string to_hex_str(const uint8_t* data, size_t len) {
    static constexpr char kHex[16] = {'0','1','2','3','4','5','6','7','8','9','a','b','c','d','e','f'};
    std::string out(len * 2, '0');
    for (size_t i = 0; i < len; ++i) {
        out[i * 2 + 0] = kHex[(data[i] >> 4) & 0xFu];
        out[i * 2 + 1] = kHex[data[i] & 0xFu];
    }
    return out;
}

void test_market_crypto_isolation_and_ui() {
    // 1. FIPS 180-4 SHA-256 NIST test vectors
    check(sha256_hex(reinterpret_cast<const uint8_t*>(""), 0) ==
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "SHA-256 empty string matches NIST vector");
    check(sha256_hex(reinterpret_cast<const uint8_t*>("abc"), 3) ==
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "SHA-256 'abc' matches NIST vector");

    // 2. Runtime version constants & C ABI
    check(ec_runtime_version() == 10300, "ec_runtime_version is 10300");
    check(std::string(ec_runtime_version_ptr(), size_t(ec_runtime_version_len())) == "1.3.0",
          "ec_runtime_version_ptr is 1.3.0");

    // 3. Deterministic Ed25519 dev keypair for signing
    std::array<uint8_t, 32> seed{};
    for (size_t i = 0; i < 32; ++i) seed[i] = uint8_t(i + 1);
    ember::ed25519::PubKey pub{};
    ember::ed25519::PrivKey priv{};
    ember::ed25519::keypair_from_seed(seed, pub, priv);
    const std::string pub_hex = to_hex_str(pub.data(), 32);

    ec_market_reset();
    ec_market_set_enabled(1);
    ec_market_set_dev_pubkey(pub.data());
    ec_set_bootloader_mode(0);

    const std::string good_cart =
        "// @cart.version: 1.0.0\n// @cart.version_code: 100\n"
        "@entry\nfn boot() -> i64 { return 1; }\n"
        "@on_tick\nfn tick() { cls(3); }\n";
    const std::string good_sha = sha256_hex(reinterpret_cast<const uint8_t*>(good_cart.data()), good_cart.size());
    auto icon24 = make_bmp24(24, 24, 15);
    const std::string icon_sha = sha256_hex(icon24.data(), icon24.size());

    // Sign official game release
    const std::string payload = market_canonical_payload(0, "market_demo", "1.0.0", 100, 10000, good_sha, icon_sha);
    ember::ed25519::Sig sig{};
    check(ember::ed25519::sign(reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), pub, priv, sig),
          "ed25519::sign succeeds");
    const std::string sig_hex = to_hex_str(sig.data(), 64);

    const int idx0 = ec_market_add_entry(
        0, "market_demo", "Market Demo", "Official", "ARCADE", "1.0.0", 100, 10000,
        int(good_cart.size()), good_sha.c_str(), icon_sha.c_str(), pub_hex.c_str(), sig_hex.c_str());
    check(idx0 == 0, "ec_market_add_entry accepts valid official game");
    check(ec_market_entry_official(idx0) == 1, "official signature verified in C++");
    check(ec_market_set_entry_icon(idx0, icon24.data(), int(icon24.size())) == 1,
          "ec_market_set_entry_icon accepts valid 24x24 BMP with matching sha256");

    // Tampered icon rejected
    auto bad_icon = icon24;
    bad_icon[60] ^= 0x55;
    check(ec_market_set_entry_icon(idx0, bad_icon.data(), int(bad_icon.size())) == 0,
          "ec_market_set_entry_icon rejects tampered BMP");

    // Tampered signature -> official_verified == 0
    std::string bad_sig = sig_hex;
    bad_sig[0] = (bad_sig[0] == 'a') ? 'b' : 'a';
    const int idx1 = ec_market_add_entry(
        0, "community_cart", "Community Cart", "Bob", "PUZZLE", "1.0.0", 100, 10500,
        int(good_cart.size()), good_sha.c_str(), "none", pub_hex.c_str(), bad_sig.c_str());
    check(idx1 == 1 && ec_market_entry_official(idx1) == 0,
          "tampered signature yields official_verified == 0");

    // Unsigned bootloader entry rejected
    const int bad_boot = ec_market_add_entry(
        1, "launcher", "Bootloader", "Bad", "SYSTEM", "1.3.0", 130, 10200,
        int(good_cart.size()), good_sha.c_str(), "none", "", "");
    check(bad_boot == -1, "unsigned kind=1 bootloader entry rejected");

    // Signed bootloader entry accepted (v1.3.0, vc=130 > 120)
    const std::string boot_payload = market_canonical_payload(1, "launcher", "1.3.0", 130, 10200, good_sha, "none");
    ember::ed25519::Sig boot_sig{};
    check(ember::ed25519::sign(reinterpret_cast<const uint8_t*>(boot_payload.data()), boot_payload.size(), pub, priv, boot_sig),
          "bootloader sign succeeds");
    const std::string boot_sig_hex = to_hex_str(boot_sig.data(), 64);
    const int idx_boot = ec_market_add_entry(
        1, "launcher", "Bootloader", "Ember", "SYSTEM", "1.3.0", 130, 10200,
        int(good_cart.size()), good_sha.c_str(), "none", pub_hex.c_str(), boot_sig_hex.c_str());
    check(idx_boot == 2 && ec_market_entry_official(idx_boot) == 1 && ec_market_entry_kind(idx_boot) == 1,
          "signed official bootloader entry accepted");

    // 4. Download verification gate: SHA-256, compile check, min_runtime, anti-rollback
    check(ec_market_verify_download(idx0, good_cart.data(), int(good_cart.size())) == kMarketErrNone,
          "ec_market_verify_download passes valid cart");
    const std::string wrong_cart = good_cart + "\n// tampered\n";
    check(ec_market_verify_download(idx0, wrong_cart.data(), int(wrong_cart.size())) == kMarketErrHashMismatch,
          "ec_market_verify_download rejects SHA-256 mismatch");
    check(ec_market_verify_download(idx1, good_cart.data(), int(good_cart.size())) == kMarketErrNeedsNewerRuntime,
          "ec_market_verify_download rejects min_runtime_version > runtime_version");

    // Broken Ember syntax with matching SHA-256 must fail dry-run compile check
    const std::string broken_src = "fn broken( { !!! invalid syntax";
    const std::string broken_sha = sha256_hex(reinterpret_cast<const uint8_t*>(broken_src.data()), broken_src.size());
    const int idx_broken = ec_market_add_entry(
        0, "broken_cart", "Broken", "Bob", "TEST", "1.0.0", 100, 10000,
        int(broken_src.size()), broken_sha.c_str(), "none", "", "");
    check(idx_broken == 3, "broken_cart entry registered");
    check(ec_market_verify_download(idx_broken, broken_src.data(), int(broken_src.size())) == kMarketErrCompileFailed,
          "ec_market_verify_download rejects syntax-broken cart via dry-run compile");

    // Bootloader anti-rollback check
    ec_set_bootloader_version_code(130);
    check(ec_market_verify_download(idx_boot, good_cart.data(), int(good_cart.size())) == kMarketErrAntiRollback,
          "ec_market_verify_download enforces anti-rollback on bootloader update");
    ec_set_bootloader_version_code(120);
    check(ec_market_verify_download(idx_boot, good_cart.data(), int(good_cart.size())) == kMarketErrNone,
          "ec_market_verify_download accepts newer signed bootloader update");

    // 5. Strict non-bootloader game isolation
    ec_set_bootloader_mode(0);
    const std::string game_probe = R"(
global g_rt: i64 = 0;
global g_avail: i64 = -1;
global g_cnt: i64 = -1;
global g_ref: i64 = -1;
global g_inst: i64 = -1;
@entry
fn boot() -> i64 {
    g_rt = runtime_version();
    g_avail = market_available();
    g_cnt = market_count();
    g_ref = market_refresh();
    g_inst = market_install(0);
    return 1;
}
@on_tick
fn tick() { cls(0); runtime_draw_version(4, 4); }
)";
    check(load_cart(game_probe) == 0, "non-bootloader probe cart loads");
    {   // a game that asks for a newer console than this one is refused with a plain message; one that asks for this version loads
        const std::string need = "// @cart.min_runtime_version: 10400\n@on_tick\nfn tick() { cls(1); }\n";
        const int rc_new = load_cart(need);
        const std::string dg(ec_diag_ptr(), size_t(ec_diag_len()));
        check(rc_new < 0 && dg.find("this game needs Ember Pocket 1.4.0 or newer; this console is 1.3.0") != std::string::npos,
              "a game that asks for console 1.4.0 is refused with a clear message (" + dg + ")");
        const std::string same = "// @cart.min_runtime_version: 10300\n@on_tick\nfn tick() { cls(1); }\n";
        const int rc_plain = load_cart("@on_tick\nfn tick() { cls(1); }\n");
        check(rc_plain >= 0 && load_cart(same) == rc_plain, "a game that asks for the console it runs on loads (" + std::to_string(rc_plain) + ": " + std::string(ec_diag_ptr(), size_t(ec_diag_len())) + ")");
        check(load_cart(game_probe) == 0, "(the probe cart again)");
    }
    int64_t rt = 0, av = -1, cnt = -1, ref = -1, inst = -1;
    check(debug::read_global_i64("g_rt", &rt) && rt == 10300, "runtime_version returns 10300 in games");
    check(debug::read_global_i64("g_avail", &av) && av == 0, "market_available is 0 in non-bootloader mode");
    check(debug::read_global_i64("g_cnt", &cnt) && cnt == 0, "market_count is 0 in non-bootloader mode");
    check(debug::read_global_i64("g_ref", &ref) && ref == 0, "market_refresh is 0 in non-bootloader mode");
    check(debug::read_global_i64("g_inst", &inst) && inst == 0, "market_install is 0 in non-bootloader mode");
    check(ec_market_take_refresh_request() == 0 && ec_market_take_install_request() == -1,
          "non-bootloader game queues zero host market requests");

    // 6. Bootloader mode + catalog upsert ([GET] -> [PLAY] -> [UPD])
    ec_set_bootloader_mode(1);
    ec_market_set_latest_runtime(10300);
    check(market_installed_status(idx0) == 0, "uninstalled cart status is 0 ([GET])");
    check(ec_catalog_upsert_cart("market_demo", "Market Demo", good_cart.data(), int(good_cart.size()),
                                 100, icon24.data(), int(icon24.size())) == 1,
          "ec_catalog_upsert_cart installs market cart into catalog");
    check(market_installed_status(idx0) == 1, "installed current cart status is 1 ([PLAY])");
    check(ec_catalog_upsert_cart("market_demo", "Market Demo", good_cart.data(), int(good_cart.size()),
                                 50, nullptr, 0) == 1,
          "ec_catalog_upsert_cart updates local version_code to 50");
    check(market_installed_status(idx0) == 2, "outdated installed cart status is 2 ([UPD])");

    // 7. Headless render of embedded launcher.ember in LIBRARY vs MARKET tab
    std::string launcher_src;
    for (int i = 0; i < ec_cart_count(); ++i) {
        std::string nm(ec_cart_name_ptr(i), size_t(ec_cart_name_len(i)));
        if (nm == "launcher") {
            launcher_src.assign(ec_cart_src_ptr(i), size_t(ec_cart_src_len(i)));
            break;
        }
    }
    check(!launcher_src.empty(), "embedded launcher cart found");
    ec_set_scripts_dir(nullptr);
    ec_set_bootloader_mode(1);
    ec_market_set_enabled(1);
    ec_market_set_state(kMarketReady, 0);
    check(load_cart(launcher_src) == 0, "launcher.ember compiles and loads");
    check(ec_tick(0) == 0, "launcher tick 1 (LIBRARY) succeeds");
    const int lib_hash = ec_stat(3);
    // Tap SELECT (bit 7 = 128) and release to toggle to MARKET tab
    check(ec_tick(128) == 0 && ec_tick(0) == 0, "SELECT tap toggles launcher to MARKET tab");
    check(ec_market_take_refresh_request() == 1, "entering MARKET tab requests initial refresh");
    ec_market_set_state(kMarketReady, 0);
    check(ec_tick(0) == 0, "launcher renders MARKET tab with entries and icons");
    const int mkt_hash = ec_stat(3);
    check(mkt_hash != lib_hash, "MARKET tab renders distinct UI from LIBRARY tab");

    // Clean up dev pubkey & state
    ec_market_set_dev_pubkey(nullptr);
    ec_market_reset();
    ec_market_set_enabled(0);
    ec_set_bootloader_mode(0);
}

// Writes the current 160x144 frame as a PPM when EMBER_MKT_SHOT=<dir> is set (visual review aid, never in CI).
void maybe_dump_frame(const char* name) {
    const char* dir = std::getenv("EMBER_MKT_SHOT");
    if (!dir || !*dir) return;
    const int w = ec_width(), h = ec_height();
    const uint8_t* fb = ec_framebuffer();
    const uint8_t* pal = ec_palette_rgba();
    std::ofstream out(std::string(dir) + "/" + name + ".ppm", std::ios::binary);
    out << "P6\n" << w << " " << h << "\n255\n";
    for (int i = 0; i < w * h; ++i) out.write(reinterpret_cast<const char*>(pal + fb[i] * 4), 3);
}

// Bootloader MKT tab: LEFT/RIGHT cycle ALL / OFFICIAL / UPDATES / INSTALLED and the filtered position maps back to the real market index.
void test_market_filter_cycling() {
    std::array<uint8_t, 32> seed{};
    for (size_t i = 0; i < 32; ++i) seed[i] = uint8_t(i + 7);
    ember::ed25519::PubKey pub{};
    ember::ed25519::PrivKey priv{};
    ember::ed25519::keypair_from_seed(seed, pub, priv);
    const std::string pub_hex = to_hex_str(pub.data(), 32);

    ec_set_scripts_dir(nullptr);
    ec_set_bootloader_mode(1);
    ec_set_bootloader_version_code(120);
    ec_market_reset();
    ec_market_set_enabled(1);
    ec_market_set_dev_pubkey(pub.data());

    const std::string cart =
        "// @cart.version: 1.1.0\n// @cart.version_code: 110\n"
        "@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(3); }\n";
    const std::string sha = sha256_hex(reinterpret_cast<const uint8_t*>(cart.data()), cart.size());
    const auto icon_a = make_bmp24(24, 24, 12);
    const auto icon_b = make_bmp24(24, 24, 13);
    const std::string icon_a_sha = sha256_hex(icon_a.data(), icon_a.size());
    const std::string icon_b_sha = sha256_hex(icon_b.data(), icon_b.size());

    auto add = [&](int kind, const char* slug, const char* title, const char* author, const char* tag, const char* ver,
                   int vc, int min_rt, bool official, const std::string& icon_sha) {
        std::string pk, sg;
        if (official) {
            const std::string payload = market_canonical_payload(kind, slug, ver, vc, min_rt, sha, icon_sha);
            ember::ed25519::Sig sig{};
            check(ember::ed25519::sign(reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), pub, priv, sig),
                  "filter test: ed25519::sign succeeds");
            pk = pub_hex;
            sg = to_hex_str(sig.data(), 64);
        }
        return ec_market_add_entry(kind, slug, title, author, tag, ver, vc, min_rt, int(cart.size()),
                                   sha.c_str(), icon_sha.c_str(), pk.c_str(), sg.c_str());
    };
    const int e0 = add(0, "star_hopper", "Star Hopper", "Community", "ACTION", "1.0.0", 100, 10000, false, "none");
    const int e1 = add(0, "glacier_slide", "Glacier Slide", "Ember Team", "PUZZLE", "1.1.0", 110, 10000, true, icon_a_sha);
    const int e2 = add(0, "ember_spark", "Ember Spark", "Ember Team", "ARCADE", "1.0.0", 100, 10000, true, icon_b_sha);
    const int e3 = add(1, "launcher", "Ember Bootloader", "Ember Team", "SYSTEM", "1.3.0", 130, 10200, true, "none");
    check(e0 == 0 && e1 == 1 && e2 == 2 && e3 == 3, "filter test: four market entries added");
    ec_market_set_entry_icon(e1, icon_a.data(), int(icon_a.size()));
    ec_market_set_entry_icon(e2, icon_b.data(), int(icon_b.size()));
    ec_catalog_upsert_cart("glacier_slide", "Glacier Slide", cart.data(), int(cart.size()), 100, nullptr, 0);   // installed v1.0.0: [UPD]
    ec_catalog_upsert_cart("ember_spark", "Ember Spark", cart.data(), int(cart.size()), 100, nullptr, 0);       // installed current: [PLAY]
    check(market_installed_status(e1) == 2 && market_installed_status(e2) == 1 && market_installed_status(e0) == 0 &&
          market_installed_status(e3) == 2, "filter test: statuses are UPD, PLAY, GET, bootloader update");

    std::string launcher_src;
    for (int i = 0; i < ec_cart_count(); ++i) {
        std::string nm(ec_cart_name_ptr(i), size_t(ec_cart_name_len(i)));
        if (nm == "launcher") { launcher_src.assign(ec_cart_src_ptr(i), size_t(ec_cart_src_len(i))); break; }
    }
    check(load_cart(launcher_src) == 0, "filter test: launcher loads");
    ec_tick(0);
    ec_tick(128);
    ec_tick(0);                                      // SELECT tap: MKT tab
    ec_market_take_refresh_request();
    ec_market_set_state(kMarketReady, 0);
    auto filter = [&]() { int64_t v = -1; debug::read_global_i64("g_m_filter", &v); return int(v); };
    auto sel = [&]() { int64_t v = -1; debug::read_global_i64("g_m_sel", &v); return int(v); };
    auto press = [&](int mask) { ec_tick(mask); ec_tick(0); };
    ec_tick(0);
    check(filter() == 0, "filter test: MKT tab opens on ALL");
    maybe_dump_frame("filter_all");

    // Bit masks: LEFT=1 (bit 0), RIGHT=2 (bit 1), UP=4 (bit 2), DOWN=8 (bit 3), A=16 (bit 4)
    press(2);
    check(filter() == 1, "RIGHT cycles to OFFICIAL");
    maybe_dump_frame("filter_official");
    press(2);
    check(filter() == 2, "RIGHT cycles to UPDATES");
    maybe_dump_frame("filter_updates");
    press(2);
    check(filter() == 3, "RIGHT cycles to INSTALLED");
    maybe_dump_frame("filter_installed");
    press(2);
    check(filter() == 0, "RIGHT wraps INSTALLED back to ALL");
    press(1);
    check(filter() == 3, "LEFT wraps ALL back to INSTALLED");

    // UPDATES lists only glacier_slide (real index 1); A queues exactly that install
    press(1);
    check(filter() == 2 && sel() == 0, "LEFT from INSTALLED reaches UPDATES with the cursor reset");
    ec_market_take_install_request();
    press(16);
    check(ec_market_take_install_request() == e1, "A on the first UPDATES row installs the real market index of the update");
    ec_market_set_state(kMarketReady, 0);

    // OFFICIAL lists indices 1,2,3: DOWN twice reaches the bootloader (kind 1 -> index 3)
    press(1);
    press(1);
    check(filter() == 0, "two LEFTs return to ALL");
    press(2);
    check(filter() == 1, "RIGHT to OFFICIAL again");
    press(8);
    press(8);
    check(sel() == 2, "DOWN moves through the filtered list");
    press(16);
    check(ec_market_take_install_request() == e3, "A on the third OFFICIAL row installs the bootloader entry (real index 3)");
    ec_market_set_state(kMarketReady, 0);

    // UP/DOWN no longer cycle the filter and LEFT/RIGHT no longer move the cursor
    check(filter() == 1 && sel() == 2, "UP/DOWN keep the filter; cursor stays inside the filtered list");

    // Empty filter: with nothing installed the INSTALLED view is empty and helpful, and A is inert
    ec_market_clear_entries();
    ec_market_set_state(kMarketReady, 0);
    ec_tick(0);
    maybe_dump_frame("market_empty");
    ec_market_set_state(kMarketError, kMarketErrNetwork);
    ec_tick(0);
    maybe_dump_frame("market_offline");

    ec_market_set_dev_pubkey(nullptr);
    ec_market_reset();
    ec_market_set_enabled(0);
    ec_set_bootloader_mode(0);
}

// Tests: (1) MARKET tile at slot 0 in LIB when online, hidden when offline;
//        (2) Pre-loaded shipped carts linked to official market entries (baseline + signed update + hijack rejection).
void test_market_tile_and_linked_shipped() {
    std::string launcher_src;
    for (int i = 0; i < ec_cart_count(); ++i) {
        std::string nm(ec_cart_name_ptr(i), size_t(ec_cart_name_len(i)));
        if (nm == "launcher") { launcher_src.assign(ec_cart_src_ptr(i), size_t(ec_cart_src_len(i))); break; }
    }
    check(!launcher_src.empty(), "market tile test: launcher embedded");

    auto tab_of = [&]() { int64_t v = -1; debug::read_global_i64("g_tab", &v); return int(v); };
    auto gsel_of = [&]() { int64_t v = -1; debug::read_global_i64("g_sel", &v); return int(v); };
    auto press = [&](int mask) { ec_tick(mask); ec_tick(0); };

    // 1. Offline (market_available == 0): slot 0 is the first game cart (NOT market tile)
    ec_set_scripts_dir(nullptr);
    ec_set_bootloader_mode(1);
    ec_market_reset();
    ec_market_set_enabled(0);
    catalog_clear_pending_launch();
    check(load_cart(launcher_src) == 0, "market tile test: offline launcher loads");
    ec_tick(0);
    const int offline_hash = ec_stat(3);
    press(16);  // A on slot 0 launches first embedded cart directly
    char name_buf[64] = {};
    const int launched_offline = ec_take_pending_launch(name_buf, int(sizeof name_buf));
    check(launched_offline == 0 && tab_of() == 0, "offline slot 0 launches cart 0 and never opens MKT");

    // 2. Online (market_available != 0): slot 0 is MARKET tile; A opens MKT; B returns to LIB; RIGHT+A launches cart 0
    ec_set_scripts_dir(nullptr);
    ec_set_bootloader_mode(1);
    ec_market_reset();
    ec_market_set_enabled(1);
    ec_market_set_state(kMarketReady, 0);
    catalog_clear_pending_launch();
    check(load_cart(launcher_src) == 0, "market tile test: online launcher loads");
    ec_tick(0);
    const int online_lib_hash = ec_stat(3);
    check(online_lib_hash != offline_hash, "online LIB renders distinct Market storefront tile at slot 0");
    maybe_dump_frame("lib_market_tile");

    check(gsel_of() == 1 && tab_of() == 0, "the mark begins on the first game, beside the tile of the Market");
    press(16);  // the first press of A is a game, never the Market
    char name_first[64] = {};
    check(ec_take_pending_launch(name_first, int(sizeof name_first)) == 0 && std::string(name_first) == std::string(name_buf) && tab_of() == 0,
          "A at once starts the first game");
    press(1);   // LEFT (bit 0 = 1): the tile of the Market
    check(gsel_of() == 0, "LEFT moves from the first game to the tile of the Market");
    press(16);  // A on slot 0 opens MKT tab and requests initial refresh
    check(tab_of() == 1, "pressing A on slot 0 opens MKT tab");
    check(ec_market_take_refresh_request() == 1, "opening MKT via slot 0 queues catalog refresh");
    check(ec_has_pending_launch() == 0, "opening MKT via slot 0 does not launch a cart");
    ec_market_set_state(kMarketReady, 0);

    press(32);  // B (bit 5 = 32) returns from MKT to LIB grid
    check(tab_of() == 0, "pressing B in MKT returns to LIB grid");

    press(2);   // RIGHT (bit 1 = 2) moves from slot 0 (MARKET) to slot 1 (cart 0)
    check(gsel_of() == 1, "RIGHT moves from MARKET tile to first game cart (slot 1)");
    press(16);  // A launches cart 0
    char name_buf2[64] = {};
    const int launched_online = ec_take_pending_launch(name_buf2, int(sizeof name_buf2));
    check(launched_online == 0 && std::string(name_buf2) == std::string(name_buf),
          "slot 1 in online LIB launches the exact same first cart as slot 0 offline");

    // 3. Linked pre-loaded shipped carts (baseline + hijack rejection + signed official update)
    const char* bsrc = nullptr;
    size_t blen = 0;
    int bvc = 0;
    check(catalog_is_builtin_cart("last_ember", 10), "last_ember recognized as pre-loaded built-in cart");
    check(!catalog_is_builtin_cart("ember_spark", 11), "community cart not treated as built-in");
    check(catalog_builtin_baseline("last_ember", 10, &bsrc, &blen, &bvc) && bsrc && blen > 0 && bvc == 100,
          "last_ember built-in baseline reports version_code 100");

    std::array<uint8_t, 32> seed{};
    for (size_t i = 0; i < 32; ++i) seed[i] = uint8_t(i + 21);
    ember::ed25519::PubKey pub{};
    ember::ed25519::PrivKey priv{};
    ember::ed25519::keypair_from_seed(seed, pub, priv);
    const std::string pub_hex = to_hex_str(pub.data(), 32);

    ec_set_scripts_dir(nullptr);
    ec_market_reset();
    ec_market_set_enabled(1);
    ec_market_set_dev_pubkey(pub.data());

    const std::string bsha = sha256_hex(reinterpret_cast<const uint8_t*>(bsrc), blen);
    // 3a. Linked official baseline (exact compiled-in sha256 at vc 100) verifies as official & [PLAY]
    const int idx_base = ec_market_add_entry(
        0, "last_ember", "Last Ember", "Ember Team", "ACTION", "1.0.0", 100, 10000,
        int(blen), bsha.c_str(), "none", "", "");
    check(idx_base == 0 && ec_market_entry_official(idx_base) == 1,
          "linked baseline entry for last_ember verifies as official via compiled-in sha256");
    check(market_installed_status(idx_base) == 1 && market_installed_version_code(idx_base) == 100,
          "linked baseline entry reports installed [PLAY] at version_code 100");

    // 3b. Unsigned spoof trying to bump last_ember to vc 200 is rejected
    const std::string spoof_cart =
        "// @cart.version: 2.0.0\n// @cart.version_code: 200\n"
        "@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(9); }\n";
    const std::string spoof_sha = sha256_hex(reinterpret_cast<const uint8_t*>(spoof_cart.data()), spoof_cart.size());
    const int idx_spoof = ec_market_add_entry(
        0, "last_ember", "Fake Last Ember", "Mallory", "ACTION", "2.0.0", 200, 10000,
        int(spoof_cart.size()), spoof_sha.c_str(), "none", "", "");
    check(idx_spoof == 1 && ec_market_entry_official(idx_spoof) == 0,
          "unsigned last_ember v2.0.0 is NOT marked official");
    check(market_installed_status(idx_spoof) == 1,
          "unsigned spoof does NOT advertise [UPD] over pre-loaded official cart");
    check(market_request_install(idx_spoof) == 0,
          "market_request_install refuses unsigned override of pre-loaded cart");
    check(ec_market_verify_download(idx_spoof, spoof_cart.data(), int(spoof_cart.size())) == kMarketErrBadSig,
          "ec_market_verify_download rejects unsigned override of pre-loaded cart with kMarketErrBadSig");

    // 3c. Signed official v1.1.0 (vc 110) update for last_ember advertises [UPD] and verifies cleanly
    const std::string upd_cart =
        "// @cart.version: 1.1.0\n// @cart.version_code: 110\n"
        "@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(2); }\n";
    const std::string upd_sha = sha256_hex(reinterpret_cast<const uint8_t*>(upd_cart.data()), upd_cart.size());
    const std::string upd_payload = market_canonical_payload(0, "last_ember", "1.1.0", 110, 10000, upd_sha, "none");
    ember::ed25519::Sig upd_sig{};
    check(ember::ed25519::sign(reinterpret_cast<const uint8_t*>(upd_payload.data()), upd_payload.size(), pub, priv, upd_sig),
          "sign official last_ember v1.1.0 update");
    const std::string upd_sig_hex = to_hex_str(upd_sig.data(), 64);
    const int idx_upd = ec_market_add_entry(
        0, "last_ember", "Last Ember", "Ember Team", "ACTION", "1.1.0", 110, 10000,
        int(upd_cart.size()), upd_sha.c_str(), "none", pub_hex.c_str(), upd_sig_hex.c_str());
    check(idx_upd == 2 && ec_market_entry_official(idx_upd) == 1,
          "signed official last_ember v1.1.0 verifies as official");
    check(market_installed_status(idx_upd) == 2,
          "signed official last_ember v1.1.0 advertises [UPD] over baseline vc 100");
    check(ec_market_verify_download(idx_upd, upd_cart.data(), int(upd_cart.size())) == kMarketErrNone,
          "ec_market_verify_download accepts signed official last_ember v1.1.0 update");
    check(ec_catalog_upsert_cart("last_ember", "Last Ember", upd_cart.data(), int(upd_cart.size()),
                                 110, nullptr, 0) == 1,
          "upserting signed last_ember v1.1.0 succeeds");
    check(market_installed_status(idx_upd) == 1 && market_installed_version_code(idx_upd) == 110,
          "after update last_ember reports [PLAY] at version_code 110");

    ec_market_set_dev_pubkey(nullptr);
    ec_market_reset();
    ec_market_set_enabled(0);
    ec_set_bootloader_mode(0);
    ec_set_scripts_dir(nullptr);
}

// A read error part-way through the games folder must not end the program: the carts found so far stay listed.
void test_catalog_read_error() {
#ifdef EMBER_READDIR_HOOK
    const fs::path dir = fs::temp_directory_path() / ("ember_catalog_eio_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::vector<fs::path> files;
    for (int i = 0; i < 6; ++i) {
        files.push_back(dir / ("cart" + std::to_string(i) + ".ember"));
        write_text(files.back(), "@on_tick\nfn tick() { cls(1) }\n");
    }
    ec_set_scripts_dir(nullptr);
    check(ec_set_scripts_dir(dir.string().c_str()) == 1 && catalog_count() == 6, "an intact games folder lists its 6 carts");
    bool threw = false;
    int rc = -1;
    g_readdir_calls = 0;
    g_readdir_fail_after = 5;
    try { rc = ec_set_scripts_dir(dir.string().c_str()); } catch (...) { threw = true; }
    g_readdir_fail_after = -1;
    check(!threw, "a read error part-way through the games folder does not throw out of the catalog scan");
    check(!threw && rc == 1 && catalog_count() >= 1 && catalog_count() < 6,
          "the carts read before the error stay listed (" + std::to_string(catalog_count()) + " of 6)");
    ec_set_scripts_dir(nullptr);
    for (const fs::path& f : files) fs::remove(f, ec);
    fs::remove(dir, ec);
#endif
}

// What a Market entry may replace in the games folder: nothing the user put there, and an official install only
// by an official, newer entry. A community install may still be updated by a community entry.
void test_market_install_guards() {
    const fs::path dir = fs::temp_directory_path() / ("ember_install_guard_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string body = "// @cart.version: 1.2.0\n// @cart.version_code: 120\n@on_tick\nfn tick() { cls(1) }\n";
    write_text(dir / "mine.ember", body);   // the user's own game: no record
    write_text(dir / "offi.ember", body);   // installed from the Market as official
    write_text(dir / "comm.ember", body);   // installed from the Market as community
    write_text(dir / ".market_meta.json",
               "{\n \"offi\": { \"version\": \"1.2.0\", \"version_code\": 120, \"official\": true },\n"
               " \"comm\": { \"version\": \"1.2.0\", \"version_code\": 120, \"official\": false,\n"
               // text and deeper objects that only look like the records of other games: "mine" has no record of its own, "offi" has one
               "   \"note\": \"mine\", \"x\": { \"official\": true }, \"also\": { \"offi\": { \"official\": false, \"version_code\": 5 } } }\n}\n");

    std::array<uint8_t, 32> seed{};
    for (size_t i = 0; i < 32; ++i) seed[i] = uint8_t(i + 51);
    ember::ed25519::PubKey pub{};
    ember::ed25519::PrivKey priv{};
    ember::ed25519::keypair_from_seed(seed, pub, priv);
    const std::string pub_hex = to_hex_str(pub.data(), 32);

    ec_set_scripts_dir(nullptr);
    ec_market_reset();
    ec_market_set_enabled(1);
    ec_market_set_dev_pubkey(pub.data());
    ec_set_bootloader_mode(1);
    check(ec_set_scripts_dir(dir.string().c_str()) == 1, "install guards: games folder opens");

    const std::string src = "// @cart.version: 9.0.0\n// @cart.version_code: 900\n@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(2); }\n";
    const std::string sha = sha256_hex(reinterpret_cast<const uint8_t*>(src.data()), src.size());
    // an entry for `slug` at `vc`, signed by the (test) official key or not
    auto add = [&](const char* slug, int vc, bool sign) {
        std::string sig_hex;
        if (sign) {
            const std::string pl = market_canonical_payload(0, slug, "9.0.0", vc, 10000, sha, "none");
            ember::ed25519::Sig sg{};
            ember::ed25519::sign(reinterpret_cast<const uint8_t*>(pl.data()), pl.size(), pub, priv, sg);
            sig_hex = to_hex_str(sg.data(), 64);
        }
        return ec_market_add_entry(0, slug, "Game", "Somebody", "GAME", "9.0.0", vc, 10000, int(src.size()), sha.c_str(), "none",
                                   sign ? pub_hex.c_str() : "", sig_hex.c_str());
    };
    auto drain = [] { market_take_install_request(); };

    const int comm_ok = add("comm", 900, false);
    check(market_request_install(comm_ok) == 1, "a community entry may still update a community install");
    drain();
    check(ec_market_verify_download(comm_ok, src.data(), int(src.size())) == kMarketErrNone, "... and its download verifies");
    check(market_installed_status(comm_ok) == 2, "... and offers the update");

    const int mine_c = add("mine", 900, false);
    check(market_request_install(mine_c) == 0, "no community entry may replace the user's own game");
    check(ec_market_verify_download(mine_c, src.data(), int(src.size())) != kMarketErrNone, "... its download is refused too");
    check(market_installed_status(mine_c) == 1, "... and it offers no update");
    const int mine_o = add("mine", 901, true);
    check(market_request_install(mine_o) == 0, "no entry, signed or not, replaces a game without a Market record");

    const int offi_c = add("offi", 900, false);
    check(market_request_install(offi_c) == 0, "no community entry may replace an official install");
    check(ec_market_verify_download(offi_c, src.data(), int(src.size())) != kMarketErrNone, "... its download is refused too");
    check(market_installed_status(offi_c) == 1, "... and it offers no update");
    const int offi_old = add("offi", 120, true);
    check(market_request_install(offi_old) == 0, "an official entry of the same version does not replace an official install");
    const int offi_new = add("offi", 900, true);
    check(market_request_install(offi_new) == 1, "a newer official entry updates an official install");
    drain();
    check(ec_market_verify_download(offi_new, src.data(), int(src.size())) == kMarketErrNone, "... and its download verifies");
    check(market_installed_status(offi_new) == 2, "... and offers the update");

    ec_set_bootloader_mode(0);
    ec_market_set_dev_pubkey(nullptr);
    ec_market_reset();
    ec_market_set_enabled(0);
    ec_set_scripts_dir(nullptr);
    for (const char* f : {"mine.ember", "offi.ember", "comm.ember", ".market_meta.json"}) fs::remove(dir / f, ec);
    fs::remove(dir, ec);
}

// The signed Market carts shipped in the repository must verify against the key this program pins (and no other key):
// a test that sets its own key would not notice a pinned key that fell behind a key rotation.
std::string g_repo;

std::string meta_str(const std::string& j, const std::string& key) {
    const size_t k = j.find("\"" + key + "\"");
    if (k == std::string::npos) return std::string();
    const size_t q1 = j.find('"', j.find(':', k) + 1);
    const size_t q2 = q1 == std::string::npos ? q1 : j.find('"', q1 + 1);
    return q2 == std::string::npos ? std::string() : j.substr(q1 + 1, q2 - q1 - 1);
}
int meta_int(const std::string& j, const std::string& key) {
    const size_t k = j.find("\"" + key + "\"");
    if (k == std::string::npos) return 0;
    return std::atoi(j.c_str() + j.find(':', k) + 1);
}
std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void test_shipped_market_carts_verify_against_pinned_key() {
    if (g_repo.empty()) return;
    ec_market_reset();
    ec_market_set_enabled(1);
    ec_market_set_dev_pubkey(nullptr);   // only the pinned key counts here
    ember::ed25519::PubKey pinned{};
    std::memcpy(pinned.data(), kOfficialReleasePubKey, 32);
    const std::string pinned_hex = to_hex_str(pinned.data(), 32);
    int seen = 0;
    std::error_code ec;
    for (const fs::directory_entry& de : fs::directory_iterator(fs::path(g_repo) / "market" / "carts", ec)) {
        const fs::path dir = de.path();
        const std::string meta = slurp(dir / "meta.json");
        if (meta.empty()) continue;
        ++seen;
        const std::string name = dir.filename().string();
        const std::string cart = slurp(dir / "cart.ember");
        const std::string icon = slurp(dir / "icon.bmp");
        const std::string sha = sha256_hex(reinterpret_cast<const uint8_t*>(cart.data()), cart.size());
        check(meta_str(meta, "pubkey") == pinned_hex, "market/carts/" + name + ": meta.json names the pinned key");
        check(meta_str(meta, "sha256") == sha, "market/carts/" + name + ": meta.json hash is the cart's hash");
        const std::string icon_sha = icon.empty() ? std::string("none") : sha256_hex(reinterpret_cast<const uint8_t*>(icon.data()), icon.size());
        const std::string pl = market_canonical_payload(meta_str(meta, "kind") == "bootloader" ? 1 : 0, meta_str(meta, "slug"),
                                                        meta_str(meta, "version"), meta_int(meta, "version_code"),
                                                        meta_int(meta, "min_runtime_version"), sha, icon_sha);
        ember::ed25519::Sig sig{};
        const std::string sh = meta_str(meta, "signature");
        bool parsed = sh.size() == 128;
        for (size_t i = 0; parsed && i < 64; ++i) {
            const int hi = std::isxdigit(uint8_t(sh[2 * i])) ? std::stoi(sh.substr(2 * i, 2), nullptr, 16) : -1;
            if (hi < 0) parsed = false; else sig[i] = uint8_t(hi);
        }
        check(parsed && ember::ed25519::verify(sig, reinterpret_cast<const uint8_t*>(pl.data()), pl.size(), pinned),
              "market/carts/" + name + ": the signature verifies against the key pinned in the program");
        // the path the program takes: an entry built from meta.json, counted official with no test key set
        const int idx = ec_market_add_entry(meta_str(meta, "kind") == "bootloader" ? 1 : 0, meta_str(meta, "slug").c_str(), "Title", "Author", "GAME",
                                            meta_str(meta, "version").c_str(), meta_int(meta, "version_code"), meta_int(meta, "min_runtime_version"),
                                            meta_int(meta, "size_bytes"), meta_str(meta, "sha256").c_str(), meta_str(meta, "icon_sha256").c_str(),
                                            meta_str(meta, "pubkey").c_str(), meta_str(meta, "signature").c_str());
        check(idx >= 0 && ec_market_entry_official(idx) == 1, "market/carts/" + name + ": the entry built from meta.json counts as official");
    }
    check(seen >= 3, "market/carts: the three shipped signed carts were checked");
    ec_market_reset();
    ec_market_set_enabled(0);
}

void test_global_leaderboards() {
    ec_lb_reset();
    ec_set_bootloader_mode(0);

    // 1. Pure tag, board, slug, and score validation
    std::string norm;
    check(lb_validate_and_normalize_tag("CONNOR", 6, norm) && norm == "CONNOR", "tag CONNOR accepted");
    check(lb_validate_and_normalize_tag("connor", 6, norm) && norm == "CONNOR", "lowercase connor auto-uppercased");
    check(lb_validate_and_normalize_tag("P1-ACE", 6, norm) && norm == "P1-ACE", "tag P1-ACE accepted");
    check(lb_validate_and_normalize_tag("ACE_99", 6, norm) && norm == "ACE_99", "tag ACE_99 accepted");
    check(lb_validate_and_normalize_tag("123", 3, norm) && norm == "123", "3-char tag accepted");
    check(lb_validate_and_normalize_tag("12345678", 8, norm) && norm == "12345678", "8-char tag accepted");
    check(!lb_validate_and_normalize_tag("AB", 2, norm), "2-char tag AB rejected");
    check(!lb_validate_and_normalize_tag("ABCDEFGHI", 9, norm), "9-char tag ABCDEFGHI rejected");
    check(!lb_validate_and_normalize_tag("bad!tag", 7, norm), "bad!tag with exclamation rejected");
    check(!lb_validate_and_normalize_tag("A B", 3, norm), "tag with space rejected");
    check(!lb_validate_and_normalize_tag("", 0, norm), "empty tag rejected");

    check(lb_is_valid_board("main", 4), "board main valid");
    check(lb_is_valid_board("hard_mode-1", 11), "board hard_mode-1 valid");
    check(!lb_is_valid_board("MAIN", 4), "uppercase board rejected");
    check(!lb_is_valid_board("../etc", 6), "traversal board rejected");
    check(!lb_is_valid_board("12345678901234567", 17), "17-char board rejected");

    check(lb_is_valid_game_slug("ember_spark", 11), "game slug ember_spark valid");
    check(!lb_is_valid_game_slug("launcher", 8), "bootloader slug launcher rejected");
    check(!lb_is_valid_game_slug("bootloader", 10), "bootloader slug bootloader rejected");
    check(!lb_is_valid_game_slug("../bad", 6), "traversal slug rejected");

    check(lb_is_valid_score(0) && lb_is_valid_score(2000000000LL) && lb_is_valid_score(-2000000000LL),
          "bounded scores accepted");
    check(!lb_is_valid_score(2000000001LL) && !lb_is_valid_score(-2000000001LL),
          "out-of-range scores rejected");

    // 2. Unlinked cart & offline fail-closed in Ember script
    const std::string lb_probe = R"(
global g_avail: i64 = -1;
global g_sub_bad1: i64 = -1;
global g_sub_bad2: i64 = -1;
global g_sub_bad3: i64 = -1;
global g_sub_ok: i64 = -1;
global g_fetch_ok: i64 = -1;
global g_status: i64 = -1;
global g_cnt: i64 = -1;
global g_r0: i64 = -1;
global g_s0: i64 = -1;
global g_c0: i64 = -1;
global g_my_rank: i64 = -1;
global g_draw_w: i64 = -1;

@entry
fn boot() -> i64 {
    g_avail = lb_available();
    g_sub_bad1 = lb_submit("AB", 100);
    g_sub_bad2 = lb_submit("ABCDEFGHI", 100);
    g_sub_bad3 = lb_submit("bad!tag", 100);
    g_sub_ok = lb_submit("connor", 9500);
    return 1;
}

@on_tick
fn tick() {
    cls(0);
    g_avail = lb_available();
    g_status = lb_status();
    g_cnt = lb_count();
    g_r0 = lb_rank(0);
    g_s0 = lb_score(0);
    g_c0 = lb_name_char(0, 0);
    g_my_rank = lb_my_rank();
    g_draw_w = lb_draw_name(0, 8, 8);
    if (btnp(4)) {
        g_fetch_ok = lb_fetch("hard");
    }
}
)";

    // Case A: Offline (enabled=0), even with a linked slug -> lb_available() == 0
    ec_lb_set_enabled(0);
    check(ec_lb_set_cart("ember_spark", "", 100) == 1, "ec_lb_set_cart accepts valid game slug");
    check(load_cart(lb_probe) == 0, "lb probe compiles offline");
    int64_t v = -1;
    check(debug::read_global_i64("g_avail", &v) && v == 0, "offline lb_available() == 0");
    check(debug::read_global_i64("g_sub_ok", &v) && v == 0, "offline lb_submit() returns 0");
    check(ec_lb_take_request() == kLbReqNone, "offline queues zero host requests");
    check(ec_tick(16) == 0, "offline tick with lb_fetch does not trap");
    check(ec_lb_take_request() == kLbReqNone, "offline lb_fetch queues zero host requests");

    // Case B: Online (enabled=1), unlinked local draft -> lb_available() == 0
    ec_lb_set_enabled(1);
    ec_lb_clear_cart();
    check(load_cart(lb_probe) == 0, "lb probe compiles as unlinked draft");
    check(debug::read_global_i64("g_avail", &v) && v == 0, "unlinked draft lb_available() == 0");
    check(debug::read_global_i64("g_sub_ok", &v) && v == 0, "unlinked draft lb_submit() returns 0");
    check(ec_lb_take_request() == kLbReqNone, "unlinked draft queues zero host requests");

    // Case C: Online + bootloader mode -> lb_available() == 0
    ec_set_bootloader_mode(1);
    check(ec_lb_set_cart("ember_spark", "", 100) == 1, "cart slug set");
    check(ec_lb_available() == 0, "ec_lb_available() == 0 in bootloader mode");
    ec_set_bootloader_mode(0);

    // Case D: Online + linked market-synced cart -> full submit/fetch roundtrip
    const std::string sha(64, 'a');
    check(ec_lb_set_cart("ember_spark", sha.c_str(), 105) == 1, "linked ember_spark cart");
    check(ec_lb_available() == 1, "ec_lb_available() == 1 for linked market cart");
    check(load_cart(lb_probe) == 0, "lb probe compiles for linked cart");
    check(debug::read_global_i64("g_avail", &v) && v == 1, "linked cart lb_available() == 1");
    check(debug::read_global_i64("g_sub_bad1", &v) && v == 0, "lb_submit('AB') rejected");
    check(debug::read_global_i64("g_sub_bad2", &v) && v == 0, "lb_submit('ABCDEFGHI') rejected");
    check(debug::read_global_i64("g_sub_bad3", &v) && v == 0, "lb_submit('bad!tag') rejected");
    check(debug::read_global_i64("g_sub_ok", &v) && v == 1, "lb_submit('connor', 9500) queued");

    check(ec_lb_take_request() == kLbReqSubmit, "host takes pending submit request");
    check(std::string(ec_lb_req_slug_ptr(), size_t(ec_lb_req_slug_len())) == "ember_spark", "req slug matches");
    check(std::string(ec_lb_req_board_ptr(), size_t(ec_lb_req_board_len())) == "main", "req board defaults to main");
    check(std::string(ec_lb_req_tag_ptr(), size_t(ec_lb_req_tag_len())) == "CONNOR", "req tag auto-uppercased");
    check(ec_lb_req_score() == 9500, "req score matches 9500");
    check(std::string(ec_lb_req_sha256_ptr(), size_t(ec_lb_req_sha256_len())) == sha, "req sha256 matches");
    check(ec_lb_req_version_code() == 105, "req version_code matches 105");
    check(ec_lb_take_request() == kLbReqNone, "taking request drains queue");

    // Host pushes leaderboard response back into core
    ec_lb_clear_entries();
    check(ec_lb_add_entry(1, "P1-ACE", 12000) == 0, "host adds entry 0");
    check(ec_lb_add_entry(2, "CONNOR", 9500) == 1, "host adds entry 1");
    check(ec_lb_add_entry(3, "bad!", 5000) == -1, "host rejects invalid tag in ec_lb_add_entry");
    ec_lb_set_my_rank(2);
    ec_lb_set_status(kLbStatusReady);

    check(ec_tick(16) == 0, "tick reads cached entries and triggers lb_fetch('hard')");
    check(debug::read_global_i64("g_status", &v) && v == kLbStatusReady, "lb_status() == ready");
    check(debug::read_global_i64("g_cnt", &v) && v == 2, "lb_count() == 2");
    check(debug::read_global_i64("g_r0", &v) && v == 1, "lb_rank(0) == 1");
    check(debug::read_global_i64("g_s0", &v) && v == 12000, "lb_score(0) == 12000");
    check(debug::read_global_i64("g_c0", &v) && v == 'P', "lb_name_char(0, 0) == 'P'");
    check(debug::read_global_i64("g_my_rank", &v) && v == 2, "lb_my_rank() == 2");
    check(debug::read_global_i64("g_draw_w", &v) && v > 0, "lb_draw_name(0, 8, 8) draws pixels");
    check(debug::read_global_i64("g_fetch_ok", &v) && v == 1, "lb_fetch('hard') queued");
    check(ec_lb_take_request() == kLbReqFetch, "host takes pending fetch request");
    check(std::string(ec_lb_req_board_ptr(), size_t(ec_lb_req_board_len())) == "hard", "fetch board is 'hard'");

    // Switching cart clears previous leaderboard state
    check(ec_lb_set_cart("star_hopper", "", 100) == 1, "switch to star_hopper");
    check(lb_entry_count() == 0 && lb_get_my_rank() == 0 && lb_get_status() == kLbStatusIdle,
          "switching cart clears cached leaderboard entries and rank");

    // Clean up
    ec_lb_reset();
    ec_lb_set_enabled(0);
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i + 1 < argc; ++i) if (std::string(argv[i]) == "--repo") g_repo = argv[i + 1];
    std::string why;
    check(debug::validate_native_shapes(&why), "validate_native_shapes: " + why);
    check(debug::console_native_names().size() == 160, "160 console natives registered");
    test_bmp_decoder();
    test_path_validation();
    test_embedded_catalog_and_launch();
    test_host_scripts_dir_and_sandbox();
    test_market_crypto_isolation_and_ui();
    test_market_filter_cycling();
    test_market_tile_and_linked_shipped();
    test_catalog_read_error();
    test_market_install_guards();
    test_shipped_market_carts_verify_against_pinned_key();
    test_global_leaderboards();
    std::printf("console_bootloader_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
