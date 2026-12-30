// Malformed `.em` boundary regressions for C1/C2/D8 + EMDB + EMSG (v5/v6).
#include "codegen.hpp"
#include "em_file.hpp"
#include "em_loader.hpp"
#include "em_writer.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "thin_ir_ser.hpp"
#include "thin_lower.hpp"
#include "trap_locs.hpp"
#include "../thirdparty/ed25519/ed25519_ember.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <type_traits>
#include <unordered_map>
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

    // ---- EMSG Ed25519 signature block for v5/v6 (+ optional EMDB) ----
    {
        auto expect = [&](const char* tag, bool got, bool want) {
            if (got != want) { std::printf("FAIL emsg %s: got %d want %d\n", tag, int(got), int(want)); ++failures; }
        };
        auto seed_of = [](uint8_t s) {
            std::array<uint8_t, 32> seed{};
            for (size_t i = 0; i < seed.size(); ++i) seed[i] = uint8_t(s + i * 7u);
            return seed;
        };
        ed25519::PubKey pub_a{}, pub_b{};
        ed25519::PrivKey priv_a{}, priv_b{};
        ed25519::keypair_from_seed(seed_of(0x11), pub_a, priv_a);
        ed25519::keypair_from_seed(seed_of(0x42), pub_b, priv_b);

        // Compile a minimal pure IR function for v5/v6 tests.
        std::unordered_map<std::string, NativeSig> natives;
        std::unordered_map<std::string, int> slots;
        EmModule v5_mod;
        bool compiled = false;
        {
            const std::string src = "fn answer() -> i64 { return 42; }\n";
            auto lr = tokenize(src, "<emsg_test>");
            auto pr = lr.ok ? parse(std::move(lr.toks)) : ParseResult{};
            if (!lr.ok) std::printf("  lex failed\n");
            else if (!pr.ok) std::printf("  parse failed: %s\n", pr.error.c_str());
            if (lr.ok && pr.ok) {
                int si = 0;
                for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = slots[fn.name]; }
                auto layouts = build_struct_layouts(pr.program);
                auto sr = sema(pr.program, natives, slots, 0u, nullptr, &layouts);
                if (!sr.ok) {
                    for (const auto& e : sr.errors) std::printf("  sema line %u: %s\n", e.line, e.msg.c_str());
                } else {
                    CodeGenCtx ctx;
                    ctx.natives = &natives;
                    ctx.script_slots = &slots;
                    ctx.structs = &layouts;
                    ctx.enable_ir_backend = true;
                    ThinFunction thf = lower_function(pr.program.funcs[0], ctx);
                    std::vector<uint8_t> blob;
                    std::string serr;
                    if (thf.blocks.empty()) {
                        std::printf("  lower failed\n");
                    } else if (!serialize_thin_function(thf, blob, &serr)) {
                        std::printf("  serialize failed: %s\n", serr.c_str());
                    } else {
                        EmFunctionRecord rec;
                        rec.name = "answer";
                        rec.slot_index = 0;
                        rec.signature.ret.prim = Prim::I64;
                        rec.ir_blob = std::move(blob);
                        v5_mod.functions.push_back(std::move(rec));
                        v5_mod.entry_slot = 0;
                        v5_mod.name_table = {{"answer", 0}};
                        compiled = true;
                    }
                }
            }
        }
        expect("compile v5 IR fixture", compiled, true);
        if (compiled) {
            std::vector<uint8_t> unsigned_v5;
            std::string err;
            expect("write unsigned v5", write_em_bytes_v5(v5_mod, unsigned_v5, &err), true);

            // Release unsigned v5 must contain no EMSG trailer.
            const bool has_emsg = unsigned_v5.size() >= EM_SIG_BLOCK_SIZE &&
                (uint32_t(unsigned_v5[unsigned_v5.size() - EM_SIG_BLOCK_SIZE]) |
                 (uint32_t(unsigned_v5[unsigned_v5.size() - EM_SIG_BLOCK_SIZE + 1]) << 8) |
                 (uint32_t(unsigned_v5[unsigned_v5.size() - EM_SIG_BLOCK_SIZE + 2]) << 16) |
                 (uint32_t(unsigned_v5[unsigned_v5.size() - EM_SIG_BLOCK_SIZE + 3]) << 24)) == EM_SIG_MAGIC;
            expect("unsigned v5 has no EMSG", has_emsg, false);

            // Unsigned v5 still loads when require_signature=false (default).
            {
                LoadedModule lm; err.clear();
                EmLoadPolicy pol;
                expect("unsigned v5 loads default policy",
                       load_em_bytes(unsigned_v5.data(), unsigned_v5.size(), lm, &err, nullptr, &natives, nullptr, &pol), true);
            }

            // Missing signature rejected when require_signature=true (with key or without key).
            {
                LoadedModule lm; err.clear();
                EmLoadPolicy pol; pol.require_signature = true;
                expect("unsigned v5 rejected require_sig no key",
                       load_em_bytes(unsigned_v5.data(), unsigned_v5.size(), lm, &err, nullptr, &natives, nullptr, &pol), false);
                err.clear();
                pol.required_pubkey = pub_a.data();
                expect("unsigned v5 rejected require_sig+pubkey",
                       load_em_bytes(unsigned_v5.data(), unsigned_v5.size(), lm, &err, nullptr, &natives, nullptr, &pol), false);
                err.clear();
                EmLoadPolicy pol_pin; pol_pin.required_pubkey = pub_a.data();
                expect("unsigned v5 rejected required_pubkey alone",
                       load_em_bytes(unsigned_v5.data(), unsigned_v5.size(), lm, &err, nullptr, &natives, nullptr, &pol_pin), false);
            }

            // Valid sign + verify round-trip (em_sign_bytes + em_verify_signature + load_em_bytes).
            std::vector<uint8_t> signed_v5;
            expect("em_sign_bytes v5", em_sign_bytes(unsigned_v5, pub_a, priv_a, signed_v5, &err), true);
            expect("signed v5 size = unsigned + 104", signed_v5.size() == unsigned_v5.size() + EM_SIG_BLOCK_SIZE, true);
            std::array<uint8_t, 32> out_pk{};
            expect("em_verify_signature v5",
                   em_verify_signature(signed_v5.data(), signed_v5.size(), pub_a.data(), &err, &out_pk), true);
            expect("em_verify_signature out_pk matches", out_pk == pub_a, true);
            expect("em_verify_signature v5 null req_pk",
                   em_verify_signature(signed_v5.data(), signed_v5.size(), nullptr, &err), true);

            // write_em_bytes_v5_signed matches em_sign_bytes byte-for-byte.
            std::vector<uint8_t> signed_v5_w;
            expect("write_em_bytes_v5_signed",
                   write_em_bytes_v5_signed(v5_mod, signed_v5_w, pub_a, priv_a, &err), true);
            expect("write_em_bytes_v5_signed matches em_sign_bytes", signed_v5_w == signed_v5, true);

            // write_em_file_v5_signed round-trip with EmVerifyPolicy keyring.
            {
                const auto p = temp_path("v5_signed");
                expect("write_em_file_v5_signed",
                       write_em_file_v5_signed(v5_mod, p.string().c_str(), pub_a, priv_a, &err), true);
                EmVerifyPolicy vp; vp.trusted_keys.push_back(pub_a);
                LoadedModule lm; err.clear();
                expect("load_em_file signed v5 with keyring",
                       load_em_file(p.string().c_str(), lm, &err, nullptr, &natives, &vp, nullptr), true);
                std::filesystem::remove(p);
            }

            // load_em_bytes signed v5 with EmLoadPolicy::require_signature + required_pubkey.
            {
                EmLoadPolicy pol; pol.require_signature = true; pol.required_pubkey = pub_a.data();
                LoadedModule lm; err.clear();
                expect("load_em_bytes signed v5 with required_pubkey",
                       load_em_bytes(signed_v5.data(), signed_v5.size(), lm, &err, nullptr, &natives, nullptr, &pol), true);
            }

            // Signed v5 rejected in dev mode (no verification key provided).
            {
                LoadedModule lm; err.clear();
                expect("signed v5 rejected without verification key",
                       load_em_bytes(signed_v5.data(), signed_v5.size(), lm, &err, nullptr, &natives, nullptr, nullptr), false);
            }

            // Wrong pubkey / untrusted keyring rejected.
            {
                err.clear();
                expect("em_verify_signature wrong pubkey",
                       em_verify_signature(signed_v5.data(), signed_v5.size(), pub_b.data(), &err), false);
                EmLoadPolicy pol; pol.require_signature = true; pol.required_pubkey = pub_b.data();
                LoadedModule lm; err.clear();
                expect("load_em_bytes wrong required_pubkey",
                       load_em_bytes(signed_v5.data(), signed_v5.size(), lm, &err, nullptr, &natives, nullptr, &pol), false);
                EmVerifyPolicy vp; vp.trusted_keys.push_back(pub_b);
                err.clear();
                expect("load_em_bytes untrusted keyring",
                       load_em_bytes(signed_v5.data(), signed_v5.size(), lm, &err, nullptr, &natives, &vp, nullptr), false);
            }

            // Tampered body byte rejected.
            {
                auto t = signed_v5;
                t[EM_HEADER_SIZE] ^= 0x01;
                err.clear();
                expect("em_verify_signature tampered body",
                       em_verify_signature(t.data(), t.size(), pub_a.data(), &err), false);
                EmVerifyPolicy vp; vp.trusted_keys.push_back(pub_a);
                LoadedModule lm; err.clear();
                expect("load_em_bytes tampered body",
                       load_em_bytes(t.data(), t.size(), lm, &err, nullptr, &natives, &vp, nullptr), false);
            }

            // Tampered signature byte rejected.
            {
                auto t = signed_v5;
                t[t.size() - 1] ^= 0x80;
                err.clear();
                expect("em_verify_signature tampered sig",
                       em_verify_signature(t.data(), t.size(), pub_a.data(), &err), false);
                EmVerifyPolicy vp; vp.trusted_keys.push_back(pub_a);
                LoadedModule lm; err.clear();
                expect("load_em_bytes tampered sig",
                       load_em_bytes(t.data(), t.size(), lm, &err, nullptr, &natives, &vp, nullptr), false);
            }

            // Corrupt / truncated EMSG trailers rejected.
            {
                EmVerifyPolicy vp; vp.trusted_keys.push_back(pub_a);
                auto expect_bad = [&](const char* tag, const std::vector<uint8_t>& buf) {
                    err.clear();
                    expect((std::string("verify reject ") + tag).c_str(),
                           em_verify_signature(buf.data(), buf.size(), pub_a.data(), &err), false);
                    LoadedModule lm; err.clear();
                    expect((std::string("load(signed) reject ") + tag).c_str(),
                           load_em_bytes(buf.data(), buf.size(), lm, &err, nullptr, &natives, &vp, nullptr), false);
                    LoadedModule lm2; err.clear();
                    expect((std::string("load(dev) reject ") + tag).c_str(),
                           load_em_bytes(buf.data(), buf.size(), lm2, &err, nullptr, &natives, nullptr, nullptr), false);
                };
                // Truncated trailer (magic + 8 bytes only)
                { auto b = unsigned_v5; u32(b, EM_SIG_MAGIC); u32(b, uint32_t(unsigned_v5.size())); u32(b, 0); expect_bad("truncated trailer", b); }
                // Lying payload_len (+4 and -4)
                { auto b = signed_v5; size_t off = unsigned_v5.size() + 4; b[off] = uint8_t(b[off] + 4); expect_bad("payload_len +4", b); }
                { auto b = signed_v5; size_t off = unsigned_v5.size() + 4; b[off] = uint8_t(b[off] - 4); expect_bad("payload_len -4", b); }
                // Extra trailing garbage byte after valid EMSG
                { auto b = signed_v5; b.push_back(0xEE); expect_bad("trailing byte after EMSG", b); }
                // Bad magic in EMSG header
                { auto b = signed_v5; b[unsigned_v5.size()] ^= 0xFF; expect_bad("bad EMSG magic", b); }
            }

            // em_sign_bytes / em_verify_signature defensive checks.
            {
                std::vector<uint8_t> tmp;
                err.clear();
                expect("em_sign_bytes rejects double sign",
                       em_sign_bytes(signed_v5, pub_a, priv_a, tmp, &err), false);
                expect("em_sign_bytes rejects key mismatch",
                       em_sign_bytes(unsigned_v5, pub_b, priv_a, tmp, &err), false);
                expect("em_sign_bytes rejects short buf",
                       em_sign_bytes(std::vector<uint8_t>(10, 0), pub_a, priv_a, tmp, &err), false);
                expect("em_verify_signature rejects null",
                       em_verify_signature(nullptr, 200, nullptr, &err), false);
                std::array<uint8_t, 32> zero_pk{};
                expect("em_verify_signature rejects zero required_pubkey",
                       em_verify_signature(signed_v5.data(), signed_v5.size(), zero_pk.data(), &err), false);
                EmLoadPolicy bad_pol; bad_pol.required_pubkey = zero_pk.data();
                LoadedModule lm; err.clear();
                expect("load_em_bytes rejects zero required_pubkey",
                       load_em_bytes(signed_v5.data(), signed_v5.size(), lm, &err, nullptr, &natives, nullptr, &bad_pol), false);
            }

            // Combined EMDB + EMSG round-trip on v5.
            {
                EmModule v5_dbg = v5_mod;
                v5_dbg.checked_arith = true;
                auto di = std::make_shared<EmDebugInfo>();
                auto sm = std::make_shared<SourceMap>();
                sm->files = {"signed.ember"};
                sm->segs = {{1, 4, 0, 1}};
                di->smap = sm;
                di->fns.push_back({0u, {{0u, 1u, 1u}}});
                v5_dbg.debug_info = di;

                std::vector<uint8_t> v5_dbg_unsigned;
                std::vector<uint8_t> v5_dbg_signed;
                expect("write unsigned v5+EMDB", write_em_bytes_v5(v5_dbg, v5_dbg_unsigned, &err), true);
                expect("write signed v5+EMDB",
                       write_em_bytes_v5_signed(v5_dbg, v5_dbg_signed, pub_a, priv_a, &err), true);
                expect("v5+EMDB+EMSG size", v5_dbg_signed.size() == v5_dbg_unsigned.size() + EM_SIG_BLOCK_SIZE, true);

                EmVerifyPolicy vp; vp.trusted_keys.push_back(pub_a);
                EmLoadPolicy pol; pol.arith_mode = EmArithMode::DebugOnly;
                {
                    LoadedModule lm; err.clear();
                    expect("load signed v5+EMDB",
                           load_em_bytes(v5_dbg_signed.data(), v5_dbg_signed.size(), lm, &err, nullptr, &natives, &vp, &pol), true);
                    expect("signed v5+EMDB checked_arith", lm.checked_arith, true);
                }

                // Flipping a byte inside EMDB breaks the EMSG signature.
                {
                    auto t = v5_dbg_signed;
                    // Last byte before EMSG is inside EMDB payload.
                    t[v5_dbg_unsigned.size() - 1] ^= 0x01;
                    LoadedModule lm; err.clear();
                    expect("tampered EMDB byte rejected",
                           load_em_bytes(t.data(), t.size(), lm, &err, nullptr, &natives, &vp, &pol), false);
                }

                // Extra byte after EMDB+EMSG rejected.
                {
                    auto t = v5_dbg_signed;
                    t.push_back(0xAA);
                    LoadedModule lm; err.clear();
                    expect("trailing byte after EMDB+EMSG rejected(signed)",
                           load_em_bytes(t.data(), t.size(), lm, &err, nullptr, &natives, &vp, &pol), false);
                    LoadedModule lm2; err.clear();
                    expect("trailing byte after EMDB+EMSG rejected(dev)",
                           load_em_bytes(t.data(), t.size(), lm2, &err, nullptr, &natives, nullptr, &pol), false);
                }

                // Truncated EMSG after EMDB rejected.
                {
                    auto t = v5_dbg_unsigned;
                    u32(t, EM_SIG_MAGIC);
                    u32(t, uint32_t(v5_dbg_unsigned.size()));
                    LoadedModule lm; err.clear();
                    expect("truncated EMSG after EMDB rejected(signed)",
                           load_em_bytes(t.data(), t.size(), lm, &err, nullptr, &natives, &vp, &pol), false);
                    LoadedModule lm2; err.clear();
                    expect("truncated EMSG after EMDB rejected(dev)",
                           load_em_bytes(t.data(), t.size(), lm2, &err, nullptr, &natives, nullptr, &pol), false);
                }
            }

            // Valid signed v6 identity module round-trip.
            {
                EmModule v6_mod = v5_mod;
                v6_mod.has_v6 = true;
                auto m = std::make_shared<EmV6Metadata>();
                m->strategy_id = "implicit-keyed-v1";
                m->strategy_version = 1u;
                m->dispatch_mode = EM_V6_DISPATCH_IDENTITY;
                m->logical_slot_count = 1u;
                m->physical_slot_count = 1u;
                m->capabilities = {
                    {EM_V6_CAP_BLOB_V2_RE_EMIT, 1u},
                    {EM_V6_CAP_DISPATCH_STRATEGY, 1u},
                    {EM_V6_CAP_DISPATCH_MODE, EM_V6_DISPATCH_IDENTITY},
                    {EM_V6_CAP_ABI_DOMAIN_SET, 1u},
                };
                EmV6DomainDescriptor dom;
                dom.abi_fingerprint = 0x123456789abcdef0ull;
                dom.dispatch_domain = "default";
                dom.physical_base = 0; dom.physical_count = 1;
                dom.logical_count = 1; dom.logical_slots = {0};
                m->domains.push_back(dom);
                EmV6LogicalRoute lr;
                lr.logical_slot = 0; lr.domain_index = 0; lr.ordinal = 0;
                lr.abi_fingerprint = dom.abi_fingerprint; lr.dispatch_domain = dom.dispatch_domain;
                m->logical_routes.push_back(lr);
                EmV6PhysicalEntry pe;
                pe.physical_slot = 0; pe.abi_fingerprint = dom.abi_fingerprint;
                pe.dispatch_domain = dom.dispatch_domain; pe.name = "answer";
                pe.is_padding = false; pe.logical_slot = 0; pe.domain_index = 0; pe.ordinal = 0;
                m->physical_entries.push_back(pe);
                v6_mod.v6 = m;

                std::vector<uint8_t> signed_v6;
                err.clear();
                expect("write_em_bytes_v6_signed",
                       write_em_bytes_v6_signed(v6_mod, signed_v6, pub_a, priv_a, &err), true);
                EmV6HostCaps caps;
                caps.blob_v2_re_emit = true;
                caps.registered_strategies.push_back({"implicit-keyed-v1", 1u});
                caps.allow_identity_mode = true;
                caps.supports_all_abi_domains = true;
                EmVerifyPolicy vp; vp.trusted_keys.push_back(pub_a);
                {
                    LoadedModule lm; err.clear();
                    expect("load signed v6 with keyring",
                           load_em_bytes(signed_v6.data(), signed_v6.size(), lm, &err, nullptr, &natives, &vp, nullptr, &caps), true);
                    expect("signed v6 format_version", lm.format_version == EM_VERSION_V6, true);
                }
                {
                    EmLoadPolicy pol; pol.require_signature = true; pol.required_pubkey = pub_a.data();
                    LoadedModule lm; err.clear();
                    expect("load signed v6 with required_pubkey",
                           load_em_bytes(signed_v6.data(), signed_v6.size(), lm, &err, nullptr, &natives, nullptr, &pol, &caps), true);
                }
                {
                    auto t = signed_v6;
                    t[EM_HEADER_SIZE] ^= 0x01; // flip v6 metadata magic
                    LoadedModule lm; err.clear();
                    expect("tampered signed v6 metadata rejected",
                           load_em_bytes(t.data(), t.size(), lm, &err, nullptr, &natives, &vp, nullptr, &caps), false);
                }
            }
        }
    }

    // ── GA-SAFE-07 / D1 / RV10: typed provenance, displacement-bounds &
    //    BoundsCheck dominance verifier run by load_em_bytes / load_em_file ──
    {
        auto make_v5_ir_bytes = [](const ThinFunction& thf, std::vector<uint8_t> globals = {}) -> std::vector<uint8_t> {
            std::vector<uint8_t> blob;
            std::string serr;
            if (!serialize_thin_function(thf, blob, &serr)) {
                std::printf("FAIL serialize %s: %s\n", thf.name.c_str(), serr.c_str());
                ++failures;
                return {};
            }
            EmModule mod;
            EmFunctionRecord rec;
            rec.name = thf.name;
            rec.slot_index = 0;
            rec.ir_blob = std::move(blob);
            if (thf.ret_type) rec.signature.ret = *thf.ret_type;
            else rec.signature.ret = make_prim(Prim::Void);
            for (const auto& p : thf.frame.params) {
                if (p.ty) rec.signature.params.push_back(*p.ty);
            }
            mod.functions.push_back(std::move(rec));
            mod.entry_slot = 0;
            mod.name_table = {{thf.name, 0}};
            mod.globals = std::move(globals);
            std::vector<uint8_t> out;
            std::string werr;
            if (!write_em_bytes_v5(mod, out, &werr)) {
                std::printf("FAIL write_em_bytes_v5 %s: %s\n", thf.name.c_str(), werr.c_str());
                ++failures;
                return {};
            }
            return out;
        };

        auto expect_v5_reject = [&](const char* tag, const ThinFunction& thf,
                                    const char* needle = "provenance",
                                    std::vector<uint8_t> globals = {}) {
            auto bytes = make_v5_ir_bytes(thf, std::move(globals));
            if (bytes.empty()) return;
            LoadedModule out;
            std::string err;
            const EmLoadPolicy policy{0u, false};  // strict v5-only IR load
            bool ok = load_em_bytes(bytes.data(), bytes.size(), out, &err,
                                    nullptr, nullptr, nullptr, &policy);
            if (ok || !out.pages.empty() || err.find(needle) == std::string::npos) {
                std::printf("FAIL v5_reject %s: ok=%d pages=%zu err=%s (want '%s')\n",
                            tag, int(ok), out.pages.size(), err.c_str(), needle);
                ++failures;
            }
        };

        auto expect_v5_accept = [&](const char* tag, const ThinFunction& thf,
                                    std::vector<uint8_t> globals = {}) {
            auto bytes = make_v5_ir_bytes(thf, std::move(globals));
            if (bytes.empty()) return;
            LoadedModule out;
            std::string err;
            const EmLoadPolicy policy{0u, false};
            bool ok = load_em_bytes(bytes.data(), bytes.size(), out, &err,
                                    nullptr, nullptr, nullptr, &policy);
            if (!ok || out.pages.empty()) {
                std::printf("FAIL v5_accept %s: ok=%d pages=%zu err=%s\n",
                            tag, int(ok), out.pages.size(), err.c_str());
                ++failures;
            }
        };

        auto base_fn = [](const char* name, int32_t fsz = 64) {
            ThinFunction f;
            f.name = name;
            f.slot = 0;
            f.frame.frame_size = fsz;
            f.frame.rbx_save_offset = -8;
            f.frame.next_local_off = fsz;
            auto i64_ty = std::make_shared<Type>();
            i64_ty->prim = Prim::I64;
            f.ret_type = i64_ty.get();
            f.owned_types.push_back(i64_ty);
            ThinBlock b;
            b.id = 0;
            b.term.kind = TermKind::Return;
            b.term.ret = 0;
            f.blocks.push_back(std::move(b));
            return f;
        };

        auto mk_slice_type = [](ThinFunction& f, Prim elem_p = Prim::I64) -> const Type* {
            auto et = std::make_shared<Type>();
            et->prim = elem_p;
            auto st = std::make_shared<Type>();
            st->is_slice = true;
            st->elem = et;
            f.owned_types.push_back(et);
            f.owned_types.push_back(st);
            return st.get();
        };

        auto add_slice_param = [&](ThinFunction& f, int32_t off) -> const Type* {
            const Type* st = mk_slice_type(f);
            ThinFramePlan::ParamSpill p;
            p.name = "s"; p.ty = st; p.off = off; p.word0 = 0; p.nwords = 2;
            f.frame.params.push_back(p);
            return st;
        };

        // 1. RV10 direct exploit: FieldAddr(-24 + 32 = +8, saved lr/ret) + StoreAddr.
        {
            ThinFunction f = base_fn("rv10_direct");
            const Type* i64 = f.owned_types[0].get();
            ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 1; fa.meta.frame_off = -24; fa.meta.field_off = 32; fa.meta.width = 8; fa.meta.type = i64;
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 2; ci.imm.i = 0x4141414142424242LL; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 2; sa.src2 = 1; sa.meta.frame_off = 0; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {fa, ci, sa};
            expect_v5_reject("rv10_fieldaddr_plus_storeaddr_lr", f, "RV10");
        }
        // 2. RV10 split displacement: FieldAddr(-24, 0) (in-frame) + StoreAddr(+32) -> [fp+8].
        {
            ThinFunction f = base_fn("rv10_split");
            const Type* i64 = f.owned_types[0].get();
            ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 1; fa.meta.frame_off = 0; fa.meta.field_off = -24; fa.meta.width = 8; fa.meta.type = i64;
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 2; ci.imm.i = 0x4141414142424242LL; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 2; sa.src2 = 1; sa.meta.frame_off = 32; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {fa, ci, sa};
            expect_v5_reject("rv10_split_disp_lr", f, "outside frame");
        }
        // 3. RV10 targeting saved fp ([fp+0]).
        {
            ThinFunction f = base_fn("rv10_fp");
            const Type* i64 = f.owned_types[0].get();
            ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 1; fa.meta.frame_off = 0; fa.meta.field_off = -24; fa.meta.width = 8; fa.meta.type = i64;
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 2; ci.imm.i = 0; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 2; sa.src2 = 1; sa.meta.frame_off = 24; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {fa, ci, sa};
            expect_v5_reject("rv10_split_disp_fp", f, "outside frame");
        }
        // 4. RV10 targeting callee-saved rbx/x20 save slot ([fp-8]).
        {
            ThinFunction f = base_fn("rv10_save_slot");
            const Type* i64 = f.owned_types[0].get();
            ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 1; fa.meta.frame_off = 0; fa.meta.field_off = -24; fa.meta.width = 8; fa.meta.type = i64;
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 2; ci.imm.i = 0x41414141; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 2; sa.src2 = 1; sa.meta.frame_off = 16; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {fa, ci, sa};
            expect_v5_reject("rv10_save_slot", f, "saved register slot");
        }
        // 5. RV10 laundered through Add(addr, 32).
        {
            ThinFunction f = base_fn("rv10_add_launder");
            const Type* i64 = f.owned_types[0].get();
            ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 1; fa.meta.frame_off = 0; fa.meta.field_off = -24; fa.meta.width = 8; fa.meta.type = i64;
            ThinInstr ad; ad.op = ThinOp::Add; ad.dst = 2; ad.src1 = 1; ad.imm.i = 32; ad.meta.width = 8; ad.meta.type = i64;
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 3; ci.imm.i = 1; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 3; sa.src2 = 2; sa.meta.frame_off = 0; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {fa, ad, ci, sa};
            expect_v5_reject("rv10_add_launder", f, "outside frame");
        }
        // 6. RV10 laundered across blocks via StoreFrame / LoadFrame.
        {
            ThinFunction f = base_fn("rv10_cross_block", 64);
            const Type* i64 = f.owned_types[0].get();
            ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 1; fa.meta.frame_off = 0; fa.meta.field_off = -24; fa.meta.width = 8; fa.meta.type = i64;
            ThinInstr sf; sf.op = ThinOp::StoreFrame; sf.src1 = 1; sf.meta.frame_off = -32; sf.meta.width = 8; sf.meta.type = i64;
            f.blocks[0].instrs = {fa, sf};
            f.blocks[0].term.kind = TermKind::Jmp; f.blocks[0].term.target = 1;
            ThinBlock b1; b1.id = 1;
            ThinInstr lf; lf.op = ThinOp::LoadFrame; lf.dst = 2; lf.meta.frame_off = -32; lf.meta.width = 8; lf.meta.type = i64;
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 3; ci.imm.i = 99; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 3; sa.src2 = 2; sa.meta.frame_off = 32; sa.meta.width = 8; sa.meta.type = i64;
            b1.instrs = {lf, ci, sa};
            b1.term.kind = TermKind::Return; b1.term.ret = 0;
            f.blocks.push_back(std::move(b1));
            expect_v5_reject("rv10_cross_block_spill", f, "outside frame");
        }
        // 7. Below-frame negative StoreAddr displacement.
        {
            ThinFunction f = base_fn("neg_disp", 64);
            const Type* i64 = f.owned_types[0].get();
            ThinInstr fa; fa.op = ThinOp::FieldAddr; fa.dst = 1; fa.meta.frame_off = 0; fa.meta.field_off = -64; fa.meta.width = 8; fa.meta.type = i64;
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 2; ci.imm.i = 1; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 2; sa.src2 = 1; sa.meta.frame_off = -16; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {fa, ci, sa};
            expect_v5_reject("below_frame_neg_disp", f, "outside frame");
        }
        // 8. Arbitrary integer base pointer for StoreAddr.
        {
            ThinFunction f = base_fn("arb_int_store");
            const Type* i64 = f.owned_types[0].get();
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 1; ci.imm.i = 0x41414141; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 1; sa.src2 = 1; sa.meta.frame_off = 0; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {ci, sa};
            expect_v5_reject("arb_int_storeaddr", f, "no valid provenance");
        }
        // 9. Arbitrary integer base pointer for computed LoadFrame.
        {
            ThinFunction f = base_fn("arb_int_load");
            const Type* i64 = f.owned_types[0].get();
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 1; ci.imm.i = 0x41414141; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr lf; lf.op = ThinOp::LoadFrame; lf.dst = 2; lf.src1 = 1; lf.meta.field_off = 0; lf.meta.width = 8; lf.meta.type = i64;
            f.blocks[0].instrs = {ci, lf};
            expect_v5_reject("arb_int_loadframe", f, "no valid provenance");
        }
        // 10. Arbitrary integer base pointer for IndexAddr.
        {
            ThinFunction f = base_fn("arb_int_idx");
            const Type* i64 = f.owned_types[0].get();
            ThinInstr ci; ci.op = ThinOp::ConstInt; ci.dst = 1; ci.imm.i = 0x41414141; ci.meta.width = 8; ci.meta.type = i64;
            ThinInstr ia; ia.op = ThinOp::IndexAddr; ia.dst = 2; ia.src1 = 1; ia.src2 = 0; ia.imm.i = 0; ia.meta.width = 8; ia.meta.type = i64;
            f.blocks[0].instrs = {ci, ia};
            expect_v5_reject("arb_int_indexaddr", f, "no valid provenance");
        }
        // 11. Slice IndexAddr without any BoundsCheck.
        {
            ThinFunction f = base_fn("no_bcheck", 64);
            const Type* i64 = f.owned_types[0].get();
            const Type* st = add_slice_param(f, -32);
            ThinInstr lf; lf.op = ThinOp::LoadFrame; lf.dst = 1; lf.meta.frame_off = -32; lf.meta.type = st; lf.meta.width = 8;
            ThinInstr ix; ix.op = ThinOp::ConstInt; ix.dst = 3; ix.imm.i = 0; ix.meta.width = 8; ix.meta.type = i64;
            ThinInstr ia; ia.op = ThinOp::IndexAddr; ia.dst = 4; ia.src1 = 1; ia.src2 = 3; ia.meta.width = 8; ia.meta.type = i64;
            f.blocks[0].instrs = {lf, ix, ia};
            expect_v5_reject("slice_index_no_bcheck", f, "BoundsCheck");
        }
        // 12. Slice IndexAddr with BoundsCheck in non-dominating sibling branch.
        {
            ThinFunction f = base_fn("nondom_bcheck", 64);
            const Type* i64 = f.owned_types[0].get();
            const Type* st = add_slice_param(f, -32);
            ThinInstr lf; lf.op = ThinOp::LoadFrame; lf.dst = 1; lf.meta.frame_off = -32; lf.meta.type = st; lf.meta.width = 8;
            ThinInstr ix; ix.op = ThinOp::ConstInt; ix.dst = 3; ix.imm.i = 5; ix.meta.width = 8; ix.meta.type = i64;
            ThinInstr c; c.op = ThinOp::ConstBool; c.dst = 4; c.imm.i = 1; c.meta.width = 1;
            f.blocks[0].instrs = {lf, ix, c};
            f.blocks[0].term.kind = TermKind::Branch; f.blocks[0].term.cond = 4; f.blocks[0].term.target = 1; f.blocks[0].term.false_target = 2;
            ThinBlock b1; b1.id = 1;
            ThinInstr bc; bc.op = ThinOp::BoundsCheck; bc.src1 = 3; bc.src2 = 2; bc.meta.width = 8;
            b1.instrs = {bc}; b1.term.kind = TermKind::Jmp; b1.term.target = 2;
            ThinBlock b2; b2.id = 2;
            ThinInstr ia; ia.op = ThinOp::IndexAddr; ia.dst = 5; ia.src1 = 1; ia.src2 = 3; ia.meta.width = 8; ia.meta.type = i64;
            b2.instrs = {ia}; b2.term.kind = TermKind::Return; b2.term.ret = 0;
            f.blocks.push_back(std::move(b1));
            f.blocks.push_back(std::move(b2));
            expect_v5_reject("slice_index_nondom_bcheck", f, "BoundsCheck");
        }
        // 13. Out-of-frame MakeSlice reaching saved fp/lr.
        {
            ThinFunction f = base_fn("oob_makeslice", 64);
            const Type* st = mk_slice_type(f, Prim::I64);
            ThinInstr ms; ms.op = ThinOp::MakeSlice; ms.dst = 1; ms.meta.frame_off = -16; ms.meta.len = 10; ms.meta.type = st; ms.meta.width = 8;
            f.blocks[0].instrs = {ms};
            expect_v5_reject("oob_frame_makeslice", f, "outside frame");
        }
        // 14. Out-of-bounds displacement on a checked SliceElem.
        {
            ThinFunction f = base_fn("oob_slice_elem_disp", 64);
            const Type* i64 = f.owned_types[0].get();
            const Type* st = add_slice_param(f, -32);
            ThinInstr lf; lf.op = ThinOp::LoadFrame; lf.dst = 1; lf.meta.frame_off = -32; lf.meta.type = st; lf.meta.width = 8;
            ThinInstr ix; ix.op = ThinOp::ConstInt; ix.dst = 3; ix.imm.i = 0; ix.meta.width = 8; ix.meta.type = i64;
            ThinInstr bc; bc.op = ThinOp::BoundsCheck; bc.src1 = 3; bc.src2 = 2; bc.meta.width = 8;
            ThinInstr ia; ia.op = ThinOp::IndexAddr; ia.dst = 4; ia.src1 = 1; ia.src2 = 3; ia.meta.width = 8; ia.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 3; sa.src2 = 4; sa.meta.frame_off = 8; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {lf, ix, bc, ia, sa};
            expect_v5_reject("oob_slice_elem_disp", f, "exceeds slice element size");
        }
        // 15. Write through read-only ConstStringRef slice.
        {
            ThinFunction f = base_fn("ro_conststr_write", 64);
            const Type* i64 = f.owned_types[0].get();
            const Type* st = mk_slice_type(f, Prim::U8);
            f.rodata = {'a', 'b', 'c', 'd'};
            ThinInstr cs; cs.op = ThinOp::ConstStringRef; cs.dst = 1; cs.meta.base_kind = AbsFixup::FunctionRodataBase; cs.meta.addend = 0; cs.meta.len = 4; cs.meta.type = st; cs.meta.width = 8;
            ThinInstr ix; ix.op = ThinOp::ConstInt; ix.dst = 3; ix.imm.i = 0; ix.meta.width = 8; ix.meta.type = i64;
            ThinInstr ia; ia.op = ThinOp::IndexAddr; ia.dst = 4; ia.src1 = 1; ia.src2 = 3; ia.meta.width = 1; ia.meta.type = st->elem.get();
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 3; sa.src2 = 4; sa.meta.frame_off = 0; sa.meta.width = 1; sa.meta.type = st->elem.get();
            f.blocks[0].instrs = {cs, ix, ia, sa};
            expect_v5_reject("ro_conststr_write", f, "read-only");
        }
        // 16. Dynamic frame IndexAddr with out-of-frame BoundsCheck limit.
        {
            ThinFunction f = base_fn("oob_frame_idx_bcheck", 64);
            const Type* i64 = f.owned_types[0].get();
            ThinFramePlan::ParamSpill p; p.name = "k"; p.ty = i64; p.off = -16; p.word0 = 0; p.nwords = 1;
            f.frame.params.push_back(p);
            ThinInstr lk; lk.op = ThinOp::LoadFrame; lk.dst = 1; lk.meta.frame_off = -16; lk.meta.width = 8; lk.meta.type = i64;
            ThinInstr bc; bc.op = ThinOp::BoundsCheck; bc.src1 = 1; bc.imm.i = 10; bc.meta.width = 8;
            ThinInstr ia; ia.op = ThinOp::IndexAddr; ia.dst = 2; ia.src1 = 0; ia.src2 = 1; ia.meta.frame_off = -64; ia.meta.width = 8; ia.meta.type = i64;
            f.blocks[0].instrs = {lk, bc, ia};
            expect_v5_reject("oob_frame_idx_bcheck", f, "outside frame");
        }
        // 17. Positive control: valid BoundsCheck-dominated slice IndexAddr + StoreAddr.
        {
            ThinFunction f = base_fn("ok_slice_store", 64);
            const Type* i64 = f.owned_types[0].get();
            const Type* st = add_slice_param(f, -32);
            ThinInstr lf; lf.op = ThinOp::LoadFrame; lf.dst = 1; lf.meta.frame_off = -32; lf.meta.type = st; lf.meta.width = 8;
            ThinInstr ix; ix.op = ThinOp::ConstInt; ix.dst = 3; ix.imm.i = 0; ix.meta.width = 8; ix.meta.type = i64;
            ThinInstr bc; bc.op = ThinOp::BoundsCheck; bc.src1 = 3; bc.src2 = 2; bc.meta.width = 8;
            ThinInstr ia; ia.op = ThinOp::IndexAddr; ia.dst = 4; ia.src1 = 1; ia.src2 = 3; ia.meta.width = 8; ia.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 3; sa.src2 = 4; sa.meta.frame_off = 0; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {lf, ix, bc, ia, sa};
            expect_v5_accept("ok_slice_index_store", f);
        }
        // 18. Positive control: valid view-index fast path (hi < N+1, i < hi -> i < N).
        {
            ThinFunction f = base_fn("ok_view_idx", 64);
            const Type* i64 = f.owned_types[0].get();
            ThinFramePlan::ParamSpill p; p.name = "n"; p.ty = i64; p.off = -16; p.word0 = 0; p.nwords = 1;
            f.frame.params.push_back(p);
            ThinInstr lh; lh.op = ThinOp::LoadFrame; lh.dst = 1; lh.meta.frame_off = -16; lh.meta.width = 8; lh.meta.type = i64;
            ThinInstr bch; bch.op = ThinOp::BoundsCheck; bch.src1 = 1; bch.imm.i = 6; bch.meta.width = 8; // hi <= 5
            ThinInstr li; li.op = ThinOp::LoadFrame; li.dst = 2; li.meta.frame_off = -16; li.meta.width = 8; li.meta.type = i64;
            ThinInstr bci; bci.op = ThinOp::BoundsCheck; bci.src1 = 2; bci.src2 = 1; bci.meta.width = 8; // i < hi => i < 5
            // 5 * 8 = 40 bytes at [-64, -24) — strictly below save slot [-8, 0) and within [-64, 0)
            ThinInstr ia; ia.op = ThinOp::IndexAddr; ia.dst = 3; ia.src1 = 0; ia.src2 = 2; ia.meta.frame_off = -64; ia.meta.width = 8; ia.meta.type = i64;
            ThinInstr sa; sa.op = ThinOp::StoreAddr; sa.src1 = 2; sa.src2 = 3; sa.meta.frame_off = 0; sa.meta.width = 8; sa.meta.type = i64;
            f.blocks[0].instrs = {lh, bch, li, bci, ia, sa};
            expect_v5_accept("ok_view_index_fast_path", f);
        }
    }

    std::printf("em loader hardening: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
