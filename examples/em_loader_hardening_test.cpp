// Malformed `.em` boundary regressions for C1/C2/D8.
#include "em_file.hpp"
#include "em_loader.hpp"
#include "em_writer.hpp"
#include "trap_locs.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace ember;

// FIX 3 (EM_FORMAT_RED_TEAM 2026-07-11): the loader now rejects v1-v4 (raw
// x86) by default. This test constructs v1 modules, so it opts in to raw x86
// via EmLoadPolicy.
static const EmLoadPolicy RAW_X86_POLICY{0u, true};

static void u16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8));
}
static void u32(std::vector<uint8_t>& b, uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
static void header(std::vector<uint8_t>& b, uint32_t fns, uint32_t globals,
                   uint32_t rodata, uint32_t entry) {
    u32(b, EM_MAGIC); u32(b, EM_VERSION_V1); u32(b, 0); u32(b, fns);
    u32(b, globals); u32(b, rodata); u32(b, entry);
    u32(b, 0); u32(b, 0); u32(b, 0);
}
static void fn(std::vector<uint8_t>& b, uint32_t slot, uint32_t code_size = 1,
               uint32_t reloc_offset = 0, int reloc_kind = -1,
               uint32_t rodata_size = 0) {
    u16(b, 1); b.push_back('f'); u32(b, slot); u32(b, code_size); u32(b, rodata_size);
    for (uint32_t i = 0; i < code_size; ++i) b.push_back(i + 1 == code_size ? 0xc3 : 0x90);
    for (uint32_t i = 0; i < rodata_size; ++i) b.push_back(0);
    u32(b, reloc_kind < 0 ? 0 : 1);
    if (reloc_kind >= 0) { u32(b, reloc_offset); b.push_back(uint8_t(reloc_kind)); }
}
static void names(std::vector<uint8_t>& b, uint32_t slot) {
    u32(b, 1); u16(b, 1); b.push_back('f'); u32(b, slot);
}

static int failures = 0;
static std::filesystem::path temp_path(const char* tag) {
    return std::filesystem::temp_directory_path() /
           (std::string("ember_em_hardening_") + tag + ".em");
}
static void expect_reject(const char* tag, const std::vector<uint8_t>& bytes) {
    const auto path = temp_path(tag);
    { std::ofstream os(path, std::ios::binary); os.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()); }
    LoadedModule out;
    out.dispatch.push_back(reinterpret_cast<void*>(uintptr_t(1)));
    out.globals.push_back(42);
    out.name_table.push_back({"old", 0});
    out.entry_slot = 0;
    std::string err;
    bool ok = false;
    bool threw = false;
    const auto started = std::chrono::steady_clock::now();
    try { ok = load_em_file(path.string().c_str(), out, &err, nullptr, nullptr, nullptr, &RAW_X86_POLICY); }
    catch (...) { threw = true; }
    const auto elapsed = std::chrono::steady_clock::now() - started;
    std::filesystem::remove(path);
    bool unchanged = out.pages.empty() && out.dispatch.size() == 1 &&
                     out.dispatch[0] == reinterpret_cast<void*>(uintptr_t(1)) &&
                     out.globals == std::vector<uint8_t>{42} &&
                     out.name_table.size() == 1 && out.name_table[0].first == "old" &&
                     out.entry_slot == 0;
    if (ok || threw || err.empty() || err.rfind("em_loader:", 0) != 0 || !unchanged ||
        elapsed > std::chrono::seconds(2)) {
        std::printf("FAIL %s: ok=%d threw=%d err=%s unchanged=%d bounded=%d\n", tag,
                    int(ok), int(threw), err.c_str(), int(unchanged),
                    int(elapsed <= std::chrono::seconds(2)));
        ++failures;
    }
}

