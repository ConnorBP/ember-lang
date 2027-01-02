// em_v5_mixed_test.cpp — D8: v5 mixed-mode (.em with IR + raw-x86 functions) +
// the v5 secure-default raw-x86 rejection (EM_FORMAT_RED_TEAM 2026-07-11,
// D8 follow-up / MAINTENANCE_LOG 2026-07-12 candidate #1).
//
// The v5 loader supports MIXED mode: a single .em module where SOME functions
// ship an ir_blob (is_ir=1, re-emitted from IR at load time) and OTHERS ship
// raw x86 (is_ir=0, the v4 per-fn body). This is a first-class supported
// combination (src/em_loader.cpp, src/em_file.hpp:42-66) (audit finding D8,
// docs/audit/AUDIT_2026-07-11_DOCS_TESTS.md).
//
// SECURITY MODEL (what this test pins): the secure default (EmLoadPolicy ==
// nullptr) refuses every unsigned module, all-IR or not. A host that trusts the
// maker passes EmLoadPolicy{allow_unsigned_ir=true} and gets ONLY all-IR v5
// modules: one that contains ANY raw-x86 fallback function (is_ir=0) is an
// arbitrary-code-execution surface by construction — exactly the surface FIX 3
// rejects for v1-v4 — and is REJECTED BEFORE any executable allocation, with a
// clear "raw x86 ... rejected by default ... allow_raw_x86=true" error and NO
// exec page. A host that needs to load mixed/raw v5 artifacts passes
// EmLoadPolicy{allow_raw_x86=true}; under that policy the raw-x86 functions
// load as raw x86 and the IR functions re-emit as usual.
//
// This test builds a 2-function v5 module:
//   - add(a,b):   IR function (is_ir=1)  — lower_function + serialize_thin_function
//   - double(x):  raw-x86 (is_ir=0)       — compile_func with IR OFF, raw bytes
//
// and asserts, in order:
//   Part 1: the mixed module is well-formed (IR fn + raw-x86 fn).
//   Part 2: allow_unsigned_ir REJECTS the mixed module — load fails with a
//           "raw x86 ... rejected by default" error and NO exec page is
//           allocated. No policy at all rejects it as unsigned.
//   Part 2b: an all-IR v5 module (only `add`) is REJECTED by the secure default
//           and by an explicit allow_unsigned_ir=false, and LOADS under
//           allow_unsigned_ir=true.
//   Part 3: the mixed module LOADS under explicit EmLoadPolicy{allow_raw_x86=true}
//           (back-compat opt-in); both functions are callable and
//           value-equivalent (add(3,4)==7, double(21)==42).
//   Part 4: hand-crafted malformed v5 records are rejected FOR THE INTENDED
//           REASON (the error text is asserted, so an earlier unrelated
//           rejection cannot satisfy the check):
//             - is_ir=1 with ir_blob_len=0 -> the P6 "is_ir=1 with empty
//               ir_blob" branch. The writer derives is_ir from
//               !ir_blob.empty(), so it can never produce this record; the
//               bytes are patched by hand. (em_v5_ir_test's "empty ir_blob"
//               case writes is_ir=0 + code_size=0 and is rejected at
//               code_size, NOT at P6 — it does not cover this branch.)
//             - is_ir=2 -> "invalid is_ir byte".
//             - the unpatched control (is_ir=0, empty raw body) -> code_size.
//
// Fuzz seeding (CI fuzzer job): `em_v5_mixed_test --write-seeds DIR` writes
// the all-IR and the mixed v5 modules built below into DIR (same compiler =>
// same EM_BUILD_ID/ABI hash as the fuzz harness) and exits WITHOUT loading or
// executing anything. A committed seed corpus cannot work across compilers
// because the build ID is toolchain-specific.

#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"
#include "../src/thin_lower.hpp"
#include "../src/thin_ir.hpp"
#include "../src/thin_ir_ser.hpp"
#include "../src/thin_emit.hpp"
#include "../src/engine.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/jit_memory.hpp"
#include "../src/em_file.hpp"
#include "../src/em_writer.hpp"
#include "../src/em_loader.hpp"
#include "../src/module_linker.hpp"

#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;
// The loader refuses an unsigned IR module unless the host says so; these tests load what they wrote themselves.
static const ember::EmLoadPolicy IR_POLICY = [] { ember::EmLoadPolicy p; p.allow_unsigned_ir = true; return p; }();

static int failures = 0;
static void check(bool ok, const char* msg) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", msg);
    if (!ok) failures++;
}

