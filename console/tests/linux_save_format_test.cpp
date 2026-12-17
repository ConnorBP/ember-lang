// console/tests/linux_save_format_test.cpp - Unit tests for native binary .epsav format
// and per-cart save path isolation (sibling local/market .epsav, builtin .epsav, legacy .sav migration).
#include "../native/save_format.hpp"

#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace ls = ember::linux_save;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const char* msg) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "FAIL: %s\n", msg);
    }
}

void write_raw(const fs::path& p, const std::string& content) {
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(content.data(), std::streamsize(content.size()));
}

void test_crc32_known_vector() {
    const uint8_t vec[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    const uint32_t crc = ls::crc32_update(0xFFFFFFFFu, vec, sizeof(vec)) ^ 0xFFFFFFFFu;
    check(crc == 0xCBF43926u, "IEEE CRC-32 matches standard check value 0xCBF43926 for '123456789'");
}

void test_binary_roundtrip_and_layout() {
    int32_t in_slots[64] = {};
    in_slots[0] = 1337;
    in_slots[1] = -1;
    in_slots[2] = INT32_MAX;
    in_slots[3] = INT32_MIN;
    in_slots[17] = 0x12345678;
    in_slots[63] = -987654321;

    std::vector<uint8_t> buf;
    check(ls::encode_epsav(in_slots, 64, buf), "encode_epsav succeeds for 64 slots");
    check(buf.size() == 276, "64-slot .epsav is exactly 276 bytes (20B header + 256B payload)");
    check(buf[0] == 'E' && buf[1] == 'P' && buf[2] == 'S' && buf[3] == 'V', "magic is EPSV");
    check(ls::read_u16_le(buf.data() + 4) == 1, "version == 1 (LE)");
    check(ls::read_u16_le(buf.data() + 6) == 0, "flags == 0 (LE)");
    check(ls::read_u32_le(buf.data() + 8) == 64, "slot_count == 64 (LE)");
    check(ls::read_u32_le(buf.data() + 12) == 0, "reserved == 0 (LE)");
    // Verify little-endian byte ordering of slot 17 (0x12345678 -> 78 56 34 12).
    const size_t off17 = ls::kHeaderBytes + 17 * 4;
    check(buf[off17] == 0x78 && buf[off17 + 1] == 0x56 && buf[off17 + 2] == 0x34 && buf[off17 + 3] == 0x12,
          "slot payload encoded in explicit little-endian byte order");

    int32_t out_slots[64] = {};
    uint32_t decoded_count = 0;
    check(ls::decode_epsav(buf.data(), buf.size(), out_slots, 64, &decoded_count), "decode_epsav succeeds");
    check(decoded_count == 64, "decoded slot_count == 64");
    bool all_eq = true;
    for (int i = 0; i < 64; ++i) {
        if (out_slots[i] != in_slots[i]) all_eq = false;
    }
    check(all_eq, "all 64 int32_t slots round-trip identically");

    // Partial-slot binary (e.g. 8 slots -> 52 bytes) zero-pads remaining slots cleanly.
    std::vector<uint8_t> small_buf;
    check(ls::encode_epsav(in_slots, 8, small_buf), "encode_epsav succeeds for 8 slots");
    check(small_buf.size() == 52, "8-slot .epsav is 52 bytes");
    int32_t padded[64];
    std::memset(padded, 0x5A, sizeof(padded));
    check(ls::decode_epsav(small_buf.data(), small_buf.size(), padded, 64, &decoded_count),
          "decode_epsav decodes 8-slot save into 64-slot buffer");
    check(decoded_count == 8 && padded[0] == 1337 && padded[3] == INT32_MIN && padded[8] == 0 && padded[63] == 0,
          "short .epsav zero-pads slots beyond slot_count");
}

void test_corruption_rejection() {
    int32_t slots[64] = {};
    slots[0] = 42;
    slots[5] = -777;
    std::vector<uint8_t> good;
    check(ls::encode_epsav(slots, 64, good), "encode baseline");

    int32_t out[64] = {};

    // 1. Flip a bit in magic
    {
        auto bad = good;
        bad[0] ^= 0x01;
        check(!ls::decode_epsav(bad.data(), bad.size(), out, 64), "rejects bad magic");
    }
    // 2. Flip a bit in version (even if CRC recomputed)
    {
        auto bad = good;
        ls::write_u16_le(bad.data() + 4, 2);
        ls::write_u32_le(bad.data() + 16, ls::crc32_header_and_payload(bad.data(), bad.size()));
        check(!ls::decode_epsav(bad.data(), bad.size(), out, 64), "rejects unsupported version 2");
    }
    // 3. Non-zero flags (even if CRC recomputed)
    {
        auto bad = good;
        ls::write_u16_le(bad.data() + 6, 1);
        ls::write_u32_le(bad.data() + 16, ls::crc32_header_and_payload(bad.data(), bad.size()));
        check(!ls::decode_epsav(bad.data(), bad.size(), out, 64), "rejects non-zero flags");
    }
    // 4. slot_count > 64 (even if CRC recomputed)
    {
        auto bad = good;
        ls::write_u32_le(bad.data() + 8, 65);
        ls::write_u32_le(bad.data() + 16, ls::crc32_header_and_payload(bad.data(), bad.size()));
        check(!ls::decode_epsav(bad.data(), bad.size(), out, 64), "rejects slot_count > 64");
    }
    // 5. Non-zero reserved (even if CRC recomputed)
    {
        auto bad = good;
        ls::write_u32_le(bad.data() + 12, 1);
        ls::write_u32_le(bad.data() + 16, ls::crc32_header_and_payload(bad.data(), bad.size()));
        check(!ls::decode_epsav(bad.data(), bad.size(), out, 64), "rejects non-zero reserved");
    }
    // 6. Single-bit flip in payload (CRC mismatch)
    {
        auto bad = good;
        bad[ls::kHeaderBytes + 20] ^= 0x80;
        check(!ls::decode_epsav(bad.data(), bad.size(), out, 64), "rejects payload bit flip via CRC-32");
    }
    // 7. Single-bit flip in stored CRC
    {
        auto bad = good;
        bad[16] ^= 0x01;
        check(!ls::decode_epsav(bad.data(), bad.size(), out, 64), "rejects corrupted CRC field");
    }
    // 8. Truncated buffer
    {
        check(!ls::decode_epsav(good.data(), good.size() - 4, out, 64), "rejects truncated payload");
        check(!ls::decode_epsav(good.data(), 19, out, 64), "rejects truncated header");
    }
    // 9. Trailing garbage bytes
    {
        auto bad = good;
        bad.push_back(0);
        check(!ls::decode_epsav(bad.data(), bad.size(), out, 64), "rejects trailing garbage bytes");
    }
    // 10. encode_epsav rejects slot_count > 64
    {
        std::vector<uint8_t> tmp;
        check(!ls::encode_epsav(slots, 65, tmp), "encode_epsav rejects slot_count > 64");
    }
}

void test_path_isolation_and_migration(const fs::path& root) {
    const fs::path saves_dir = root / "saves";
    const fs::path local_dir = root / "local_scripts";
    const fs::path market_cart_dir = root / "market" / "carts" / "mygame";
    std::error_code ec;
    fs::create_directories(saves_dir, ec);
    fs::create_directories(local_dir, ec);
    fs::create_directories(market_cart_dir, ec);

    const fs::path local_script = local_dir / "mygame.ember";
    const fs::path market_script = market_cart_dir / "cart.ember";
    write_raw(local_script, "// local\n");
    write_raw(market_script, "// market\n");

    // 1. Sibling .epsav next to local script vs market cart with identical stem: ZERO collisions!
    ls::SaveTarget local_t;
    local_t.cart_id = "mygame";
    local_t.script_path = local_script.string();
    local_t.saves_dir = saves_dir.string();

    ls::SaveTarget market_t;
    market_t.cart_id = "mygame";
    market_t.script_path = market_script.string();
    market_t.saves_dir = saves_dir.string();

    const ls::SavePaths lp = ls::resolve_save_paths(local_t);
    const ls::SavePaths mp = ls::resolve_save_paths(market_t);
    check(lp.primary == (local_dir / "mygame.epsav"), "local script saves to sibling mygame.epsav");
    check(mp.primary == (market_cart_dir / "cart.epsav"), "market cart saves to sibling cart.epsav");
    check(lp.primary != mp.primary, "local and market sibling .epsav paths never collide");

    int32_t local_slots[64] = {};
    local_slots[0] = 1111;
    local_slots[1] = 2222;
    int32_t market_slots[64] = {};
    market_slots[0] = 9999;
    market_slots[1] = -3333;

    check(ls::save_save_slots(local_t, local_slots, 64), "atomic write local .epsav");
    check(ls::save_save_slots(market_t, market_slots, 64), "atomic write market .epsav");
    check(fs::exists(local_dir / "mygame.epsav"), "local .epsav exists on disk");
    check(!fs::exists(local_dir / "mygame.epsav.tmp"), "local .epsav.tmp cleaned up after atomic rename");
    check(fs::exists(market_cart_dir / "cart.epsav"), "market .epsav exists on disk");
    check(!fs::exists(market_cart_dir / "cart.epsav.tmp"), "market .epsav.tmp cleaned up after atomic rename");

    int32_t read_local[64] = {};
    int32_t read_market[64] = {};
    check(ls::load_save_slots(local_t, read_local, 64), "reload local .epsav");
    check(ls::load_save_slots(market_t, read_market, 64), "reload market .epsav");
    check(read_local[0] == 1111 && read_local[1] == 2222, "local save intact");
    check(read_market[0] == 9999 && read_market[1] == -3333, "market save isolated from local save");

    // 2. Embedded built-in cart vs official signed market update vs unofficial local override of same stem!
    ls::SaveTarget builtin_t;
    builtin_t.cart_id = "homefire";
    builtin_t.saves_dir = saves_dir.string();
    builtin_t.is_embedded_builtin = true;

    const ls::SavePaths bp = ls::resolve_save_paths(builtin_t);
    check(bp.primary == (saves_dir / "builtin" / "homefire.epsav"),
          "embedded built-in saves to <saves_dir>/builtin/homefire.epsav");

    int32_t hf_slots[64] = {};
    hf_slots[0] = 555;
    hf_slots[2] = 777;
    check(ls::save_save_slots(builtin_t, hf_slots, 64), "save embedded built-in homefire");

    // Official signed market update overrides built-in -> shares builtin/homefire.epsav!
    const fs::path official_update_script = root / "market" / "homefire.ember";
    write_raw(official_update_script, "// official v2\n");
    ls::SaveTarget official_t;
    official_t.cart_id = "homefire";
    official_t.script_path = official_update_script.string();
    official_t.saves_dir = saves_dir.string();
    official_t.is_embedded_builtin = true;
    official_t.is_official_market = true;

    const ls::SavePaths op = ls::resolve_save_paths(official_t);
    check(op.primary == bp.primary, "official signed update shares built-in save path");
    int32_t read_off[64] = {};
    check(ls::load_save_slots(official_t, read_off, 64), "official update loads existing built-in progress");
    check(read_off[0] == 555 && read_off[2] == 777, "official update preserved built-in save slots");

    // Unofficial local script named homefire.ember -> saves to sibling homefire.epsav, NEVER reads built-in!
    const fs::path local_hf = local_dir / "homefire.ember";
    write_raw(local_hf, "// user mod\n");
    ls::SaveTarget mod_t;
    mod_t.cart_id = "homefire";
    mod_t.script_path = local_hf.string();
    mod_t.saves_dir = saves_dir.string();
    mod_t.is_embedded_builtin = true;
    mod_t.is_official_market = false;

    const ls::SavePaths modp = ls::resolve_save_paths(mod_t);
    check(modp.primary == (local_dir / "homefire.epsav"), "unofficial local homefire.ember uses sibling .epsav");
    check(modp.legacy_json.empty(), "unofficial local script with builtin stem does NOT read builtin legacy .sav");
    int32_t read_mod[64] = {};
    check(!ls::load_save_slots(mod_t, read_mod, 64), "unofficial local homefire starts fresh (does not inherit builtin)");
    check(read_mod[0] == 0, "unofficial local homefire slot 0 is 0");

    // 3. Legacy .sav JSON transparent migration on read, then persisted to .epsav on next save!
    const fs::path legacy_script = local_dir / "retro_cart.ember";
    write_raw(legacy_script, "// legacy\n");
    const fs::path legacy_sav = saves_dir / "retro_cart.sav";
    write_raw(legacy_sav,
        "{\n"
        "  \"format\": \"ember-pocket-saves\",\n"
        "  \"version\": 1,\n"
        "  \"saved\": \"2026-12-14T00:00:00Z\",\n"
        "  \"carts\": [\n"
        "    { \"id\": \"other\", \"title\": \"Other\", \"slots\": [999] },\n"
        "    { \"id\": \"retro_cart\", \"title\": \"Retro\", \"slots\": [4242, -99, 7] }\n"
        "  ]\n"
        "}\n");

    ls::SaveTarget leg_t;
    leg_t.cart_id = "retro_cart";
    leg_t.script_path = legacy_script.string();
    leg_t.saves_dir = saves_dir.string();

    int32_t migrated[64] = {};
    check(ls::load_save_slots(leg_t, migrated, 64), "transparently migrates legacy .sav JSON when .epsav absent");
    check(migrated[0] == 4242 && migrated[1] == -99 && migrated[2] == 7 && migrated[3] == 0,
          "migrated slot values match legacy JSON");

    migrated[3] = 8888;
    check(ls::save_save_slots(leg_t, migrated, 64), "writes migrated save to sibling .epsav");
    check(fs::exists(local_dir / "retro_cart.epsav"), "sibling retro_cart.epsav created");

    // Mutate legacy .sav to prove .epsav takes precedence once created.
    write_raw(legacy_sav,
        "{ \"format\": \"ember-pocket-saves\", \"version\": 1, \"carts\": [{ \"id\": \"retro_cart\", \"slots\": [1] }] }\n");
    int32_t after_mig[64] = {};
    check(ls::load_save_slots(leg_t, after_mig, 64), "loads from .epsav over legacy .sav");
    check(after_mig[0] == 4242 && after_mig[3] == 8888, ".epsav takes precedence over legacy .sav");
}

void test_security_and_validation() {
    check(ls::is_valid_cart_id("homefire"), "valid cart id accepted");
    check(ls::is_valid_cart_id("my_game_2"), "valid cart id with digits/underscores accepted");
    check(!ls::is_valid_cart_id(""), "empty cart id rejected");
    check(!ls::is_valid_cart_id("../etc"), "path traversal cart id rejected");
    check(!ls::is_valid_cart_id("a/b"), "slash in cart id rejected");
    check(!ls::is_valid_cart_id("Homefire"), "uppercase cart id rejected");
    check(!ls::is_valid_cart_id("1abc"), "digit-leading cart id rejected");
    check(!ls::is_valid_cart_id(std::string(33, 'a')), "33-char cart id rejected");

    // Invalid cart id for embedded cart produces empty save path (no traversal).
    ls::SaveTarget bad;
    bad.cart_id = "../escape";
    bad.saves_dir = "/tmp/saves";
    const ls::SavePaths bp = ls::resolve_save_paths(bad);
    check(bp.primary.empty() && bp.legacy_json.empty(), "invalid cart id produces empty paths");

    check(ls::sibling_epsav_path("").empty(), "empty script_path rejected");
    check(ls::sibling_epsav_path("/tmp/.").empty(), "dot filename rejected");
    check(ls::sibling_epsav_path("/tmp/..").empty(), "dotdot filename rejected");
}

}  // namespace

int main() {
    test_crc32_known_vector();
    test_binary_roundtrip_and_layout();
    test_corruption_rejection();
    test_security_and_validation();

    const fs::path tmp_root = fs::temp_directory_path() / ("ember_save_fmt_test_" + std::to_string(std::rand()));
    std::error_code ec;
    fs::remove_all(tmp_root, ec);
    fs::create_directories(tmp_root, ec);

    test_path_isolation_and_migration(tmp_root);

    fs::remove_all(tmp_root, ec);

    std::printf("linux_save_format_test: %d checks, %d failures\n", g_checks, g_failures);
    if (g_failures > 0) {
        std::printf("linux_save_format_test: FAIL\n");
        return 1;
    }
    std::printf("linux_save_format_test: PASS\n");
    return 0;
}