int main() {
    static_assert(!std::is_copy_constructible_v<LoadedModule> &&
                  !std::is_copy_assignable_v<LoadedModule> &&
                  std::is_nothrow_move_constructible_v<LoadedModule> &&
                  std::is_nothrow_move_assignable_v<LoadedModule>);
    { std::vector<uint8_t> b; header(b, MAX_FUNCTIONS + 1, 0, 0, EM_NO_ENTRY); expect_reject("huge_functions", b); }
    { std::vector<uint8_t> b; header(b, 0, MAX_GLOBALS + 1, 0, EM_NO_ENTRY); expect_reject("huge_globals", b); }
    { std::vector<uint8_t> b; header(b, 0, 0, uint32_t(MAX_FILE_SIZE + 1), EM_NO_ENTRY); expect_reject("huge_rodata_total", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); u16(b, 1); b.push_back('f'); u32(b, 0); u32(b, MAX_CODE_PER_FN + 1); u32(b, 0); expect_reject("huge_code", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); u16(b, 1); b.push_back('f'); u32(b, 0); u32(b, 1); u32(b, MAX_RODATA_PER_FN + 1); expect_reject("huge_rodata", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, MAX_SLOTS); names(b, 0); expect_reject("huge_slot", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); u16(b, MAX_NAME_SIZE + 1); expect_reject("huge_function_name", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); u16(b, 1); b.push_back('f'); u32(b, 0); u32(b, 8); u32(b, 0); for (int i=0;i<8;++i)b.push_back(0); u32(b, MAX_RELOCS_PER_FN + 1); expect_reject("huge_reloc_count", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0); u32(b, MAX_NAMES + 1); expect_reject("huge_name_count", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0, 8, 0xfffffffc, EmReloc::DispatchTableBase); names(b, 0); expect_reject("reloc_wrap", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0, 8, 1, EmReloc::DispatchTableBase); names(b, 0); expect_reject("reloc_short_slot", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0, 7, 0, EmReloc::DispatchTableBase); names(b, 0); expect_reject("reloc_code_too_short", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0, 8, 0, 99); names(b, 0); expect_reject("reloc_kind", b); }
    { std::vector<uint8_t> b; header(b, 2, 0, 0, 0); fn(b, 0); fn(b, 0); names(b, 0); expect_reject("duplicate_slot", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 1); fn(b, 0); names(b, 0); expect_reject("bad_entry", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0); names(b, 1); expect_reject("bad_name_slot", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0); u32(b, 1); u16(b, MAX_NAME_SIZE + 1); expect_reject("huge_directory_name", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0); u32(b, 1); u16(b, 2); b.push_back('f'); expect_reject("truncated_directory", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0); expect_reject("missing_directory", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); fn(b, 0); names(b, 0); b.push_back(0); expect_reject("trailing", b); }
    { std::vector<uint8_t> b(EM_HEADER_SIZE - 1, 0); expect_reject("truncated_header", b); }
    { std::vector<uint8_t> b; header(b, 1, 0, 0, 0); u16(b, 1); b.push_back('f'); expect_reject("truncated_function", b); }
    { std::vector<uint8_t> b; header(b, 1, 2, 0, 0); fn(b, 0); b.push_back(1); expect_reject("truncated_globals", b); }

    // Friendly record also proves serialized initialized global bytes survive.
    {
        std::vector<uint8_t> b; header(b, 1, 3, 0, 0); fn(b, 0);
        b.push_back(7); b.push_back(8); b.push_back(9); names(b, 0);
        const auto path = temp_path("globals");
        { std::ofstream os(path, std::ios::binary); os.write(reinterpret_cast<const char*>(b.data()), b.size()); }
        LoadedModule out; std::string err;
        bool ok = load_em_file(path.string().c_str(), out, &err, nullptr, nullptr, nullptr, &RAW_X86_POLICY);
        std::filesystem::remove(path);
        if (!ok || out.globals != std::vector<uint8_t>({7, 8, 9}) || !out.entry()) {
            std::printf("FAIL globals: ok=%d err=%s\n", int(ok), err.c_str());
            ++failures;
        } else {
            void* entry = out.entry();
            LoadedModule moved(std::move(out));
            LoadedModule destination;
            destination = std::move(moved);
            if (out.entry() || moved.entry() || destination.entry() != entry ||
                destination.pages.size() != 1) {
                std::printf("FAIL move ownership\n");
                ++failures;
            }
        }
    }

    // --debug (EM_FLAG_CHECKED_ARITH): header flag bit 1 + the arithmetic-mode load policy.
    {
        auto build = [](uint32_t flags) {
            std::vector<uint8_t> b;
            u32(b, EM_MAGIC); u32(b, EM_VERSION_V1); u32(b, flags); u32(b, 1);
            u32(b, 0); u32(b, 0); u32(b, 0);
            u32(b, 0); u32(b, 0); u32(b, 0);
            fn(b, 0); names(b, 0);
            return b;
        };
        auto try_load = [&](uint32_t flags, EmArithMode mode, bool use_null_policy, bool* checked) {
            const auto b = build(flags);
            EmLoadPolicy pol{0u, true};
            pol.arith_mode = mode;
            LoadedModule out; std::string err;
            bool ok = load_em_bytes(b.data(), b.size(), out, &err, nullptr, nullptr, nullptr,
                                    use_null_policy ? nullptr : &pol);
            if (checked) *checked = out.checked_arith;
            if (!ok && err.rfind("em_loader:", 0) != 0) { std::printf("FAIL arith err prefix: %s\n", err.c_str()); ++failures; }
            return ok;
        };
        auto expect = [&](const char* tag, bool got, bool want) {
            if (got != want) { std::printf("FAIL arith %s: got %d want %d\n", tag, int(got), int(want)); ++failures; }
        };
        bool ck = false;
        expect("flag2 ReleaseOnly refused", try_load(EM_FLAG_CHECKED_ARITH, EmArithMode::ReleaseOnly, false, nullptr), false);
        expect("flag2 DebugOnly accepted", try_load(EM_FLAG_CHECKED_ARITH, EmArithMode::DebugOnly, false, &ck), true);
        expect("flag2 sets checked_arith", ck, true);
        expect("flag2 Any accepted", try_load(EM_FLAG_CHECKED_ARITH, EmArithMode::Any, false, &ck), true);
        expect("flag2 Any sets checked_arith", ck, true);
        expect("flag0 DebugOnly refused", try_load(0u, EmArithMode::DebugOnly, false, nullptr), false);
        expect("flag0 ReleaseOnly accepted", try_load(0u, EmArithMode::ReleaseOnly, false, &ck), true);
        expect("flag0 leaves checked_arith clear", ck, false);
        expect("flag0 Any accepted", try_load(0u, EmArithMode::Any, false, nullptr), true);
        expect("null policy refuses a debug module", try_load(EM_FLAG_CHECKED_ARITH, EmArithMode::Any, true, nullptr), false);
        expect("flag bit0 (reserved) rejected", try_load(1u, EmArithMode::Any, false, nullptr), false);
        expect("flag bit2 rejected", try_load(4u, EmArithMode::Any, false, nullptr), false);
        expect("flag bit1|bit2 rejected", try_load(EM_FLAG_CHECKED_ARITH | 4u, EmArithMode::Any, false, nullptr), false);
        // write -> load round-trip of the bit (v3 raw container)
        for (bool dbg : {false, true}) {
            EmModule m;
            EmFunctionRecord r; r.name = "f"; r.slot_index = 0; r.code = {0xc3};
            m.functions.push_back(r); m.entry_slot = 0; m.name_table.push_back({"f", 0});
            m.checked_arith = dbg;
            std::vector<uint8_t> bytes; std::string werr;
            if (!write_em_bytes(m, bytes, &werr)) { std::printf("FAIL arith write: %s\n", werr.c_str()); ++failures; continue; }
            EmLoadPolicy pol{0u, true}; pol.arith_mode = EmArithMode::Any;
            LoadedModule out; std::string err;
            bool ok = load_em_bytes(bytes.data(), bytes.size(), out, &err, nullptr, nullptr, nullptr, &pol);
            expect(dbg ? "roundtrip debug loads" : "roundtrip release loads", ok, true);
            expect(dbg ? "roundtrip debug bit" : "roundtrip release bit", out.checked_arith, dbg);
        }
    }

    // ---- EMDB debug section round-trip + malformed/corrupt rejection ----
    {
        auto make_v3_with_dbg = [](std::shared_ptr<EmDebugInfo> di, bool checked = true) {
            EmModule m;
            EmFunctionRecord r; r.name = "f"; r.slot_index = 0; r.code = {0x90, 0x90, 0xc3};
            m.functions.push_back(r); m.entry_slot = 0; m.name_table.push_back({"f", 0});
            m.checked_arith = checked;
            m.debug_info = std::move(di);
            std::vector<uint8_t> bytes; std::string werr;
            if (!write_em_bytes(m, bytes, &werr)) {
                std::printf("FAIL emdb write: %s\n", werr.c_str());
                return std::vector<uint8_t>{};
            }
            return bytes;
        };
        auto expect = [&](const char* tag, bool got, bool want) {
            if (got != want) { std::printf("FAIL emdb %s: got %d want %d\n", tag, int(got), int(want)); ++failures; }
        };
        auto try_load_bytes = [&](const std::vector<uint8_t>& bytes, LoadedModule& out, std::string& err) {
            EmLoadPolicy pol{0u, true}; pol.arith_mode = EmArithMode::Any;
            return load_em_bytes(bytes.data(), bytes.size(), out, &err, nullptr, nullptr, nullptr, &pol);
        };

        // 1. Release module stays identical (no EMDB marker appended)
        {
            const auto rel = make_v3_with_dbg(nullptr, false);
            expect("release write non-empty", !rel.empty(), true);
            bool has_magic = false;
            for (size_t i = 0; i + 4 <= rel.size(); ++i) {
                uint32_t w = uint32_t(rel[i]) | (uint32_t(rel[i+1])<<8) | (uint32_t(rel[i+2])<<16) | (uint32_t(rel[i+3])<<24);
                if (w == EM_DEBUG_MAGIC) has_magic = true;
            }
            expect("release has no EMDB", has_magic, false);
        }

        // 2. Valid debug section round-trip: registers relocated table + source map + cleans up on drop
        {
            auto di = std::make_shared<EmDebugInfo>();
            auto sm = std::make_shared<SourceMap>();
            sm->files = {"main.ember", "lib/helper.ember"};
            sm->segs = {{1, 10, 0, 1}, {11, 5, 1, 2}};
            di->smap = sm;
            di->fns.push_back({0u, {{0u, 11u, 4u}, {2u, 12u, 9u}}});
            const auto dbg_bytes = make_v3_with_dbg(di, true);
            expect("valid debug write non-empty", !dbg_bytes.empty(), true);

            const size_t before_cnt = debug_locs_count();
            {
                LoadedModule lm; std::string err;
                const bool ok = try_load_bytes(dbg_bytes, lm, err);
                expect("valid debug loads", ok, true);
                if (ok) {
                    expect("debug_locs registered", debug_locs_count() == before_cnt + 1, true);
                    void* entry = lm.entry();
                    uint32_t off = 0;
                    auto tbl = debug_locs_find(static_cast<const uint8_t*>(entry) + 1, &off);
                    expect("debug_locs_find hit", tbl != nullptr, true);
                    if (tbl) {
                        uint32_t line = 0, col = 0;
                        expect("lookup ok", tbl->lookup(off, line, col), true);
                        TrapFrame tf = make_trap_frame(*tbl, line, col);
                        expect("mapped file", tf.file == "lib/helper.ember", true);
                        expect("mapped line", tf.line == 2u, true);
                        expect("mapped col", tf.col == 4u, true);
                    }
                } else {
                    std::printf("  err=%s\n", err.c_str());
                }
            }
            expect("debug_locs unregistered on drop", debug_locs_count() == before_cnt, true);
        }

        // 3. Base debug bytes for corruption mutations
        const auto base_rel = make_v3_with_dbg(nullptr, true);
        auto append_emdb = [&](const std::vector<uint8_t>& payload, uint32_t ver = EM_DEBUG_VERSION,
                               int32_t len_delta = 0) {
            std::vector<uint8_t> b = base_rel;
            u32(b, EM_DEBUG_MAGIC);
            u32(b, ver);
            u32(b, uint32_t(int64_t(payload.size()) + len_delta));
            b.insert(b.end(), payload.begin(), payload.end());
            return b;
        };
        auto empty_payload = []() {
            std::vector<uint8_t> p;
            u32(p, 0); u32(p, 0); u32(p, 0); // file_count, seg_count, fn_count
            return p;
        };
        auto expect_reject = [&](const char* tag, const std::vector<uint8_t>& b) {
            LoadedModule lm; std::string err;
            const bool ok = try_load_bytes(b, lm, err);
            if (ok) { std::printf("FAIL emdb reject %s: unexpectedly loaded\n", tag); ++failures; }
            else if (err.rfind("em_loader:", 0) != 0) {
                std::printf("FAIL emdb reject %s: bad err prefix: %s\n", tag, err.c_str()); ++failures;
            }
        };

        // Truncated header
        { auto b = base_rel; u32(b, EM_DEBUG_MAGIC); u32(b, EM_DEBUG_VERSION); expect_reject("truncated header", b); }
        // Unsupported version
        expect_reject("bad version", append_emdb(empty_payload(), EM_DEBUG_VERSION + 1));
        // Lying debug_len (too large / too small)
        expect_reject("len too large", append_emdb(empty_payload(), EM_DEBUG_VERSION, 4));
        expect_reject("len too small", append_emdb(empty_payload(), EM_DEBUG_VERSION, -4));
        // Trailing bytes after valid EMDB
        { auto b = append_emdb(empty_payload()); b.push_back(0xAA); expect_reject("trailing byte", b); }
        // Excessive file_count
        { std::vector<uint8_t> p; u32(p, MAX_DEBUG_FILES + 1); u32(p, 0); u32(p, 0); expect_reject("file_count limit", append_emdb(p)); }
        // Segment referencing out-of-range file (0 files)
        {
            std::vector<uint8_t> p;
            u32(p, 0); u32(p, 1); u32(p, 1); u32(p, 1); u32(p, 0); u32(p, 1); u32(p, 0);
            expect_reject("seg file oob", append_emdb(p));
        }
        // Invalid slot index
        {
            std::vector<uint8_t> p;
            u32(p, 0); u32(p, 0); u32(p, 1); u32(p, 99); u32(p, 0);
            expect_reject("bad fn slot", append_emdb(p));
        }
        // Duplicate slot index
        {
            std::vector<uint8_t> p;
            u32(p, 0); u32(p, 0); u32(p, 2);
            u32(p, 0); u32(p, 0);
            u32(p, 0); u32(p, 0);
            expect_reject("dup fn slot", append_emdb(p));
        }
        // Non-increasing entry offsets
        {
            std::vector<uint8_t> p;
            u32(p, 0); u32(p, 0); u32(p, 1);
            u32(p, 0); u32(p, 2);
            u32(p, 1); u32(p, 1); u32(p, 1);
            u32(p, 1); u32(p, 2); u32(p, 1);
            expect_reject("non-increasing off", append_emdb(p));
        }
        // Entry offset past raw code size (code is 3 bytes)
        {
            std::vector<uint8_t> p;
            u32(p, 0); u32(p, 0); u32(p, 1);
            u32(p, 0); u32(p, 1);
            u32(p, 4); u32(p, 1); u32(p, 1);
            expect_reject("off past code size", append_emdb(p));
        }
        // Excessive entry_count
        {
            std::vector<uint8_t> p;
            u32(p, 0); u32(p, 0); u32(p, 1);
            u32(p, 0); u32(p, MAX_DEBUG_ENTRIES_PER_FN + 1);
            expect_reject("entry_count limit", append_emdb(p));
        }
        // Non-EMDB trailing bytes still rejected
        { auto b = base_rel; u32(b, 0x12345678u); expect_reject("non-emdb trailing", b); }
    }

    std::printf("em loader hardening: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