static int64_t call1_i64(void* entry, int64_t a) {
    using F = int64_t(*)(int64_t);
    return reinterpret_cast<F>(entry)(a);
}
static int64_t call2_i64(void* entry, int64_t a, int64_t b) {
    using F = int64_t(*)(int64_t, int64_t);
    return reinterpret_cast<F>(entry)(a, b);
}

int main(int argc, char** argv) {
    std::string seeds_dir;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--write-seeds" && i + 1 < argc) seeds_dir = argv[++i];
        else { std::fprintf(stderr, "usage: em_v5_mixed_test [--write-seeds DIR]\n"); return 2; }
    }
    std::printf("=== em_v5_mixed_test: D8 v5 mixed-mode + secure-default raw-x86 rejection ===\n");

    // Source: two independent functions, no cross-calls, no natives.
    //   add(a,b)    -> a+b          (will be the IR function, is_ir=1)
    //   double(x)   -> x*2          (will be the raw-x86 function, is_ir=0)
    const std::string src =
        "fn add(a: i64, b: i64) -> i64 { return a + b; }\n"
        "fn double(x: i64) -> i64 { return x * 2; }\n";

    auto lr = tokenize(src, "<v5_mixed>");
    if (!lr.ok) { std::printf("FAIL: lex: %s\n", lr.error.c_str()); return 1; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("FAIL: parse: %s\n", pr.error.c_str()); return 1; }

    // Slots + sema.
    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = slots[fn.name]; }
    std::unordered_map<std::string, NativeSig> natives;  // none needed
    auto layouts = build_struct_layouts(pr.program);
    auto sr = sema(pr.program, natives, slots, 0, nullptr, &layouts);
    if (!sr.ok) { std::printf("FAIL: sema:\n"); for (auto& e : sr.errors) std::printf("  %s\n", e.msg.c_str()); return 1; }
    check(true, "lex+parse+sema succeeded for 2-function source");

    // --- IR half: lower `add` via the IR path and serialize to ir_blob ---
    CodeGenCtx ictx;
    ictx.natives = &natives;
    ictx.script_slots = &slots;
    ictx.structs = &layouts;
    ictx.enable_ir_backend = true;
    const FuncDecl* add_decl = nullptr;
    const FuncDecl* dbl_decl = nullptr;
    for (const auto& fn : pr.program.funcs) {
        if (fn.name == "add") add_decl = &fn;
        if (fn.name == "double") dbl_decl = &fn;
    }
    if (!add_decl || !dbl_decl) { std::printf("FAIL: could not find add/double decls\n"); return 1; }

    ThinFunction add_thf = lower_function(*add_decl, ictx);
    if (add_thf.blocks.empty()) { std::printf("FAIL: lower gave empty blocks for add\n"); return 1; }
    check(true, "lower_function produced IR for `add` (serializable)");

    std::string serr;
    std::vector<uint8_t> add_blob;
    if (!serialize_thin_function(add_thf, add_blob, &serr)) {
        std::printf("FAIL: serialize_thin_function(add): %s\n", serr.c_str()); return 1;
    }
    check(!add_blob.empty(), "serialize_thin_function produced non-empty ir_blob for add");

    // --- raw-x86 half: compile `double` via compile_func with IR OFF ---
    // We need the tree-walker (IR off) to produce raw x86 bytes + relocs.
    // Use a DispatchTable so the dispatch_base imm64 is available (double has
    // no calls, so no relocs will be produced, but the ctx field is required).
    DispatchTable table(2);
    CodeGenCtx rctx;
    rctx.natives = &natives;
    rctx.script_slots = &slots;
    rctx.structs = &layouts;
    rctx.dispatch_base = int64_t(table.base());
    rctx.globals_base = 0;
    rctx.enable_ir_backend = false;  // tree-walker -> raw x86 bytes
    CompiledFn dbl_cf = compile_func(*dbl_decl, rctx);
    if (dbl_cf.bytes.empty()) { std::printf("FAIL: compile_func gave empty bytes for double\n"); return 1; }
    check(!dbl_cf.bytes.empty(), "compile_func produced raw x86 bytes for `double` (IR off)");

    // --- build the MIXED EmModule ---
    EmModule mod;
    // Function 0: add (is_ir=1 — ir_blob populated, code empty)
    {
        EmFunctionRecord rec;
        rec.name = "add";
        rec.slot_index = uint32_t(add_decl->slot);
        rec.ir_blob = add_blob;  // non-empty -> writer emits is_ir=1
        rec.signature.ret = Type{Prim::I64};
        rec.signature.params.push_back(Type{Prim::I64});
        rec.signature.params.push_back(Type{Prim::I64});
        mod.functions.push_back(std::move(rec));
    }
    // Function 1: double (is_ir=0 — ir_blob empty, code populated)
    {
        EmFunctionRecord rec;
        rec.name = "double";
        rec.slot_index = uint32_t(dbl_decl->slot);
        rec.code = dbl_cf.bytes;     // raw x86 -> writer emits is_ir=0
        rec.rodata = dbl_cf.rodata;
        rec.signature.ret = Type{Prim::I64};
        rec.signature.params.push_back(Type{Prim::I64});
        // relocs + native_bindings: none (double has no calls/natives)
        mod.functions.push_back(std::move(rec));
    }
    mod.globals = {};
    mod.entry_slot = uint32_t(slots["add"]);  // entry = add (arbitrary)
    mod.name_table.emplace_back("add", uint32_t(slots["add"]));
    mod.name_table.emplace_back("double", uint32_t(slots["double"]));

    // Sanity: confirm the mixed shape before serialization.
    check(!mod.functions[0].ir_blob.empty() && mod.functions[0].code.empty(),
          "fn 0 (add) is IR: ir_blob non-empty, code empty");
    check(mod.functions[1].ir_blob.empty() && !mod.functions[1].code.empty(),
          "fn 1 (double) is raw-x86: ir_blob empty, code non-empty");

    // --- fuzz-seed mode: write the v5 modules and stop (no load/execute) ---
    if (!seeds_dir.empty()) {
        EmModule ir_only_seed;
        ir_only_seed.functions.push_back(mod.functions[0]);   // `add` (is_ir=1)
        ir_only_seed.entry_slot = mod.entry_slot;
        ir_only_seed.name_table.emplace_back("add", uint32_t(slots["add"]));
        std::error_code ec;
        std::filesystem::create_directories(seeds_dir, ec);
        int written = 0;
        const std::pair<const char*, const EmModule*> seeds[] = {
            {"seed_v5_ir_only.em", &ir_only_seed}, {"seed_v5_mixed.em", &mod}};
        for (const auto& [name, m] : seeds) {
            std::string p = (std::filesystem::path(seeds_dir) / name).string();
            std::string e;
            if (!write_em_file_v5(*m, p.c_str(), &e)) {
                std::fprintf(stderr, "FAIL: write seed %s: %s\n", p.c_str(), e.c_str());
                return 1;
            }
            ++written;
        }
        std::printf("wrote %d v5 seed module(s) to %s\n", written, seeds_dir.c_str());
        return 0;
    }

    // --- write the mixed v5 module ---
    auto mixed_path = std::filesystem::temp_directory_path() / "em_v5_mixed_test.em";
    std::string werr;
    if (!write_em_file_v5(mod, mixed_path.string().c_str(), &werr)) {
        std::printf("FAIL: write_em_file_v5: %s\n", werr.c_str()); return 1;
    }
    check(true, "write_em_file_v5 succeeded for mixed module");

    // ============================================================
    // Part 2: allow_unsigned_ir alone REJECTS the mixed module.
    // The mixed module contains a raw-x86 function (double, is_ir=0) — an
    // arbitrary-code-execution surface. Without allow_raw_x86 the loader
    // must reject it BEFORE any executable allocation, with a clear
    // error and NO exec page. This is the v5 mixed-mode raw-x86 secure-default
    // gate (the fix this test pins).
    // ============================================================
    std::printf("\nPart 2: allow_unsigned_ir rejects a mixed (raw-x86-bearing) v5 module\n");
    {
        LoadedModule lm;
        std::string lerr;
        check(!load_em_file(mixed_path.string().c_str(), lm, &lerr, nullptr, &natives) && lm.pages.empty() &&
              lerr.find("unsigned v5 module refused by default") != std::string::npos,
              "mixed v5 module rejected by the secure default as unsigned");
        bool loaded = load_em_file(mixed_path.string().c_str(), lm, &lerr,
                                   nullptr, &natives, nullptr, &IR_POLICY);
        bool rejected = !loaded && lm.pages.empty();
        bool clear = !loaded &&
                     lerr.find("raw x86") != std::string::npos &&
                     lerr.find("rejected by default") != std::string::npos &&
                     lerr.find("allow_raw_x86") != std::string::npos;
        check(rejected, "mixed v5 module rejected under allow_unsigned_ir (no exec page)");
        check(clear, "rejection error names 'raw x86', 'rejected by default', 'allow_raw_x86'");
        if (!loaded && !clear)
            std::printf("    err: %s\n", lerr.c_str());
        if (loaded)
            std::printf("    UNEXPECTED: allow_unsigned_ir loaded a raw-x86-bearing v5 module\n");
    }

    // ============================================================
    // Part 2b: an all-IR v5 module nobody signed. The secure default refuses
    // it before parsing; the host's explicit word lets it in, and it works.
    // ============================================================
    std::printf("\nPart 2b: an unsigned all-IR v5 module loads only under allow_unsigned_ir\n");
    {
        EmModule ir_only;
        {
            EmFunctionRecord rec;
            rec.name = "add";
            rec.slot_index = uint32_t(add_decl->slot);
            rec.ir_blob = add_blob;  // is_ir=1, no code
            rec.signature.ret = Type{Prim::I64};
            rec.signature.params.push_back(Type{Prim::I64});
            rec.signature.params.push_back(Type{Prim::I64});
            ir_only.functions.push_back(std::move(rec));
        }
        ir_only.globals = {};
        ir_only.entry_slot = uint32_t(slots["add"]);
        ir_only.name_table.emplace_back("add", uint32_t(slots["add"]));

        auto ir_path = std::filesystem::temp_directory_path() / "em_v5_ir_only_test.em";
        std::string iwerr;
        if (!write_em_file_v5(ir_only, ir_path.string().c_str(), &iwerr)) {
            std::printf("FAIL: write_em_file_v5(ir_only): %s\n", iwerr.c_str());
            std::filesystem::remove(mixed_path);
            return 1;
        }

        LoadedModule lm;
        std::string lerr;
        const EmLoadPolicy closed{};
        for (const EmLoadPolicy* p : {static_cast<const EmLoadPolicy*>(nullptr), &closed}) {
            bool in = load_em_file(ir_path.string().c_str(), lm, &lerr, nullptr, &natives, nullptr, p);
            check(!in && lm.pages.empty() && lm.dispatch.empty() &&
                  lerr.find("unsigned v5 module refused by default") != std::string::npos,
                  p ? "all-IR v5 module rejected with allow_unsigned_ir=false" : "all-IR v5 module rejected by the secure default");
        }
        bool loaded = load_em_file(ir_path.string().c_str(), lm, &lerr,
                                   nullptr, &natives, nullptr, &IR_POLICY);
        check(loaded && lm.format_version == EM_VERSION_V5,
              "all-IR v5 module accepted under allow_unsigned_ir (v5)");
        check(loaded && !lm.pages.empty(),
              "all-IR v5 module got an exec page (IR re-emit)");
        if (!loaded) {
            std::printf("    err: %s\n", lerr.c_str());
            std::filesystem::remove(ir_path);
            std::filesystem::remove(mixed_path);
            return 1;
        }
        void* ir_add = lm.entry_by_name("add");
        check(ir_add != nullptr, "entry_by_name(add) resolved (all-IR)");
        if (ir_add) {
            check(call2_i64(ir_add, 3, 4) == 7, "all-IR: add(3,4) == 7");
            check(call2_i64(ir_add, -10, 25) == 15, "all-IR: add(-10,25) == 15");
        }
        std::filesystem::remove(ir_path);
    }

    // ============================================================
    // Part 3: EXPLICIT EmLoadPolicy{allow_raw_x86=true} ACCEPTS the mixed
    // module (back-compat opt-in). Under this policy the raw-x86 `double`
    // loads as raw x86 and the IR `add` re-emits; both are callable and
    // value-equivalent.
    // ============================================================
    std::printf("\nPart 3: explicit allow_raw_x86=true accepts mixed module (back-compat)\n");
    {
        LoadedModule lm;
        std::string lerr;
        EmLoadPolicy allow{0u, true};  // allow_raw_x86 = true (back-compat opt-in)
        bool loaded = load_em_file(mixed_path.string().c_str(), lm, &lerr,
                                   nullptr, &natives, nullptr, &allow);
        if (!loaded) {
            std::printf("FAIL: load_em_file(allow_raw_x86=true): %s\n", lerr.c_str());
            std::filesystem::remove(mixed_path); return 1;
        }
        check(loaded && lm.format_version == EM_VERSION_V5,
              "mixed module accepted with allow_raw_x86=true (v5)");
        check(!lm.pages.empty(), "exec page allocated (IR re-emit + raw-x86 load)");

        void* loaded_add = lm.entry_by_name("add");
        void* loaded_dbl = lm.entry_by_name("double");
        if (!loaded_add) { std::printf("FAIL: entry_by_name(\"add\") null\n"); std::filesystem::remove(mixed_path); return 1; }
        if (!loaded_dbl) { std::printf("FAIL: entry_by_name(\"double\") null\n"); std::filesystem::remove(mixed_path); return 1; }
        check(loaded_add != nullptr, "entry_by_name(add) resolved");
        check(loaded_dbl != nullptr, "entry_by_name(double) resolved");

        // add: IR-re-emitted function.
        check(call2_i64(loaded_add, 3, 4) == 7, "mixed: add(3,4) == 7 (IR function, re-emitted)");
        check(call2_i64(loaded_add, -10, 25) == 15, "mixed: add(-10,25) == 15 (IR function)");

        // double: raw-x86 function (loaded as raw x86 under the opt-in).
        check(call1_i64(loaded_dbl, 21) == 42, "mixed: double(21) == 42 (raw-x86 function)");
        check(call1_i64(loaded_dbl, 0) == 0, "mixed: double(0) == 0 (raw-x86 function)");
    }

    std::filesystem::remove(mixed_path);

    // ============================================================
    // Part 4: hand-crafted malformed v5 records, each rejected for the
    // INTENDED reason (error substring asserted, no exec page).
    // The writer derives is_ir from !ir_blob.empty(), so a record with
    // is_ir=1 and an empty blob cannot be written directly. Instead write a
    // record with BOTH ir_blob and code empty: the writer emits
    //   u16 name_len, name, u32 slot, u8 is_ir=0, signature,
    //   u32 code_size=0, u32 rodata_size=0, ...
    // Flipping the is_ir byte to 1 makes the loader read code_size (0) as
    // ir_blob_len -> the P6 branch. Flipping it to 2 hits the is_ir range
    // check. The unpatched bytes are the control (rejected at code_size).
    // ============================================================
    std::printf("\nPart 4: malformed v5 records (P6 / invalid is_ir / control)\n");
    {
        EmModule em;
        EmFunctionRecord rec;
        rec.name = "add";
        rec.slot_index = uint32_t(add_decl->slot);
        rec.signature.ret = Type{Prim::I64};
        rec.signature.params.push_back(Type{Prim::I64});
        rec.signature.params.push_back(Type{Prim::I64});
        em.functions.push_back(rec);   // ir_blob empty AND code empty
        em.entry_slot = uint32_t(slots["add"]);
        em.name_table.emplace_back("add", uint32_t(slots["add"]));
        std::vector<uint8_t> base;
        std::string bwerr;
        bool wrote = write_em_bytes_v5(em, base, &bwerr);
        check(wrote, "write_em_bytes_v5 wrote the empty-body record");
        if (!wrote) std::printf("    err: %s\n", bwerr.c_str());
        // is_ir byte offset: 40-byte header (10 u32s) + u16 name_len + name +
        // u32 slot_index.
        const size_t is_ir_off = size_t(EM_HEADER_SIZE) + 2 + rec.name.size() + 4;
        const bool located = wrote && base.size() > is_ir_off + 4 && base[is_ir_off] == 0;
        check(located, "is_ir byte located at header+2+name_len+4 (writer emitted 0)");
        if (located) {
            // allow_raw_x86 = true so the secure-default raw-x86 policy gate
            // can never be the reason a case is rejected.
            EmLoadPolicy allow{0u, true};
            auto expect_reject = [&](const std::vector<uint8_t>& bytes, const char* want,
                                     const char* label) {
                LoadedModule lm;
                std::string le;
                bool ok = load_em_bytes(bytes.data(), bytes.size(), lm, &le,
                                        nullptr, &natives, nullptr, &allow);
                bool good = !ok && lm.pages.empty() && le.find(want) != std::string::npos;
                check(good, label);
                if (!good)
                    std::printf("    want '%s', got: %s\n", want, ok ? "<LOADED>" : le.c_str());
            };
            expect_reject(base, "invalid/excessive code_size",
                          "control: is_ir=0 + empty raw body rejected at code_size");
            std::vector<uint8_t> p6 = base;
            p6[is_ir_off] = 1;
            expect_reject(p6, "is_ir=1 with empty ir_blob",
                          "P6: is_ir=1 + ir_blob_len=0 rejected by the P6 branch (no exec page)");
            std::vector<uint8_t> bad = base;
            bad[is_ir_off] = 2;
            expect_reject(bad, "invalid is_ir byte",
                          "is_ir=2 rejected as an invalid is_ir byte (no exec page)");
        }
    }

    std::printf("\nem_v5_mixed_test: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
