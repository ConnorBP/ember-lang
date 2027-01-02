// em_redteam_audit_test.cpp — regression tests for the .em format red-team
// audit (docs/audit/EM_FORMAT_RED_TEAM_2026-07-11.md).
//
// Three fixes were applied from the audit:
//   FIX 1 (Finding A, CRITICAL): frame_size=0 bypasses the frame_off bounds
//     check — tested in thin_ir_ser_test.cpp (validation_edge_cases, "Finding
//     A" cases A1/A2/A3). NOT repeated here (the validator is unit-tested
//     directly there).
//   FIX 2 (Finding B, HIGH): PERM_FFI not enforced at load time — tested here.
//     A hand-crafted .em with a native binding to a PERM_FFI-gated native is
//     rejected when module_permissions lacks PERM_FFI, and accepted when it
//     has it. Tests both the v2-v4 raw-x86 path (write_em_file = v3) and the
//     v5 IR path (write_em_file_v5).
//   FIX 3 (drop raw x86 v1-v4): refuse v1-v4 by default — tested here. A v3
//     .em is rejected by default (no EmLoadPolicy) and accepted with
//     EmLoadPolicy{allow_raw_x86=true}.
//
// Modeled on em_loader_hardening_test.cpp (the hand-built .em boundary test)
// + em_roundtrip_test.cpp's native-binding rejection pattern. Links ember +
// ember_frontend (the loader + writer + v5 IR re-emit path).

#include "../src/em_file.hpp"
#include "../src/em_writer.hpp"
#include "../src/em_loader.hpp"
#include "../src/binding_builder.hpp"  // PERM_FFI
#include "../src/thin_ir.hpp"
#include "../src/thin_ir_ser.hpp"      // serialize_thin_function
#include "../src/thin_lower.hpp"       // lower_function
#include "../src/thin_emit.hpp"        // emit_x64
#include "../src/codegen.hpp"          // CodeGenCtx
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/jit_memory.hpp"
#include "../src/engine.hpp"
#include "../src/context.hpp"          // context_t (F124 guard-trap checkpoint)
#include "../src/key_provider.hpp"     // DispatchKeyAdapter (F142 route-word fold)
#include "../thirdparty/ed25519/ed25519_ember.hpp"  // F82/F138/F141/F164 signing keys
extern "C" {
#include "../thirdparty/ed25519/ge.h"  // TC71: [s]B of an unclamped scalar (test only)
}

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace ember;
// The loader refuses an unsigned IR module unless the host says so; these tests load what they wrote themselves.
static const ember::EmLoadPolicy IR_POLICY = [] { ember::EmLoadPolicy p; p.allow_unsigned_ir = true; return p; }();
static EmLoadPolicy ir_policy(uint32_t perms) { EmLoadPolicy p = IR_POLICY; p.module_permissions = perms; return p; }

static int failures = 0;
static void check(bool ok, const char* msg) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", msg);
    if (!ok) ++failures;
}

static std::filesystem::path temp_path(const char* tag) {
    return std::filesystem::temp_directory_path() /
           (std::string("ember_em_redteam_") + tag + ".em");
}

// Best-effort temp-file cleanup. Uses the non-throwing std::error_code
// overload of std::filesystem::remove so a cleanup race (file already gone,
// held open, or permission flipped between create and cleanup) cannot throw
// and terminate the whole test harness. The error code is intentionally
// ignored: these are throwaway files in the temp directory, and a failed
// remove of an already-absent path is the benign common case.
static void remove_quiet(const std::filesystem::path& p) {
    std::error_code ec;
    std::filesystem::remove(p, ec);
}

// ─── FIX 2: PERM_FFI load-side enforcement ───
//
// Build a v3 .em with a native binding to a PERM_FFI-gated native, then:
//   (a) load with module_permissions = 0 -> REJECTED ("requires PERM_FFI")
//   (b) load with module_permissions = PERM_FFI -> ACCEPTED (the native binds)
//
// This is the v2-v4 raw-x86 native binding path (parse_file line ~424).

static bool test_perm_ffi_raw_x86() {
    std::printf("FIX 2 (Finding B): PERM_FFI load-side enforcement (v3 raw-x86 path)\n");

    // Build a v3 module with one function that has a native binding to a
    // PERM_FFI-gated native "ffi_secret". The function is a stub: mov rax,
    // [native_imm64]; ret. The native binding at offset 2 patches the imm64.
    EmModule mod;
    EmFunctionRecord fn;
    fn.name = "caller";
    fn.slot_index = 0;
    // mov rax, 0x0; ret  (the 0x0 imm64 is patched by the native binding)
    fn.code = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xC3};
    fn.signature.ret = make_prim(Prim::I64);
    EmNativeBinding bind;
    bind.offset = 2;
    bind.name = "ffi_secret";
    bind.signature.ret = make_prim(Prim::I64);
    fn.native_bindings.push_back(bind);
    mod.functions.push_back(fn);
    mod.entry_slot = 0;
    mod.name_table = {{"caller", 0}};

    const auto path = temp_path("ffi_raw");
    std::string werr;
    if (!write_em_file(mod, path.string().c_str(), &werr)) {
        std::printf("  FAIL: write_em_file: %s\n", werr.c_str());
        remove_quiet(path);
        return false;
    }

    // Register the native with PERM_FFI set + a dummy fn_ptr.
    std::unordered_map<std::string, NativeSig> natives;
    NativeSig sig;
    sig.name = "ffi_secret";
    sig.fn_ptr = reinterpret_cast<void*>(uintptr_t(0xDEAD));
    sig.ret = make_prim(Prim::I64);
    sig.permission = PERM_FFI;  // the gate
    natives["ffi_secret"] = sig;

    // (a) load WITHOUT PERM_FFI -> must be REJECTED.
    {
        LoadedModule lm;
        std::string lerr;
        EmLoadPolicy no_ffi{0u, true};  // allow_raw_x86=true (v3), no PERM_FFI
        bool ok = load_em_file(path.string().c_str(), lm, &lerr,
                               nullptr, &natives, nullptr, &no_ffi);
        bool rejected = !ok && lm.pages.empty();
        bool clear = lerr.find("PERM_FFI") != std::string::npos;
        check(!ok && rejected && clear,
              "(a) v3 .em with PERM_FFI native rejected (module lacks PERM_FFI)");
        if (!ok && !clear)
            std::printf("    err: %s\n", lerr.c_str());
    }

    // (b) load WITH PERM_FFI -> must be ACCEPTED.
    {
        LoadedModule lm;
        std::string lerr;
        EmLoadPolicy with_ffi{PERM_FFI, true};  // allow_raw_x86=true + PERM_FFI
        bool ok = load_em_file(path.string().c_str(), lm, &lerr,
                               nullptr, &natives, nullptr, &with_ffi);
        bool accepted = ok && lm.pages.size() == 1;
        check(accepted, "(b) v3 .em with PERM_FFI native accepted (module has PERM_FFI)");
        if (!accepted)
            std::printf("    err: %s\n", lerr.c_str());
    }

    remove_quiet(path);
    return true;
}

// ─── FIX 2 (v5 IR path): PERM_FFI load-side enforcement for v5 IR ───
//
// Build a v5 IR .em with a CallNative to a PERM_FFI-gated native, then:
//   (a) load with module_permissions = 0 -> REJECTED ("requires PERM_FFI")
//   (b) load with module_permissions = PERM_FFI -> ACCEPTED
//
// This is the v5 IR native rebind path (load_em_bytes_impl line ~665).

static bool test_perm_ffi_v5_ir() {
    std::printf("FIX 2 (Finding B): PERM_FFI load-side enforcement (v5 IR path)\n");

    // Lower a tiny function that calls a native: fn caller() -> i64 { return
    // ffi_secret(); }. This produces a ThinFunction with a CallNative instr.
    const std::string src =
        "fn caller() -> i64 { return ffi_secret(); }\n";
    auto lr = tokenize(src, "<ffi_v5>");
    if (!lr.ok) { std::printf("  FAIL: lex\n"); return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("  FAIL: parse: %s\n", pr.error.c_str()); return false; }

    std::unordered_map<std::string, int> slots;
    int si = 0;
    for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = slots[fn.name]; }

    // Register the native with PERM_FFI set + a real fn_ptr (a stub that
    // returns 42).
    std::unordered_map<std::string, NativeSig> natives;
    NativeSig sig;
    sig.name = "ffi_secret";
    sig.fn_ptr = reinterpret_cast<void*>(uintptr_t(0xDEAD));
    sig.ret = make_prim(Prim::I64);
    sig.permission = PERM_FFI;
    natives["ffi_secret"] = sig;

    auto layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0xA5;
    auto sr = sema(pr.program, natives, slots, PERM_FFI, nullptr, &layouts);
    if (!sr.ok) {
        std::printf("  FAIL: sema (%zu errors):\n", sr.errors.size());
        for (auto& e : sr.errors) std::printf("    line %u: %s\n", e.line, e.msg.c_str());
        return false;
    }

    // Lower to ThinFunction (IR).
    CodeGenCtx ctx;
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.enable_ir_backend = true;
    ThinFunction thf = lower_function(pr.program.funcs[0], ctx);
    if (thf.blocks.empty()) { std::printf("  FAIL: lower gave empty blocks\n"); return false; }

    // Build the v5 EmModule with the IR blob.
    std::vector<uint8_t> blob;
    std::string serr;
    if (!serialize_thin_function(thf, blob, &serr)) {
        std::printf("  FAIL: serialize: %s\n", serr.c_str());
        return false;
    }

    EmModule mod;
    EmFunctionRecord fn;
    fn.name = "caller";
    fn.slot_index = 0;
    fn.ir_blob = blob;
    fn.signature.ret = make_prim(Prim::I64);
    fn.non_serializable_reason.clear();  // IR-serializable
    mod.functions.push_back(fn);
    mod.entry_slot = 0;
    mod.name_table = {{"caller", 0}};

    const auto path = temp_path("ffi_v5");
    std::string werr;
    if (!write_em_file_v5(mod, path.string().c_str(), &werr)) {
        std::printf("  FAIL: write_em_file_v5: %s\n", werr.c_str());
        remove_quiet(path);
        return false;
    }

    // (a) load WITHOUT PERM_FFI -> must be REJECTED.
    {
        LoadedModule lm;
        std::string lerr;
        EmLoadPolicy no_ffi = ir_policy(0u);  // v5 IR (no raw-x86 needed), no PERM_FFI
        bool ok = load_em_file(path.string().c_str(), lm, &lerr,
                               nullptr, &natives, nullptr, &no_ffi);
        bool rejected = !ok && lm.pages.empty();
        bool clear = lerr.find("PERM_FFI") != std::string::npos;
        check(!ok && rejected && clear,
              "(a) v5 IR .em with PERM_FFI native rejected (module lacks PERM_FFI)");
        if (!ok && !clear)
            std::printf("    err: %s\n", lerr.c_str());
    }

    // (b) load WITH PERM_FFI -> must be ACCEPTED.
    {
        LoadedModule lm;
        std::string lerr;
        EmLoadPolicy with_ffi = ir_policy(PERM_FFI);  // v5 IR + PERM_FFI
        bool ok = load_em_file(path.string().c_str(), lm, &lerr,
                               nullptr, &natives, nullptr, &with_ffi);
        bool accepted = ok && lm.pages.size() == 1;
        check(accepted, "(b) v5 IR .em with PERM_FFI native accepted (module has PERM_FFI)");
        if (!accepted)
            std::printf("    err: %s\n", lerr.c_str());
    }

    remove_quiet(path);
    return true;
}

// ─── FIX 3: raw-x86 (v1-v4) rejection by default ───
//
// Build a v3 .em (via write_em_file), then:
//   (a) load with NO EmLoadPolicy (nullptr = secure default) -> REJECTED
//       ("raw x86 format v3 rejected by default")
//   (b) load with EmLoadPolicy{allow_raw_x86=true} -> ACCEPTED
//   (c) load with EmLoadPolicy{allow_raw_x86=false} -> REJECTED (same as null)
//
// Also test a v5 .em: load with NO policy -> ACCEPTED (v5 is the default-
// accepted format).

static bool test_raw_x86_rejection() {
    std::printf("FIX 3: raw-x86 (v1-v4) rejected by default, v5 accepted\n");

    // Build a minimal v3 module: one function (ret), no natives, no globals.
    EmModule mod;
    EmFunctionRecord fn;
    fn.name = "f";
    fn.slot_index = 0;
    fn.code = {0xC3};  // ret
    fn.signature.ret = make_prim(Prim::I64);
    mod.functions.push_back(fn);
    mod.entry_slot = 0;
    mod.name_table = {{"f", 0}};

    const auto path = temp_path("rawx86");
    std::string werr;
    if (!write_em_file(mod, path.string().c_str(), &werr)) {
        std::printf("  FAIL: write_em_file: %s\n", werr.c_str());
        remove_quiet(path);
        return false;
    }

    std::unordered_map<std::string, NativeSig> empty_natives;

    // (a) no policy (nullptr = secure default) -> REJECTED.
    {
        LoadedModule lm;
        std::string lerr;
        bool ok = load_em_file(path.string().c_str(), lm, &lerr,
                               nullptr, &empty_natives, nullptr, nullptr);
        bool rejected = !ok && lm.pages.empty();
        bool clear = lerr.find("raw x86") != std::string::npos &&
                     lerr.find("rejected by default") != std::string::npos;
        check(!ok && rejected && clear,
              "(a) v3 .em rejected by default (no EmLoadPolicy)");
        if (!ok && !clear)
            std::printf("    err: %s\n", lerr.c_str());
    }

    // (b) allow_raw_x86=true -> ACCEPTED.
    {
        LoadedModule lm;
        std::string lerr;
        EmLoadPolicy allow{0u, true};
        bool ok = load_em_file(path.string().c_str(), lm, &lerr,
                               nullptr, &empty_natives, nullptr, &allow);
        bool accepted = ok && lm.pages.size() == 1;
        check(accepted, "(b) v3 .em accepted with allow_raw_x86=true");
        if (!accepted)
            std::printf("    err: %s\n", lerr.c_str());
    }

    // (c) allow_raw_x86=false (explicit) -> REJECTED.
    {
        LoadedModule lm;
        std::string lerr;
        EmLoadPolicy deny{0u, false};
        bool ok = load_em_file(path.string().c_str(), lm, &lerr,
                               nullptr, &empty_natives, nullptr, &deny);
        bool rejected = !ok && lm.pages.empty();
        check(rejected, "(c) v3 .em rejected with allow_raw_x86=false (explicit)");
    }

    remove_quiet(path);

    // (d) v5 .em with NO policy -> ACCEPTED (v5 is the default-accepted format).
    // Build a minimal v5 IR module: one IR function.
    {
        const std::string src = "fn f() -> i64 { return 1; }\n";
        auto lr = tokenize(src, "<v5_default>");
        if (!lr.ok) { check(false, "(d) lex"); return false; }
        auto pr = parse(std::move(lr.toks));
        if (!pr.ok) { check(false, "(d) parse"); return false; }
        std::unordered_map<std::string, int> slots;
        int si = 0;
        for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = slots[fn.name]; }
        std::unordered_map<std::string, NativeSig> natives;
        auto layouts = build_struct_layouts(pr.program);
        pr.program.string_xor_key = 0xA5;
        auto sr = sema(pr.program, natives, slots, 0, nullptr, &layouts);
        if (!sr.ok) { check(false, "(d) sema"); return false; }

        CodeGenCtx ctx;
        ctx.natives = &natives;
        ctx.script_slots = &slots;
        ctx.structs = &layouts;
        ctx.enable_ir_backend = true;
        ThinFunction thf = lower_function(pr.program.funcs[0], ctx);
        if (thf.blocks.empty()) { check(false, "(d) lower"); return false; }

        std::vector<uint8_t> blob;
        std::string serr;
        if (!serialize_thin_function(thf, blob, &serr)) {
            check(false, "(d) serialize"); return false;
        }

        EmModule v5mod;
        EmFunctionRecord v5fn;
        v5fn.name = "f";
        v5fn.slot_index = 0;
        v5fn.ir_blob = blob;
        v5fn.signature.ret = make_prim(Prim::I64);
        v5mod.functions.push_back(v5fn);
        v5mod.entry_slot = 0;
        v5mod.name_table = {{"f", 0}};

        const auto v5path = temp_path("v5_default");
        std::string vwerr;
        if (!write_em_file_v5(v5mod, v5path.string().c_str(), &vwerr)) {
            check(false, "(d) write_em_file_v5");
            remove_quiet(v5path);
            return false;
        }

        LoadedModule lm;
        std::string lerr;
        // NO EmLoadPolicy (nullptr = secure default) — unsigned v5 is refused.
        bool ok = load_em_file(v5path.string().c_str(), lm, &lerr,
                               nullptr, &natives, nullptr, nullptr);
        check(!ok && lm.pages.empty() && lerr.find("allow_unsigned_ir") != std::string::npos,
              "(d) unsigned v5 .em rejected by default (no EmLoadPolicy)");
        ok = load_em_file(v5path.string().c_str(), lm, &lerr,
                          nullptr, &natives, nullptr, &IR_POLICY);
        bool accepted = ok && lm.pages.size() == 1 && lm.format_version == EM_VERSION_V5;
        check(accepted, "(e) unsigned v5 .em accepted with allow_unsigned_ir=true");
        if (!accepted)
            std::printf("    err: %s\n", lerr.c_str());
        remove_quiet(v5path);
    }

    return true;
}

// ─── 2026-11 loader audit: V6 slot OOB, IR native signature, CallScript
// target population, trailing IR bytes, binding-count precheck, CallIndirect
// allowlist ───

// R6: the loader binds each IR function's recorded signature to its IR, so
// fixtures must record the DECLARED signature. compile_blobs / compile_blobs_ex
// remember it per function name (the last compile wins).
static std::unordered_map<std::string, EmSignature> g_decl_sigs;

static void remember_decl_sig(const FuncDecl& fn) {
    EmSignature sig;
    sig.ret = fn.ret ? *fn.ret : Type{};
    for (const auto& p : fn.params) sig.params.push_back(p.ty ? *p.ty : Type{});
    g_decl_sigs[fn.name] = std::move(sig);
}

// Compile `src` and serialize every function to a v5/v6 IR blob (keyed by
// name). `mutate` (optional) edits each lowered ThinFunction before it is
// serialized (used to hand-craft malformed IR from a real lowering).
static bool compile_blobs(const std::string& src,
                          std::unordered_map<std::string, NativeSig>& natives,
                          std::unordered_map<std::string, std::vector<uint8_t>>& blobs,
                          std::unordered_map<std::string, int>& slots,
                          const std::function<void(ThinFunction&)>& mutate = nullptr) {
    auto lr = tokenize(src, "<audit>");
    if (!lr.ok) { std::printf("    lex failed\n"); return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("    parse failed: %s\n", pr.error.c_str()); return false; }
    slots.clear();
    int si = 0;
    for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = slots[fn.name]; }
    auto layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0xA5;
    auto sr = sema(pr.program, natives, slots, PERM_FFI, nullptr, &layouts);
    if (!sr.ok) {
        for (auto& e : sr.errors) std::printf("    sema line %u: %s\n", e.line, e.msg.c_str());
        return false;
    }
    CodeGenCtx ctx;
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.enable_ir_backend = true;
    for (auto& fn : pr.program.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) { std::printf("    lower failed for %s\n", fn.name.c_str()); return false; }
        remember_decl_sig(fn);
        if (mutate) mutate(thf);
        std::vector<uint8_t> blob;
        std::string serr;
        if (!serialize_thin_function(thf, blob, &serr)) {
            std::printf("    serialize failed: %s\n", serr.c_str());
            return false;
        }
        blobs[fn.name] = std::move(blob);
    }
    return true;
}

static EmFunctionRecord ir_record(const std::string& name, uint32_t slot,
                                  const std::vector<uint8_t>& blob) {
    EmFunctionRecord fn;
    fn.name = name;
    fn.slot_index = slot;
    fn.ir_blob = blob;
    auto it = g_decl_sigs.find(name);
    if (it != g_decl_sigs.end()) fn.signature = it->second;
    else fn.signature.ret = make_prim(Prim::I64);
    return fn;
}

static bool load_v5_bytes(const EmModule& mod,
                          const std::unordered_map<std::string, NativeSig>* natives,
                          LoadedModule& lm, std::string& lerr) {
    std::vector<uint8_t> buf;
    std::string werr;
    if (!write_em_bytes_v5(mod, buf, &werr)) { lerr = "write: " + werr; return false; }
    EmLoadPolicy pol = ir_policy(PERM_FFI);
    return load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, natives, nullptr, &pol);
}

// Finding 1 (HIGH): a V6 function's slot_index was only bounded by MAX_SLOTS
// while signatures_by_slot/dispatch are sized by physical_slot_count, so a
// one-slot V6 module with slot_index=5000 wrote signatures_by_slot[5000]
// past a 1-element vector (heap OOB write). Must be rejected before staging.
static bool test_v6_function_slot_oob() {
    std::printf("Finding 1: V6 function slot_index beyond logical/physical slot count\n");
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    if (!compile_blobs("fn f() -> i64 { return 1; }\n", natives, blobs, slots)) {
        check(false, "compile V6 fixture"); return false;
    }
    auto make_mod = [&](uint32_t fn_slot) {
        EmModule mod;
        mod.has_v6 = true;
        auto m = std::make_shared<EmV6Metadata>();
        m->strategy_id = "implicit-keyed-v1";
        m->strategy_version = 1;
        m->dispatch_mode = EM_V6_DISPATCH_IDENTITY;
        m->logical_slot_count = 1;
        m->physical_slot_count = 1;
        EmV6DomainDescriptor d;
        d.strategy_version = 1; d.physical_base = 0; d.physical_count = 1;
        d.logical_count = 1; d.padding_count = 0; d.padding_ordinal = 0;
        d.logical_slots = {0};
        m->domains.push_back(d);
        EmV6LogicalRoute r; r.logical_slot = 0; r.domain_index = 0; r.ordinal = 0;
        m->logical_routes.push_back(r);
        EmV6PhysicalEntry pe; pe.physical_slot = 0; pe.name = "f"; pe.is_padding = false;
        pe.logical_slot = 0; pe.domain_index = 0; pe.ordinal = 0;
        m->physical_entries.push_back(pe);
        m->capabilities.push_back({EM_V6_CAP_BLOB_V2_RE_EMIT, 1u});
        m->capabilities.push_back({EM_V6_CAP_DISPATCH_STRATEGY, 1u});
        m->capabilities.push_back({EM_V6_CAP_DISPATCH_MODE, uint32_t(EM_V6_DISPATCH_IDENTITY)});
        m->capabilities.push_back({EM_V6_CAP_ABI_DOMAIN_SET, 1u});
        mod.v6 = m;
        mod.functions.push_back(ir_record("f", fn_slot, blobs["f"]));
        mod.entry_slot = fn_slot;
        mod.name_table = {{"f", fn_slot}};
        return mod;
    };
    EmV6HostCaps caps;
    caps.blob_v2_re_emit = true;
    caps.registered_strategies.push_back({"implicit-keyed-v1", 1u});
    caps.allow_identity_mode = true;
    caps.supports_all_abi_domains = true;

    // Control: slot 0 loads.
    {
        std::vector<uint8_t> buf; std::string werr, lerr;
        bool wrote = write_em_bytes_v6(make_mod(0), buf, &werr);
        LoadedModule lm;
        bool ok = wrote && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr,
                                         &natives, nullptr, &IR_POLICY, &caps);
        check(ok && lm.pages.size() == 1, "(control) V6 identity module with slot 0 loads");
        if (!ok) std::printf("    err: %s %s\n", werr.c_str(), lerr.c_str());
    }
    // Attack: slot 5000 in a 1-slot module -> rejected, nothing published.
    {
        std::vector<uint8_t> buf; std::string werr, lerr;
        bool wrote = write_em_bytes_v6(make_mod(5000), buf, &werr);
        LoadedModule lm;
        bool ok = wrote && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr,
                                         &natives, nullptr, &IR_POLICY, &caps);
        check(wrote && !ok && lm.pages.empty() && lm.signatures_by_slot.empty() &&
              lerr.find("logical slot range") != std::string::npos,
              "V6 function slot_index=5000 in a 1-slot module rejected (no OOB write)");
        if (ok || lerr.find("logical slot range") == std::string::npos)
            std::printf("    err: %s %s\n", werr.c_str(), lerr.c_str());
    }
    return true;
}

// Finding 2 (HIGH): the IR CallNative's ret_type/arg_types (which drive
// argument marshaling and the native binding) were never compared with the
// HOST NativeSig. A module compiled against nat(i64)->i64 must not load
// against a host whose nat has a different arity/type, and a null arg type
// (has_type=0) must be rejected instead of being dereferenced by the emitter.
static bool test_ir_native_signature() {
    std::printf("Finding 2: v5 IR CallNative signature checked against host NativeSig\n");
    const std::string src = "fn caller() -> i64 { return nat(7); }\n";
    auto make_natives = [](std::vector<Type> params) {
        std::unordered_map<std::string, NativeSig> n;
        NativeSig sig;
        sig.name = "nat";
        sig.fn_ptr = reinterpret_cast<void*>(uintptr_t(0xDEAD));
        sig.ret = make_prim(Prim::I64);
        sig.params = std::move(params);
        n["nat"] = sig;
        return n;
    };
    auto compile_natives = make_natives({make_prim(Prim::I64)});
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    if (!compile_blobs(src, compile_natives, blobs, slots)) { check(false, "compile native fixture"); return false; }
    EmModule mod;
    mod.functions.push_back(ir_record("caller", 0, blobs["caller"]));
    mod.entry_slot = 0;
    mod.name_table = {{"caller", 0}};

    {
        auto host = make_natives({make_prim(Prim::I64)});
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_bytes(mod, &host, lm, lerr);
        check(ok && lm.pages.size() == 1, "(control) matching host NativeSig accepted");
        if (!ok) std::printf("    err: %s\n", lerr.c_str());
    }
    {
        auto host = make_natives({make_prim(Prim::F64)});
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_bytes(mod, &host, lm, lerr);
        check(!ok && lm.pages.empty() && lerr.find("signature mismatch") != std::string::npos,
              "host param type differs (f64 vs i64) -> rejected");
        if (ok || lerr.find("signature mismatch") == std::string::npos) std::printf("    err: %s\n", lerr.c_str());
    }
    {
        auto host = make_natives({make_prim(Prim::I64), make_prim(Prim::I64)});
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_bytes(mod, &host, lm, lerr);
        check(!ok && lm.pages.empty() && lerr.find("signature mismatch") != std::string::npos,
              "host arity differs (2 vs 1) -> rejected");
    }
    {
        auto host = make_natives({make_prim(Prim::I64)});
        host["nat"].ret = make_prim(Prim::F64);
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_bytes(mod, &host, lm, lerr);
        check(!ok && lm.pages.empty() && lerr.find("signature mismatch") != std::string::npos,
              "host return type differs (f64 vs i64) -> rejected");
    }
    // Null arg_types entry (serialized as has_type=0).
    {
        std::unordered_map<std::string, std::vector<uint8_t>> nblobs;
        auto cn = make_natives({make_prim(Prim::I64)});
        bool compiled = compile_blobs(src, cn, nblobs, slots, [](ThinFunction& thf) {
            for (auto& b : thf.blocks)
                for (auto& in : b.instrs)
                    if (in.op == ThinOp::CallNative && !in.arg_types.empty()) in.arg_types[0] = nullptr;
        });
        EmModule nmod;
        nmod.functions.push_back(ir_record("caller", 0, nblobs["caller"]));
        nmod.entry_slot = 0;
        nmod.name_table = {{"caller", 0}};
        auto host = make_natives({make_prim(Prim::I64)});
        LoadedModule lm; std::string lerr;
        bool ok = compiled && load_v5_bytes(nmod, &host, lm, lerr);
        check(compiled && !ok && lm.pages.empty() && lerr.find("signature mismatch") != std::string::npos,
              "CallNative with a null arg type -> rejected (no null deref in emit)");
    }
    return true;
}

// Finding 5 (LOW): CallScript to a slot inside the dispatch table that holds
// no function (nullptr) must be rejected; trailing bytes after an IR blob
// must be rejected; a native binding count that cannot fit in the file must
// be rejected before allocation.
static bool test_low_findings() {
    std::printf("Finding 5: CallScript to empty slot, trailing IR bytes, binding-count precheck\n");
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    const std::string src =
        "fn caller() -> i64 { return callee(); }\n"
        "fn callee() -> i64 { return 2; }\n"
        "fn other() -> i64 { return 3; }\n";
    if (!compile_blobs(src, natives, blobs, slots)) { check(false, "compile CallScript fixture"); return false; }
    // Control: all three functions shipped.
    {
        EmModule mod;
        mod.functions.push_back(ir_record("caller", uint32_t(slots["caller"]), blobs["caller"]));
        mod.functions.push_back(ir_record("callee", uint32_t(slots["callee"]), blobs["callee"]));
        mod.functions.push_back(ir_record("other", uint32_t(slots["other"]), blobs["other"]));
        mod.entry_slot = uint32_t(slots["caller"]);
        mod.name_table = {{"caller", uint32_t(slots["caller"])}};
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_bytes(mod, &natives, lm, lerr);
        check(ok && lm.pages.size() == 3, "(control) CallScript to a populated slot loads");
        if (!ok) std::printf("    err: %s\n", lerr.c_str());
        // The loaded module owns a registered-fn allowlist covering every slot.
        bool bits = ok && lm.fn_allowlist.size() == 1 && lm.fn_allowlist[0] == 0x07;
        check(bits, "loaded module carries a CallIndirect allowlist (slots 0..2 set)");
    }
    // callee (slot 1) omitted but slot 2 present -> dispatch[1] stays null.
    {
        EmModule mod;
        mod.functions.push_back(ir_record("caller", uint32_t(slots["caller"]), blobs["caller"]));
        mod.functions.push_back(ir_record("other", uint32_t(slots["other"]), blobs["other"]));
        mod.entry_slot = uint32_t(slots["caller"]);
        mod.name_table = {{"caller", uint32_t(slots["caller"])}};
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_bytes(mod, &natives, lm, lerr);
        check(!ok && lm.pages.empty() && lerr.find("holds no function") != std::string::npos,
              "CallScript to an unpopulated (nullptr) dispatch slot -> rejected");
        if (ok || lerr.find("holds no function") == std::string::npos) std::printf("    err: %s\n", lerr.c_str());
    }
    // Trailing bytes after a valid IR blob.
    {
        auto padded = blobs["other"];
        padded.push_back(0xAB);
        EmModule mod;
        mod.functions.push_back(ir_record("other", 0, padded));
        mod.entry_slot = 0;
        mod.name_table = {{"other", 0}};
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_bytes(mod, &natives, lm, lerr);
        check(!ok && lm.pages.empty() && lerr.find("trailing bytes") != std::string::npos,
              "IR blob with trailing bytes -> rejected");
        if (ok || lerr.find("trailing bytes") == std::string::npos) std::printf("    err: %s\n", lerr.c_str());
    }
    // native binding_count that the remaining file bytes cannot back.
    {
        EmModule mod;
        EmFunctionRecord fn;
        fn.name = "caller";
        fn.slot_index = 0;
        fn.code = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xC3};
        fn.signature.ret = make_prim(Prim::I64);
        EmNativeBinding bind;
        bind.offset = 2;
        bind.name = "n";
        bind.signature.ret = make_prim(Prim::I64);
        fn.native_bindings.push_back(bind);
        mod.functions.push_back(fn);
        mod.entry_slot = 0;
        mod.name_table = {{"caller", 0}};
        std::vector<uint8_t> buf; std::string werr;
        bool wrote = write_em_bytes(mod, buf, &werr);
        // v3 record: header(40) + name_len(2) + "caller"(6) + slot(4) +
        // code_size(4) + rodata_size(4) + code(11) + reloc_count(4) +
        // ret type(8) + param_count(4) -> binding_count at offset 87.
        const size_t off = 87;
        bool located = wrote && buf.size() > off + 8 &&
                       buf[off] == 1 && buf[off + 1] == 0 && buf[off + 2] == 0 && buf[off + 3] == 0 &&
                       buf[off + 4] == 2;  // first binding's offset field
        if (located) {
            const uint32_t huge = 200000u;  // < MAX_RELOCS_PER_FN, far beyond the file
            for (int i = 0; i < 4; ++i) buf[off + i] = uint8_t(huge >> (8 * i));
        }
        std::unordered_map<std::string, NativeSig> host;
        NativeSig ns; ns.name = "n"; ns.fn_ptr = reinterpret_cast<void*>(uintptr_t(0xDEAD));
        ns.ret = make_prim(Prim::I64);
        host["n"] = ns;
        LoadedModule lm; std::string lerr;
        EmLoadPolicy raw{0u, true};
        bool ok = located && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, &host, nullptr, &raw);
        check(located && !ok && lerr.find("native binding records cannot fit") != std::string::npos,
              "native binding_count beyond the file -> rejected before allocation");
        if (!located) std::printf("    could not locate binding_count in the v3 bytes\n");
        else if (ok || lerr.find("cannot fit") == std::string::npos) std::printf("    err: %s\n", lerr.c_str());
    }
    return true;
}

// ═══════════════════════════════════════════════════════════════════════════
// 2026-11 security fix round (group `loader`): F119 / F174 (K2 loader side),
// F67, F82, F124, F138, F141, F142, F164, F188.
// ═══════════════════════════════════════════════════════════════════════════

// Executing re-emitted code from a test needs the JIT's calling convention to
// match the host's: the x86 IR emitter is Win64-only, so only Windows-x64 and
// AArch64 hosts run loaded code here (other hosts still run every structural
// load/reject check).
#if defined(_WIN32) || defined(__aarch64__) || defined(_M_ARM64) || \
    (defined(__linux__) && defined(__x86_64__))
#define REDTEAM_CAN_EXEC 1
#else
#define REDTEAM_CAN_EXEC 0
#endif

static int64_t rt_call0(void* e) { using F = int64_t(*)(); return reinterpret_cast<F>(e)(); }
static int64_t rt_call1(void* e, int64_t a) { using F = int64_t(*)(int64_t); return reinterpret_cast<F>(e)(a); }

// R1: lower with the context register (try/catch/throw lower to IR only then).
static bool g_lower_context_reg = false;

// compile_blobs + typed globals wiring (`global_offsets` = name -> byte offset
// in the module's globals block) + optional sandbox guards in the lowering.
static bool compile_blobs_ex(const std::string& src,
                             std::unordered_map<std::string, NativeSig>& natives,
                             std::unordered_map<std::string, std::vector<uint8_t>>& blobs,
                             std::unordered_map<std::string, int>& slots,
                             const std::vector<std::pair<std::string, uint32_t>>& global_offsets,
                             bool guards,
                             const std::function<void(ThinFunction&)>& mutate = nullptr) {
    auto lr = tokenize(src, "<audit-ex>");
    if (!lr.ok) { std::printf("    lex failed\n"); return false; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { std::printf("    parse failed: %s\n", pr.error.c_str()); return false; }
    slots.clear();
    int si = 0;
    for (auto& fn : pr.program.funcs) { slots[fn.name] = si++; fn.slot = slots[fn.name]; }
    auto layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0xA5;
    auto sr = sema(pr.program, natives, slots, PERM_FFI, nullptr, &layouts);
    if (!sr.ok) {
        for (auto& e : sr.errors) std::printf("    sema line %u: %s\n", e.line, e.msg.c_str());
        return false;
    }
    std::unordered_map<std::string, uint32_t> gidx, goff;
    std::unordered_map<std::string, const Type*> gty;
    uint32_t gi = 0;
    for (auto& g : pr.program.globals) { gidx[g.name] = gi++; gty[g.name] = g.ty.get(); }
    for (const auto& kv : global_offsets) goff[kv.first] = kv.second;
    CodeGenCtx ctx;
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &layouts;
    ctx.enable_ir_backend = true;
    ctx.globals_index = &gidx;
    ctx.globals_offsets = &goff;
    ctx.globals_types = &gty;
    if (guards) ctx.safe_defaults();
    if (g_lower_context_reg) ctx.use_context_reg = true;  // try/catch lowers only with it
    for (auto& fn : pr.program.funcs) {
        ThinFunction thf = lower_function(fn, ctx);
        if (thf.blocks.empty()) { std::printf("    lower failed for %s\n", fn.name.c_str()); return false; }
        remember_decl_sig(fn);
        if (mutate) mutate(thf);
        std::vector<uint8_t> blob;
        std::string serr;
        if (!serialize_thin_function(thf, blob, &serr)) {
            std::printf("    serialize failed: %s\n", serr.c_str());
            return false;
        }
        blobs[fn.name] = std::move(blob);
    }
    return true;
}

static bool load_v5_with_globals(const EmModule& mod, LoadedModule& lm, std::string& lerr,
                                 const EmLoadPolicy* pol_in = nullptr) {
    std::vector<uint8_t> buf;
    std::string werr;
    if (!write_em_bytes_v5(mod, buf, &werr)) { lerr = "write: " + werr; return false; }
    std::unordered_map<std::string, NativeSig> natives;
    EmLoadPolicy pol = ir_policy(PERM_FFI);
    return load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, &natives, nullptr,
                         pol_in ? pol_in : &pol);
}

static bool load_em_bytes_ok(const EmModule& mod, LoadedModule& lm, std::string& lerr,
                             const EmLoadPolicy& pol) {
    return load_v5_with_globals(mod, lm, lerr, &pol);
}

static void put_u64(std::vector<uint8_t>& b, size_t off, uint64_t v) {
    for (int i = 0; i < 8; ++i) b[off + size_t(i)] = uint8_t(v >> (8 * i));
}

// F119 (+ K2 loader side): LoadGlobal / StoreGlobal / CopyBytes / IndexAddr /
// MakeSlice GlobalsBase displacements were never range-checked against the
// module's global_size, so honest IR with only meta.addend patched read/wrote
// host memory at globals_base +/- 2 GiB.
static bool test_f119_global_offsets() {
    std::printf("F119: GlobalsBase displacements range-checked against global_size\n");
    const std::string src =
        "global g: i64 = 5;\n"
        "fn main() -> i64 { g = g + 2; return g; }\n";
    const std::vector<std::pair<std::string, uint32_t>> goffs = {{"g", 0}};
    auto build = [&](const std::function<void(ThinFunction&)>& mut, std::vector<uint8_t> image,
                     EmModule& mod) -> bool {
        std::unordered_map<std::string, NativeSig> natives;
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        if (!compile_blobs_ex(src, natives, blobs, slots, goffs, false, mut)) return false;
        mod.functions.push_back(ir_record("main", 0, blobs["main"]));
        mod.entry_slot = 0;
        mod.name_table = {{"main", 0}};
        mod.globals = std::move(image);
        return true;
    };
    std::vector<uint8_t> img(8, 0);
    put_u64(img, 0, 5);
    // Control: in-range offsets load and run.
    {
        EmModule mod;
        bool built = build(nullptr, img, mod);
        LoadedModule lm; std::string lerr;
        bool ok = built && load_v5_with_globals(mod, lm, lerr);
        check(ok && lm.pages.size() == 1, "(control) v5 module with an 8-byte global loads");
        if (!ok) std::printf("    err: %s\n", lerr.c_str());
#if REDTEAM_CAN_EXEC
        if (ok) {
            int64_t r = rt_call0(lm.entry_by_name("main"));
            check(r == 7, "(control) main() == 7 (g = 5 + 2)");
        }
#endif
    }
    auto patch_op = [](ThinOp op, uint32_t addend) {
        return [op, addend](ThinFunction& thf) {
            for (auto& b : thf.blocks)
                for (auto& in : b.instrs)
                    if (in.op == op && in.meta.base_kind == AbsFixup::GlobalsBase) in.meta.addend = addend;
        };
    };
    struct Case { ThinOp op; uint32_t addend; const char* what; };
    const Case cases[] = {
        {ThinOp::StoreGlobal, 0x10u, "StoreGlobal addend 0x10 past an 8-byte block -> rejected"},
        {ThinOp::StoreGlobal, 0x7FFFFFF0u, "StoreGlobal addend 0x7ffffff0 -> rejected"},
        {ThinOp::StoreGlobal, 0xFFFFFFF0u, "StoreGlobal addend 0xfffffff0 (int32 -16, below the block) -> rejected"},
        {ThinOp::LoadGlobal, 8u, "LoadGlobal addend == global_size -> rejected"},
        {ThinOp::LoadGlobal, 4u, "LoadGlobal addend 4 (8-byte read straddles the end) -> rejected"},
        {ThinOp::LoadGlobal, 0x80000000u, "LoadGlobal addend 0x80000000 -> rejected"},
    };
    for (const auto& c : cases) {
        EmModule mod;
        bool built = build(patch_op(c.op, c.addend), img, mod);
        LoadedModule lm; std::string lerr;
        bool ok = built && load_v5_with_globals(mod, lm, lerr);
        bool good = built && !ok && lm.pages.empty() && lerr.find("globals") != std::string::npos;
        check(good, c.what);
        if (!good) std::printf("    built=%d ok=%d err: %s\n", int(built), int(ok), lerr.c_str());
    }
    // A GlobalsBase op in a module with NO globals block (global_size == 0).
    {
        EmModule mod;
        bool built = build(nullptr, {}, mod);
        LoadedModule lm; std::string lerr;
        bool ok = built && load_v5_with_globals(mod, lm, lerr);
        bool good = built && !ok && lm.pages.empty() && lerr.find("globals") != std::string::npos;
        check(good, "GlobalsBase access in a module with global_size == 0 -> rejected");
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
    }
    return true;
}

// F174 (K2 loader side): a top-level slice global's {rel_ptr, len} header is
// file data. Honest bounds-checked `s[k]` IR plus a tampered header turned
// into arbitrary host read/write. The loader must validate every slice header
// the IR addresses (or reject the module).
static bool test_f174_slice_header() {
    std::printf("F174: globals-block slice headers validated against the block\n");
    const std::string src =
        "global s: i64[] = [10, 20, 30];\n"
        "fn rd(k: i64) -> i64 { return s[k]; }\n";
    // Layout: s header at 0 (16 bytes), backing region at 16 (3 x i64).
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    if (!compile_blobs_ex(src, natives, blobs, slots, {{"s", 0}}, false)) {
        check(false, "compile global-slice fixture"); return false;
    }
    auto image = [](uint64_t rel, uint64_t len) {
        std::vector<uint8_t> img(40, 0);
        put_u64(img, 0, rel); put_u64(img, 8, len);
        put_u64(img, 16, 10); put_u64(img, 24, 20); put_u64(img, 32, 30);
        return img;
    };
    auto make = [&](std::vector<uint8_t> img) {
        EmModule mod;
        mod.functions.push_back(ir_record("rd", 0, blobs["rd"]));
        mod.entry_slot = 0;
        mod.name_table = {{"rd", 0}};
        mod.globals = std::move(img);
        return mod;
    };
    {
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_with_globals(make(image(16, 3)), lm, lerr);
        check(ok && lm.pages.size() == 1, "(control) honest {rel=16,len=3} slice header loads");
        if (!ok) std::printf("    err: %s\n", lerr.c_str());
#if REDTEAM_CAN_EXEC
        if (ok) {
            void* rd = lm.entry_by_name("rd");
            check(rt_call1(rd, 1) == 20 && rt_call1(rd, 2) == 30, "(control) rd(1)==20, rd(2)==30");
        }
#endif
    }
    {
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_with_globals(make(image(0, 0)), lm, lerr);
        check(ok && lm.pages.size() == 1, "(control) empty {0,0} slice header loads");
        if (!ok) std::printf("    err: %s\n", lerr.c_str());
    }
    struct Case { uint64_t rel, len; const char* what; };
    const Case cases[] = {
        {uint64_t(0) - (uint64_t(1) << 44), uint64_t(1) << 62,
         "tampered {rel=-(1<<44), len=2^62} (arbitrary R/W through s[k]) -> rejected"},
        {16, 4, "tampered len one element past the block -> rejected"},
        {48, 0, "tampered rel past the end of the block -> rejected"},
        {8, uint64_t(1) << 61, "tampered len whose byte size overflows -> rejected"},
    };
    for (const auto& c : cases) {
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_with_globals(make(image(c.rel, c.len)), lm, lerr);
        bool good = !ok && lm.pages.empty() && lerr.find("slice") != std::string::npos;
        check(good, c.what);
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
    }
    return true;
}

// V6 metadata helpers (hand-built, key-free) for F67 / F164.
static std::shared_ptr<EmV6Metadata> v6_identity_meta(const std::vector<std::pair<uint32_t, uint32_t>>& logical_to_physical,
                                                      const std::vector<std::string>& names) {
    auto m = std::make_shared<EmV6Metadata>();
    const uint32_t n = uint32_t(logical_to_physical.size());
    m->strategy_id = "implicit-keyed-v1";
    m->strategy_version = 1;
    m->dispatch_mode = EM_V6_DISPATCH_IDENTITY;
    m->logical_slot_count = n;
    m->physical_slot_count = n;
    EmV6DomainDescriptor d;
    d.strategy_version = 1; d.physical_base = 0; d.physical_count = n;
    d.logical_count = n; d.padding_count = 0; d.padding_ordinal = 0;
    for (uint32_t i = 0; i < n; ++i) d.logical_slots.push_back(i);
    m->domains.push_back(d);
    for (uint32_t i = 0; i < n; ++i) {
        EmV6LogicalRoute r; r.logical_slot = i; r.domain_index = 0; r.ordinal = i;
        m->logical_routes.push_back(r);
    }
    for (uint32_t i = 0; i < n; ++i) {
        EmV6PhysicalEntry pe;
        pe.logical_slot = logical_to_physical[i].first;
        pe.physical_slot = logical_to_physical[i].second;
        pe.name = names[i];
        pe.is_padding = false;
        pe.domain_index = 0;
        pe.ordinal = pe.logical_slot;
        m->physical_entries.push_back(pe);
    }
    m->capabilities.push_back({EM_V6_CAP_BLOB_V2_RE_EMIT, 1u});
    m->capabilities.push_back({EM_V6_CAP_DISPATCH_STRATEGY, 1u});
    m->capabilities.push_back({EM_V6_CAP_DISPATCH_MODE, uint32_t(EM_V6_DISPATCH_IDENTITY)});
    m->capabilities.push_back({EM_V6_CAP_ABI_DOMAIN_SET, 1u});
    return m;
}

static EmV6HostCaps v6_caps(bool keyed) {
    EmV6HostCaps caps;
    caps.blob_v2_re_emit = true;
    caps.registered_strategies.push_back({"implicit-keyed-v1", 1u});
    caps.allow_identity_mode = true;
    caps.supports_all_abi_domains = true;
    if (keyed) { caps.keyed_dispatch_runtime = true; caps.allow_keyed_mode = true; }
    return caps;
}

// F67: a keyed V6 module's IR keeps LOGICAL CallScript/CallIndirect slots but
// was re-emitted against the PHYSICAL (permuted) dispatch table, so an honest
// `main -> inc` call reached main itself / another function / the padding
// stub. Identity V6 never checked physical_slot == logical_slot either.
static bool test_f67_v6_dispatch() {
    std::printf("F67: V6 re-emit logical vs physical dispatch slots\n");
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    const std::string src =
        "fn inc(x: i64) -> i64 { return x + 1; }\n"
        "fn main(x: i64) -> i64 { return inc(x); }\n";
    if (!compile_blobs(src, natives, blobs, slots)) { check(false, "compile V6 call fixture"); return false; }
    const uint32_t s_inc = uint32_t(slots["inc"]), s_main = uint32_t(slots["main"]);
    // ── identity V6 whose physical placement is NOT the identity ──
    {
        EmModule mod;
        mod.has_v6 = true;
        std::vector<std::pair<uint32_t, uint32_t>> l2p(2);
        l2p[s_inc] = {s_inc, s_main};   // inc published at main's slot
        l2p[s_main] = {s_main, s_inc};
        std::vector<std::string> names(2);
        names[s_inc] = "inc"; names[s_main] = "main";
        mod.v6 = v6_identity_meta(l2p, names);
        mod.functions.push_back(ir_record("inc", s_inc, blobs["inc"]));
        mod.functions.push_back(ir_record("main", s_main, blobs["main"]));
        mod.entry_slot = s_main;
        mod.name_table = {{"inc", s_inc}, {"main", s_main}};
        std::vector<uint8_t> buf; std::string werr, lerr;
        bool wrote = write_em_bytes_v6(mod, buf, &werr);
        EmV6HostCaps caps = v6_caps(false);
        LoadedModule lm;
        bool ok = wrote && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, &natives,
                                         nullptr, &IR_POLICY, &caps);
        bool good = wrote && !ok && lm.pages.empty() && lerr.find("identity") != std::string::npos;
        check(good, "identity V6 with physical_slot != logical_slot -> rejected");
        if (!good) {
            std::printf("    wrote=%d ok=%d err: %s %s\n", int(wrote), int(ok), werr.c_str(), lerr.c_str());
            if (ok && lm.dispatch.size() == 2)
                std::printf("    (unfixed: CallScript slot %u reaches %s)\n", s_inc,
                            lm.dispatch[s_inc] == lm.pages[1] ? "main itself" : "inc");
        }
    }
    // ── keyed V6: inc at physical 2, padding at 1, main at physical 0 ──
    {
        auto m = std::make_shared<EmV6Metadata>();
        m->strategy_id = "implicit-keyed-v1";
        m->strategy_version = 1;
        m->dispatch_mode = EM_V6_DISPATCH_KEYED;
        m->logical_slot_count = 2;
        m->physical_slot_count = 3;
        EmV6DomainDescriptor d;
        d.strategy_version = 1; d.physical_base = 0; d.physical_count = 3;
        d.logical_count = 2; d.padding_count = 1; d.padding_ordinal = 2;
        d.domain_salt = 0x1234;
        d.logical_slots = {0, 1};
        m->domains.push_back(d);
        for (uint32_t i = 0; i < 2; ++i) {
            EmV6LogicalRoute r; r.logical_slot = i; r.domain_index = 0; r.ordinal = i;
            m->logical_routes.push_back(r);
        }
        const uint32_t phys_of[2] = {2u, 0u};  // logical 0 -> 2, logical 1 -> 0
        for (uint32_t p = 0; p < 3; ++p) {
            EmV6PhysicalEntry pe;
            pe.physical_slot = p;
            pe.domain_index = 0;
            if (p == 1) {
                pe.is_padding = true; pe.logical_slot = 0xFFFFFFFFu; pe.ordinal = 2; pe.name = "";
            } else {
                const uint32_t l = (phys_of[0] == p) ? 0u : 1u;
                pe.is_padding = false; pe.logical_slot = l; pe.ordinal = l;
                pe.name = (l == s_inc) ? "inc" : "main";
            }
            m->physical_entries.push_back(pe);
        }
        EmV6PaddingDescriptor pd; pd.domain_index = 0; pd.ordinal = 2; pd.physical_slot = 1;
        m->padding_descriptors.push_back(pd);
        m->capabilities.push_back({EM_V6_CAP_KEYED_DISPATCH_RUNTIME, 1u});
        m->capabilities.push_back({EM_V6_CAP_BLOB_V2_RE_EMIT, 1u});
        m->capabilities.push_back({EM_V6_CAP_DISPATCH_STRATEGY, 1u});
        m->capabilities.push_back({EM_V6_CAP_DISPATCH_MODE, uint32_t(EM_V6_DISPATCH_KEYED)});
        m->capabilities.push_back({EM_V6_CAP_ABI_DOMAIN_SET, 1u});
        EmModule mod;
        mod.has_v6 = true;
        mod.v6 = m;
        mod.functions.push_back(ir_record("inc", s_inc, blobs["inc"]));
        mod.functions.push_back(ir_record("main", s_main, blobs["main"]));
        mod.entry_slot = s_main;
        mod.name_table = {{"inc", s_inc}, {"main", s_main}};
        std::vector<uint8_t> buf; std::string werr, lerr;
        bool wrote = write_em_bytes_v6(mod, buf, &werr);
        EmV6HostCaps caps = v6_caps(true);
        LoadedModule lm;
        bool ok = wrote && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, &natives,
                                         nullptr, &IR_POLICY, &caps);
        if (!wrote) std::printf("    write err: %s\n", werr.c_str());
#if !((defined(_WIN32) || defined(__linux__)) && (defined(__x86_64__) || defined(_M_X64)) && !defined(EMBER_NO_JIT) && !defined(EMBER_WASM_INTERP))
        // Keyed same-module call lowering exists only on Win64/Linux x86-64 JIT:
        // every other target (AArch64, macOS x86-64, no-JIT, WASM) fails closed.
        bool good = wrote && !ok && lm.pages.empty() && lerr.find("keyed") != std::string::npos;
        check(good, "keyed V6 with intra-module calls -> rejected off Win64/Linux x86-64 (no keyed call lowering)");
        if (!good) {
            std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
            if (ok && lm.dispatch.size() == 3 && lm.pages.size() == 2)
                std::printf("    (unfixed: main's CallScript(logical %u) reaches dispatch[%u] = %s)\n",
                            s_inc, s_inc, lm.dispatch[s_inc] == lm.pages[1] ? "main itself" : "another entry");
        }
#else
        // x86-64: the re-emit resolves logical slots through the module's keyed
        // record (ember_resolve_keyed_dispatch with the r15 route word); the
        // record's address must be baked into main's code (no raw
        // dispatch[logical] indexing).
        bool good = wrote && ok && lm.v6_keyed && lm.v6_record != nullptr && lm.pages.size() == 2;
        if (good) {
            const uintptr_t rec = reinterpret_cast<uintptr_t>(lm.v6_record.get());
            uint8_t pat[8];
            for (int i = 0; i < 8; ++i) pat[i] = uint8_t(rec >> (8 * i));
            const uint8_t* code = static_cast<const uint8_t*>(lm.pages[1]);
            bool found = false;
            for (size_t i = 0; i + 8 <= 4096 && !found; ++i) found = std::memcmp(code + i, pat, 8) == 0;
            good = found;
        }
        check(good, "keyed V6 re-emit resolves intra-module calls through the keyed record (Win64/Linux x86-64)");
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
#endif
    }
    return true;
}

// R10 (F29/F69/F182 b): a keyed domain must carry exactly padding_count
// padding entries. A padding entry in a domain declaring none stood in for a
// logical slot the plan says is real (the loader published the padding stub
// there and only noticed — if at all — after allocating executable pages).
static bool test_r10_v6_padding_counts() {
    std::printf("R10: V6 padding entries per domain == padding_count\n");
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    if (!compile_blobs("fn leaf(x: i64) -> i64 { return x + 1; }\n", natives, blobs, slots)) {
        check(false, "compile R10 fixture"); return false;
    }
    auto build = [&](uint32_t padding_count, bool add_descriptor) {
        auto m = std::make_shared<EmV6Metadata>();
        m->strategy_id = "implicit-keyed-v1";
        m->strategy_version = 1;
        m->dispatch_mode = EM_V6_DISPATCH_KEYED;
        m->logical_slot_count = 2 - padding_count;
        m->physical_slot_count = 2;
        EmV6DomainDescriptor d;
        d.strategy_version = 1; d.physical_base = 0; d.physical_count = 2;
        d.logical_count = 2 - padding_count; d.padding_count = padding_count; d.padding_ordinal = 1;
        d.domain_salt = 0x77;
        for (uint32_t i = 0; i < d.logical_count; ++i) d.logical_slots.push_back(i);
        m->domains.push_back(d);
        for (uint32_t i = 0; i < d.logical_count; ++i) {
            EmV6LogicalRoute r; r.logical_slot = i; r.domain_index = 0; r.ordinal = i;
            m->logical_routes.push_back(r);
        }
        EmV6PhysicalEntry real; real.physical_slot = 0; real.domain_index = 0; real.is_padding = false;
        real.logical_slot = 0; real.ordinal = 0; real.name = "leaf";
        EmV6PhysicalEntry pad; pad.physical_slot = 1; pad.domain_index = 0; pad.is_padding = true;
        pad.logical_slot = 0xFFFFFFFFu; pad.ordinal = 1; pad.name = "";
        m->physical_entries = {real, pad};
        if (add_descriptor) {
            EmV6PaddingDescriptor pd; pd.domain_index = 0; pd.ordinal = 1; pd.physical_slot = 1;
            m->padding_descriptors.push_back(pd);
        }
        m->capabilities.push_back({EM_V6_CAP_KEYED_DISPATCH_RUNTIME, 1u});
        m->capabilities.push_back({EM_V6_CAP_BLOB_V2_RE_EMIT, 1u});
        m->capabilities.push_back({EM_V6_CAP_DISPATCH_STRATEGY, 1u});
        m->capabilities.push_back({EM_V6_CAP_DISPATCH_MODE, uint32_t(EM_V6_DISPATCH_KEYED)});
        m->capabilities.push_back({EM_V6_CAP_ABI_DOMAIN_SET, 1u});
        EmModule mod;
        mod.has_v6 = true;
        mod.v6 = m;
        mod.functions.push_back(ir_record("leaf", 0, blobs["leaf"]));
        mod.entry_slot = 0;
        mod.name_table = {{"leaf", 0u}};
        return mod;
    };
    auto load = [&](const EmModule& mod, LoadedModule& lm, std::string& lerr) {
        std::vector<uint8_t> buf; std::string werr;
        if (!write_em_bytes_v6(mod, buf, &werr)) { lerr = "write: " + werr; return false; }
        EmV6HostCaps caps = v6_caps(true);
        return load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, &natives, nullptr, &IR_POLICY, &caps);
    };
    {
        LoadedModule lm; std::string lerr;
        bool ok = load(build(1, true), lm, lerr);
        check(ok && lm.v6_keyed && lm.pages.size() == 1, "(control) keyed domain with padding_count 1 + one padding entry loads");
        if (!ok) std::printf("    err: %s\n", lerr.c_str());
    }
    {
        LoadedModule lm; std::string lerr;
        bool ok = load(build(0, false), lm, lerr);
        check(!ok && lm.pages.empty() && lerr.find("padding physical entries") != std::string::npos,
              "padding entry in a domain declaring padding_count 0 -> rejected before any exec page");
        if (ok || lerr.find("padding physical entries") == std::string::npos) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
    }
    return true;
}

static std::array<uint8_t, 32> seed_of(uint8_t b) {
    std::array<uint8_t, 32> s{};
    for (size_t i = 0; i < s.size(); ++i) s[i] = uint8_t(b + i * 7);
    return s;
}

// A tiny raw-x86 v3 module (never executed by these tests).
static EmModule raw_module() {
    EmModule mod;
    EmFunctionRecord fn;
    fn.name = "f";
    fn.slot_index = 0;
    fn.code = {0x48, 0x31, 0xC0, 0xC3};  // xor rax, rax ; ret
    fn.signature.ret = make_prim(Prim::I64);
    mod.functions.push_back(fn);
    mod.entry_slot = 0;
    mod.name_table = {{"f", 0}};
    return mod;
}

static std::vector<uint8_t> read_file_bytes(const std::filesystem::path& p) {
    std::ifstream is(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(is)), {});
}

// F82: write_em_file_signed signed with a caller-supplied pub it never checked
// against priv; a mismatched/stale pub, priv[32..64] (the secret nonce prefix
// the old header comment called "pub"), or a NaCl seed||pk buffer leaked the
// signing key from one or two artifacts.
static bool test_f82_signed_writer() {
    std::printf("F82: write_em_file_signed refuses a pub/priv mismatch (no file written)\n");
    ed25519::PubKey pub{}; ed25519::PrivKey priv{};
    ed25519::keypair_from_seed(seed_of(3), pub, priv);
    const EmModule mod = raw_module();
    const auto path = temp_path("f82");
    {
        remove_quiet(path);
        std::string werr;
        bool ok = write_em_file_signed(mod, path.string().c_str(), pub, priv, &werr);
        bool exists = std::filesystem::exists(path);
        check(ok && exists, "(control) matching pub/priv signs");
        if (!ok) std::printf("    err: %s\n", werr.c_str());
        EmVerifyPolicy pol; pol.trusted_keys.push_back(pub);
        EmLoadPolicy raw{0u, true};
        LoadedModule lm; std::string lerr;
        bool loaded = ok && load_em_file(path.string().c_str(), lm, &lerr, nullptr, nullptr, &pol, &raw);
        check(loaded, "(control) the signed module verifies in signed-only mode");
        if (ok && !loaded) std::printf("    err: %s\n", lerr.c_str());
    }
    auto expect_refused = [&](const ed25519::PubKey& p, const ed25519::PrivKey& k, const char* what) {
        remove_quiet(path);
        std::string werr;
        bool ok = write_em_file_signed(mod, path.string().c_str(), p, k, &werr);
        bool exists = std::filesystem::exists(path);
        check(!ok && !exists && !werr.empty(), what);
        if (ok || exists) std::printf("    ok=%d file_written=%d\n", int(ok), int(exists));
        remove_quiet(path);
    };
    {
        ed25519::PubKey stale = pub; stale[0] ^= 0x01;
        expect_refused(stale, priv, "stale pub (one bit off) -> refused, nothing written");
    }
    {
        ed25519::PubKey nonce_prefix{};
        std::memcpy(nonce_prefix.data(), priv.data() + 32, 32);
        expect_refused(nonce_prefix, priv, "pub = priv[32..64] (documented-layout misuse) -> refused");
    }
    {
        ed25519::PrivKey nacl{};
        const auto s = seed_of(3);
        std::memcpy(nacl.data(), s.data(), 32);
        std::memcpy(nacl.data() + 32, pub.data(), 32);
        expect_refused(pub, nacl, "NaCl seed||pk secret key as priv -> refused");
    }
    return true;
}

// Build a v4 module with an attacker-chosen signature block (used by F138 to
// forge a signature under a small-order trusted key, and by F141).
static std::vector<uint8_t> v4_with_block(const EmModule& mod, const std::array<uint8_t, 32>& pk,
                                          const std::array<uint8_t, 64>& sig) {
    std::vector<uint8_t> buf;
    std::string werr;
    if (!write_em_bytes(mod, buf, &werr)) return {};
    buf[4] = uint8_t(EM_VERSION); buf[5] = buf[6] = buf[7] = 0;  // v3 -> v4 header
    const uint32_t payload_len = uint32_t(buf.size());
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) buf.push_back(uint8_t(v >> (8 * i))); };
    u32(EM_SIG_MAGIC);
    u32(payload_len);
    buf.insert(buf.end(), pk.begin(), pk.end());
    buf.insert(buf.end(), sig.begin(), sig.end());
    return buf;
}

// F138: a small-order / degenerate key in the keyring (e.g. all-zero from a
// failed key-file read) put the host in signed-only mode while letting anyone
// forge signatures: under the identity key, sig = (enc(B), S=1) verifies for
// EVERY message.
static bool test_f138_weak_keys() {
    std::printf("F138: small-order / non-canonical trusted keys rejected\n");
    ed25519::PubKey identity{}; identity[0] = 0x01;            // the neutral element
    ed25519::PubKey zero{};                                     // order-4 point
    std::array<uint8_t, 64> forged{};
    forged[0] = 0x58;                                           // enc(B) = 58 66 66 .. 66
    for (int i = 1; i < 32; ++i) forged[size_t(i)] = 0x66;
    forged[32] = 0x01;                                          // S = 1
    const EmModule mod = raw_module();
    EmLoadPolicy raw{0u, true};
    {
        auto buf = v4_with_block(mod, identity, forged);
        EmVerifyPolicy pol; pol.trusted_keys.push_back(identity);
        LoadedModule lm; std::string lerr;
        bool ok = !buf.empty() && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, nullptr, &pol, &raw);
        bool good = !ok && lm.pages.empty() && lerr.find("invalid trusted key") != std::string::npos;
        check(good, "forged v4 under an identity trusted key -> rejected (keyring invalid)");
        if (!good) std::printf("    ok=%d (forgery %s) err: %s\n", int(ok), ok ? "ACCEPTED" : "rejected", lerr.c_str());
    }
    {
        ed25519::PubKey real{}; ed25519::PrivKey priv{};
        ed25519::keypair_from_seed(seed_of(9), real, priv);
        auto buf = v4_with_block(mod, identity, forged);
        EmVerifyPolicy pol; pol.trusted_keys = {real, zero};
        LoadedModule lm; std::string lerr;
        bool ok = !buf.empty() && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, nullptr, &pol, &raw);
        bool good = !ok && lm.pages.empty() && lerr.find("invalid trusted key") != std::string::npos;
        check(good, "keyring holding a real key + the all-zero key -> load fails closed");
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
    }
    {
        // Non-canonical encoding: y = p (2^255 - 19) encodes 0 non-canonically.
        ed25519::PubKey noncanon{};
        noncanon[0] = 0xED;
        for (int i = 1; i < 31; ++i) noncanon[size_t(i)] = 0xFF;
        noncanon[31] = 0x7F;
        EmVerifyPolicy pol; pol.trusted_keys.push_back(noncanon);
        auto buf = v4_with_block(mod, noncanon, forged);
        LoadedModule lm; std::string lerr;
        bool ok = !buf.empty() && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, nullptr, &pol, &raw);
        bool good = !ok && lm.pages.empty() && lerr.find("invalid trusted key") != std::string::npos;
        check(good, "non-canonical (y >= p) trusted key -> rejected");
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
    }
    {
        ed25519::PubKey real{}; ed25519::PrivKey priv{};
        ed25519::keypair_from_seed(seed_of(11), real, priv);
        const auto path = temp_path("f138");
        std::string werr;
        bool wrote = write_em_file_signed(mod, path.string().c_str(), real, priv, &werr);
        EmVerifyPolicy pol; pol.trusted_keys.push_back(real);
        LoadedModule lm; std::string lerr;
        bool ok = wrote && load_em_file(path.string().c_str(), lm, &lerr, nullptr, nullptr, &pol, &raw);
        check(ok && lm.pages.size() == 1, "(control) a real key still verifies a real signature");
        if (!ok) std::printf("    err: %s %s\n", werr.c_str(), lerr.c_str());
        remove_quiet(path);
    }
    return true;
}

// F141: signed-only mode must authenticate BEFORE parsing. An unsigned file
// (or a v4 file with a bad signature) never reaches parse_file / v6
// validation, so its parse errors are never what the host sees.
static bool test_f141_verify_before_parse() {
    std::printf("F141: signed-only mode verifies before parsing\n");
    ed25519::PubKey pub{}; ed25519::PrivKey priv{};
    ed25519::keypair_from_seed(seed_of(21), pub, priv);
    EmVerifyPolicy pol; pol.trusted_keys.push_back(pub);
    EmLoadPolicy raw{0u, true};
    // (a) unsigned v6 with malformed metadata (bad V6 meta magic).
    {
        std::unordered_map<std::string, NativeSig> natives;
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        bool compiled = compile_blobs("fn f() -> i64 { return 1; }\n", natives, blobs, slots);
        EmModule mod;
        mod.has_v6 = true;
        mod.v6 = v6_identity_meta({{0, 0}}, {"f"});
        mod.functions.push_back(ir_record("f", 0, blobs["f"]));
        mod.entry_slot = 0;
        mod.name_table = {{"f", 0}};
        std::vector<uint8_t> buf; std::string werr;
        bool wrote = compiled && write_em_bytes_v6(mod, buf, &werr);
        if (wrote) buf[EM_HEADER_SIZE] ^= 0xFF;  // corrupt the V6 metadata magic
        EmV6HostCaps caps = v6_caps(false);
        LoadedModule lm; std::string lerr;
        bool ok = wrote && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, &natives, &pol, nullptr, &caps);
        bool good = wrote && !ok && lerr.find("mandates signed modules") != std::string::npos;
        check(good, "unsigned v6 with malformed metadata -> 'mandates signed' (metadata never parsed)");
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
    }
    // (b) v4 with a corrupted name directory and therefore a bad signature.
    {
        const auto path = temp_path("f141");
        std::string werr;
        bool wrote = write_em_file_signed(raw_module(), path.string().c_str(), pub, priv, &werr);
        std::vector<uint8_t> buf = wrote ? read_file_bytes(path) : std::vector<uint8_t>{};
        remove_quiet(path);
        // The name directory's last field is the slot u32 right before the
        // 104-byte signature block: point it at an impossible slot.
        bool patched = buf.size() > EM_SIG_BLOCK_SIZE + 4;
        if (patched) buf[buf.size() - EM_SIG_BLOCK_SIZE - 4] = 0x77;
        LoadedModule lm; std::string lerr;
        bool ok = patched && load_em_bytes(buf.data(), buf.size(), lm, &lerr, nullptr, nullptr, &pol, &raw);
        bool good = patched && !ok && lerr.find("Ed25519 verification FAILED") != std::string::npos;
        check(good, "v4 with a corrupted name directory -> signature error (not a parse error)");
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
    }
    return true;
}

// F164: signed-only mode rejects EVERY unsigned version (v1/v2/v3/v5/v6), via
// both load_em_bytes and load_em_file, with no pages; each fixture also loads
// in dev mode so the rejection is the signature policy, not a broken fixture.
static bool test_f164_signed_only_rejects_unsigned() {
    std::printf("F164: signed-only mode rejects unsigned v1/v2/v3/v5/v6\n");
    ed25519::PubKey pub{}; ed25519::PrivKey priv{};
    ed25519::keypair_from_seed(seed_of(33), pub, priv);
    EmVerifyPolicy pol; pol.trusted_keys.push_back(pub);
    EmLoadPolicy raw{0u, true};
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    if (!compile_blobs("fn f() -> i64 { return 1; }\n", natives, blobs, slots)) {
        check(false, "compile F164 fixture"); return false;
    }
    struct Fx { const char* name; std::vector<uint8_t> bytes; const EmLoadPolicy* lp; bool v6; bool dev_loads; };
    std::vector<Fx> fx;
    {
        std::vector<uint8_t> v3; std::string werr;
        write_em_bytes(raw_module(), v3, &werr);
        fx.push_back({"v3", v3, &raw, false, true});
        std::vector<uint8_t> v2 = v3; if (!v2.empty()) v2[4] = uint8_t(EM_VERSION_V2);
        fx.push_back({"v2", v2, &raw, false, true});
        std::vector<uint8_t> v1 = v3; if (!v1.empty()) v1[4] = uint8_t(EM_VERSION_V1);
        fx.push_back({"v1", v1, &raw, false, false});  // v3 bytes are not a valid v1 body
    }
    {
        EmModule mod;
        mod.functions.push_back(ir_record("f", 0, blobs["f"]));
        mod.entry_slot = 0; mod.name_table = {{"f", 0}};
        std::vector<uint8_t> v5; std::string werr;
        write_em_bytes_v5(mod, v5, &werr);
        fx.push_back({"v5", v5, &IR_POLICY, false, true});
        mod.has_v6 = true;
        mod.v6 = v6_identity_meta({{0, 0}}, {"f"});
        std::vector<uint8_t> v6; write_em_bytes_v6(mod, v6, &werr);
        fx.push_back({"v6", v6, &IR_POLICY, true, true});
    }
    EmV6HostCaps caps = v6_caps(false);
    for (auto& f : fx) {
        const EmV6HostCaps* cp = f.v6 ? &caps : nullptr;
        if (f.dev_loads) {
            LoadedModule lm; std::string lerr;
            bool ok = !f.bytes.empty() && load_em_bytes(f.bytes.data(), f.bytes.size(), lm, &lerr, nullptr, &natives, nullptr, f.lp, cp);
            std::string what = std::string("(control) unsigned ") + f.name + " loads in dev mode";
            check(ok, what.c_str());
            if (!ok) std::printf("    err: %s\n", lerr.c_str());
        }
        {
            LoadedModule lm; std::string lerr;
            bool ok = !f.bytes.empty() && load_em_bytes(f.bytes.data(), f.bytes.size(), lm, &lerr, nullptr, &natives, &pol, f.lp, cp);
            bool good = !ok && lm.pages.empty() && lerr.find("mandates signed modules") != std::string::npos;
            std::string what = std::string("signed-only load_em_bytes rejects unsigned ") + f.name;
            check(good, what.c_str());
            if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
        }
        {
            const auto path = temp_path((std::string("f164_") + f.name).c_str());
            { std::ofstream os(path, std::ios::binary); os.write(reinterpret_cast<const char*>(f.bytes.data()), std::streamsize(f.bytes.size())); }
            LoadedModule lm; std::string lerr;
            bool ok = load_em_file(path.string().c_str(), lm, &lerr, nullptr, &natives, &pol, f.lp, cp);
            bool good = !ok && lm.pages.empty() && lerr.find("mandates signed modules") != std::string::npos;
            std::string what = std::string("signed-only load_em_file rejects unsigned ") + f.name;
            check(good, what.c_str());
            if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
            remove_quiet(path);
        }
    }
    return true;
}

// F188: the IR deserializer reserved num_blocks*sizeof(ThinBlock) and
// num_instrs*sizeof(ThinInstr) from 2-byte counts before reading anything
// (~18 MB from a tiny blob). Counts are now checked against the bytes left.
static bool test_f188_ir_count_precheck() {
    std::printf("F188: IR deserializer count prechecks before reserve\n");
    auto hdr = [](uint16_t num_blocks) {
        std::vector<uint8_t> b;
        auto u8 = [&](uint8_t v) { b.push_back(v); };
        auto u16 = [&](uint16_t v) { u8(uint8_t(v)); u8(uint8_t(v >> 8)); };
        auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) u8(uint8_t(v >> (8 * i))); };
        u32(IR_BLOB_MAGIC); u16(IR_BLOB_VERSION); u32(0); u32(4); u16(num_blocks);
        u8(0);                                            // no ret_type
        for (int i = 0; i < 5; ++i) u32(0);               // frame plan i32s
        u8(0); u16(0); u16(0);                            // ret-by-ptr, params, nfixups
        u32(0); u32(0); u32(0); u32(0);                   // v3 gc fields
        u16(0);                                           // v4 struct_layouts
        u32(0);                                           // rodata_len
        return b;
    };
    {
        auto blob = hdr(65535);                           // 65535 blocks, no block bytes
        const uint8_t* cur = blob.data();
        ThinFunction thf; std::string err;
        bool ok = deserialize_thin_function(cur, blob.data() + blob.size(), "f", 0, thf, &err);
        bool good = !ok && err.find("cannot fit") != std::string::npos;
        check(good, "num_blocks=65535 with no block bytes -> rejected by the count precheck");
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), err.c_str());
    }
    {
        auto blob = hdr(1);
        blob.push_back(0); blob.push_back(0); blob.push_back(0); blob.push_back(0);  // block id
        blob.push_back(0xFF); blob.push_back(0xFF);                                 // 65535 instrs
        const uint8_t* cur = blob.data();
        ThinFunction thf; std::string err;
        bool ok = deserialize_thin_function(cur, blob.data() + blob.size(), "f", 0, thf, &err);
        bool good = !ok && err.find("cannot fit") != std::string::npos;
        check(good, "num_instrs=65535 with no instruction bytes -> rejected by the count precheck");
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), err.c_str());
    }
    return true;
}

// F142: the route-word fold no longer copies the provider material into a
// heap buffer; the fold must stay bit-identical to the pinned FNV-1a over
// (lpref purpose, lpref module.name, module.version, strategy_version, 32
// material bytes).
static bool test_f142_route_word_stable() {
    std::printf("F142: route-word fold unchanged after removing the heap copy\n");
    std::array<uint8_t, 32> mat{};
    for (size_t i = 0; i < mat.size(); ++i) mat[i] = uint8_t(0xA0 + i);
    DispatchKeyAdapter ad(std::make_shared<FixedMaterialProvider>(mat));
    ModuleId mid; mid.name = "mod.alpha"; mid.version = 7;
    const std::string purpose = "ember/dispatch";
    std::vector<uint8_t> ser;
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) ser.push_back(uint8_t(v >> (8 * i))); };
    u32(uint32_t(purpose.size())); ser.insert(ser.end(), purpose.begin(), purpose.end());
    u32(uint32_t(mid.name.size())); ser.insert(ser.end(), mid.name.begin(), mid.name.end());
    u32(mid.version); u32(3u);
    ser.insert(ser.end(), mat.begin(), mat.end());
    uint64_t h = 0xcbf29ce484222325ULL;
    for (uint8_t c : ser) { h ^= c; h *= 0x100000001b3ULL; }
    auto rw = ad.route_word(mid, 3u, purpose);
    check(rw && *rw.value == h, "route_word == reference FNV-1a fold");
    return true;
}

// F124: the load-time re-emit had no way to receive guard storage, so every
// BudgetCheck/DepthCheck in a loaded IR module emitted nothing. With
// EmLoadPolicy::context_reg_guards the re-emitted code meters through the
// context register, and the loader normalizes the guard ops so IR that omits
// (or zero-costs) them is still metered.
#if REDTEAM_CAN_EXEC
extern "C" void rt_guard_trap(context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<TrapReason>(reason);
        ctx->last_error = detail ? detail : "";
        if (ctx->has_checkpoint) EMBER_LONGJMP(ctx->checkpoint, 1);
    }
    std::abort();
}

struct GuardRun { bool trapped = false; TrapReason reason = TrapReason::None; int64_t value = 0; int32_t depth_after = 0; int32_t catch_depth_after = 0; };

static GuardRun run_guarded(void* entry, int64_t arg, int64_t budget, int32_t max_depth) {
    static context_t ctx;  // static: survives the longjmp without volatile games
    ctx.budget_remaining = budget;
    ctx.max_call_depth = max_depth;
    ctx.call_depth = 0;
    ctx.catch_depth = 0;
    ctx.last_trap = TrapReason::None;
    ctx.has_checkpoint = true;
    static GuardRun r;
    r = GuardRun{};
    if (EMBER_SETJMP(ctx.checkpoint)) {
        ctx.has_checkpoint = false;
        r.trapped = true;
        r.reason = ctx.last_trap;
        ctx.reset_for_call();
        return r;
    }
    r.value = ember_call_i64(entry, &ctx, arg);
    ctx.has_checkpoint = false;
    r.depth_after = ctx.call_depth;
    r.catch_depth_after = ctx.catch_depth;
    return r;
}
#endif

static bool test_f124_guards() {
    std::printf("F124: re-emitted IR is budget/depth metered with host guard storage\n");
    const std::string src =
        "fn spin(n: i64) -> i64 { let mut i: i64 = 0; while (i < n) { i = i + 1; } return i; }\n"
        "fn rec(n: i64) -> i64 { if (n == 0) { return 0; } return rec(n - 1) + 1; }\n";
    auto strip = [](ThinFunction& thf) {
        for (auto& b : thf.blocks) {
            std::vector<ThinInstr> keep;
            for (auto& in : b.instrs)
                if (in.op != ThinOp::BudgetCheck && in.op != ThinOp::DepthCheck) keep.push_back(std::move(in));
            b.instrs = std::move(keep);
        }
    };
    auto zero_cost = [](ThinFunction& thf) {
        for (auto& b : thf.blocks)
            for (auto& in : b.instrs)
                if (in.op == ThinOp::BudgetCheck) in.imm.i = 0;
        // and put a zero-cost charge in block 0 (suppresses the emitter's
        // synthesized entry charge unless the loader clamps it)
        ThinInstr z; z.op = ThinOp::BudgetCheck; z.imm.i = 0;
        thf.blocks[0].instrs.insert(thf.blocks[0].instrs.begin(), z);
    };
    struct Variant { const char* name; std::function<void(ThinFunction&)> mut; };
    const Variant variants[] = {{"honest", nullptr}, {"guard-stripped", strip}, {"zero-cost", zero_cost}};
    // A policy without a trap stub is refused (a guard trap would be ud2/brk).
    {
        std::unordered_map<std::string, NativeSig> natives;
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        bool compiled = compile_blobs_ex(src, natives, blobs, slots, {}, true);
        EmModule mod;
        mod.functions.push_back(ir_record("spin", uint32_t(slots["spin"]), blobs["spin"]));
        mod.functions.push_back(ir_record("rec", uint32_t(slots["rec"]), blobs["rec"]));
        mod.entry_slot = 0;
        mod.name_table = {{"spin", uint32_t(slots["spin"])}, {"rec", uint32_t(slots["rec"])}};
        EmLoadPolicy pol = ir_policy(PERM_FFI);
        pol.context_reg_guards = true;
        LoadedModule lm; std::string lerr;
        bool ok = compiled && load_v5_with_globals(mod, lm, lerr, &pol);
        check(compiled && !ok && lerr.find("trap_stub") != std::string::npos,
              "context_reg_guards without a trap_stub -> load refused");
    }
    for (const auto& v : variants) {
        std::unordered_map<std::string, NativeSig> natives;
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        if (!compile_blobs_ex(src, natives, blobs, slots, {}, true, v.mut)) {
            check(false, "compile F124 fixture"); continue;
        }
        EmModule mod;
        mod.functions.push_back(ir_record("spin", uint32_t(slots["spin"]), blobs["spin"]));
        mod.functions.push_back(ir_record("rec", uint32_t(slots["rec"]), blobs["rec"]));
        mod.entry_slot = 0;
        mod.name_table = {{"spin", uint32_t(slots["spin"])}, {"rec", uint32_t(slots["rec"])}};
        LoadedModule lm; std::string lerr;
        EmLoadPolicy pol = ir_policy(PERM_FFI);
#if REDTEAM_CAN_EXEC
        pol.context_reg_guards = true;
        pol.trap_stub = reinterpret_cast<void*>(&rt_guard_trap);
#endif
        bool ok = load_v5_with_globals(mod, lm, lerr, &pol);
        std::string what = std::string("(") + v.name + ") guarded module loads";
        check(ok && lm.pages.size() == 2, what.c_str());
        if (!ok) { std::printf("    err: %s\n", lerr.c_str()); continue; }
#if REDTEAM_CAN_EXEC
        void* spin = lm.entry_by_name("spin");
        void* rec = lm.entry_by_name("rec");
        GuardRun a = run_guarded(spin, 50, 1000000, 64);
        what = std::string("(") + v.name + ") spin(50) completes under budget -> 50";
        check(!a.trapped && a.value == 50 && a.depth_after == 0, what.c_str());
        GuardRun b = run_guarded(spin, 100000000, 1000, 64);
        what = std::string("(") + v.name + ") spin(1e8) with budget 1000 -> BudgetExceeded trap";
        check(b.trapped && b.reason == TrapReason::BudgetExceeded, what.c_str());
        if (!b.trapped) std::printf("    returned %lld (unmetered)\n", (long long)b.value);
        GuardRun c = run_guarded(rec, 10, 1000000, 64);
        what = std::string("(") + v.name + ") rec(10) -> 10 with balanced depth";
        check(!c.trapped && c.value == 10 && c.depth_after == 0, what.c_str());
        if (c.trapped || c.depth_after != 0) std::printf("    trapped=%d depth_after=%d\n", int(c.trapped), c.depth_after);
        GuardRun d = run_guarded(rec, 1000, 1000000000, 64);
        what = std::string("(") + v.name + ") rec(1000) with max depth 64 -> StackOverflow trap";
        check(d.trapped && d.reason == TrapReason::StackOverflow, what.c_str());
        if (!d.trapped) std::printf("    returned %lld (depth unchecked)\n", (long long)d.value);
#endif
    }
    return true;
}

// R1 (F124 follow-up): with context_reg_guards the re-emitted try/catch
// machinery is live, so untrusted IR must keep the handler stack balanced.
// Before the fix a CatchCleanup with no TryCatch drove catch_depth to -1 (the
// AArch64 Throw then restored SP/PC from catch_bufs[-2]: SIGSEGV), and a
// function returning with its handler open let a later uncaught throw longjmp
// into the dead frame (main(5) returned 105 instead of trapping).
static bool test_r1_catch_balance() {
    std::printf("R1: loaded try/catch must keep the handler stack balanced\n");
    const std::string src =
        "fn leak() -> i64 { let mut r: i64 = 0; try { r = 1; } catch (e) { r = e + 100; } return r; }\n"
        "fn tc(x: i64) -> i64 { let mut r: i64 = 0; try { throw x; } catch (e) { r = e + 1; } return r; }\n"
        "fn nest(x: i64) -> i64 {\n"
        "  let mut acc: i64 = 0;\n"
        "  let mut i: i64 = 0;\n"
        "  while (i < 4) {\n"
        "    i = i + 1;\n"
        "    try {\n"
        "      if (i == 2) { continue; }\n"
        "      try { if (i == 3) { throw 10; } acc = acc + 1; } catch (e) { acc = acc + e; }\n"
        "      if (i == 4) { break; }\n"
        "    } catch (e2) { acc = acc + 1000; }\n"
        "  }\n"
        "  try { if (x > 0) { return acc + x; } } catch (e3) { return 0 - 1; }\n"
        "  return acc;\n"
        "}\n"
        "fn main(x: i64) -> i64 { let a: i64 = leak(); if (a < 50) { throw x; } return a; }\n";
    struct Variant { const char* name; const char* victim; std::function<void(ThinFunction&)> mut; const char* why; };
    auto tc_to_cleanup = [](ThinFunction& thf) {  // TryCatch -> CatchCleanup(1)
        for (auto& b : thf.blocks)
            for (auto& in : b.instrs)
                if (in.op == ThinOp::TryCatch) {
                    ThinInstr cc; cc.op = ThinOp::CatchCleanup; cc.imm.i = 1; cc.loc = in.loc;
                    in = cc;
                }
    };
    auto strip_cleanup = [](ThinFunction& thf) {
        for (auto& b : thf.blocks) {
            std::vector<ThinInstr> keep;
            for (auto& in : b.instrs) if (in.op != ThinOp::CatchCleanup) keep.push_back(std::move(in));
            b.instrs = std::move(keep);
        }
    };
    auto over_pop = [](ThinFunction& thf) {
        for (auto& b : thf.blocks)
            for (auto& in : b.instrs)
                if (in.op == ThinOp::CatchCleanup) in.imm.i = 2;
    };
    const Variant variants[] = {
        {"honest", "", nullptr, nullptr},
        {"TryCatch replaced by CatchCleanup (catch_depth underflow)", "tc", tc_to_cleanup, "pops"},
        {"leak() returns with its handler open (stale handler)", "leak", strip_cleanup, "handler"},
        {"CatchCleanup pops 2 of 1 open handlers", "leak", over_pop, "pops"},
    };
    g_lower_context_reg = true;
    for (const auto& v : variants) {
        std::unordered_map<std::string, NativeSig> natives;
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        const std::string victim = v.victim;
        auto mut = [&](ThinFunction& thf) { if (v.mut && thf.name == victim) v.mut(thf); };
        if (!compile_blobs_ex(src, natives, blobs, slots, {}, true, mut)) {
            check(false, "compile R1 fixture"); continue;
        }
        EmModule mod;
        for (const char* n : {"leak", "tc", "nest", "main"})
            mod.functions.push_back(ir_record(n, uint32_t(slots[n]), blobs[n]));
        mod.entry_slot = uint32_t(slots["main"]);
        for (const char* n : {"leak", "tc", "nest", "main"})
            mod.name_table.push_back({n, uint32_t(slots[n])});
        for (int guards = 0; guards < 2; ++guards) {
            EmLoadPolicy pol = ir_policy(PERM_FFI);
#if REDTEAM_CAN_EXEC
            if (guards) { pol.context_reg_guards = true; pol.trap_stub = reinterpret_cast<void*>(&rt_guard_trap); }
#else
            if (guards) continue;
#endif
            LoadedModule lm; std::string lerr;
            const bool ok = load_em_bytes_ok(mod, lm, lerr, pol);
            std::string what = std::string("(") + v.name + (guards ? ", context guards" : "") + ") ";
            if (!v.mut) {
                check(ok && lm.pages.size() == 4, (what + "loads").c_str());
                if (!ok) { std::printf("    err: %s\n", lerr.c_str()); continue; }
#if REDTEAM_CAN_EXEC
                if (!guards) continue;
                GuardRun a = run_guarded(lm.entry_by_name("tc"), 41, 1000000, 64);
                check(!a.trapped && a.value == 42 && a.catch_depth_after == 0,
                      (what + "tc(41) -> 42 through throw/catch, catch_depth back to 0").c_str());
                GuardRun b = run_guarded(lm.entry_by_name("nest"), 5, 1000000, 64);
                // i=1: acc=1; i=2: continue; i=3: inner throw 10 -> acc=11; i=4: acc=12, break; return acc+5
                check(!b.trapped && b.value == 17 && b.catch_depth_after == 0,
                      (what + "nested try with continue/break/return -> 17, catch_depth 0").c_str());
                if (b.trapped || b.value != 17) std::printf("    trapped=%d value=%lld cd=%d\n", int(b.trapped), (long long)b.value, b.catch_depth_after);
                GuardRun c = run_guarded(lm.entry_by_name("main"), 5, 1000000, 64);
                check(c.trapped && c.reason == TrapReason::UnhandledThrow,
                      (what + "main(5): uncaught throw -> UnhandledThrow trap").c_str());
#endif
            } else {
                check(!ok && lm.pages.empty() && lerr.find("unbalanced try/catch") != std::string::npos &&
                      lerr.find(v.why) != std::string::npos,
                      (what + "rejected at load, no exec page").c_str());
                if (ok || lerr.find(v.why) == std::string::npos) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
            }
        }
    }
    g_lower_context_reg = false;
    return true;
}

// R6 (K5): the recorded signature is bound to the deserialized IR. Before the
// fix a v5 function whose IR takes a slice but whose record said `() -> i64`
// loaded, passed every host signature check, and read the entry thunk's
// registers (the entry address and &context_t) as the slice {ptr, len}.
static bool test_r6_signature_binding() {
    std::printf("R6: recorded signature must match the IR\n");
    const std::string src =
        "fn main(s: i64[]) -> i64 { return s[0] & 127; }\n"
        "fn scal() -> i64 { return 7; }\n";
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    if (!compile_blobs_ex(src, natives, blobs, slots, {}, false)) { check(false, "compile R6 fixture"); return false; }
    auto load_with = [&](const std::string& fname, const EmSignature& sig, std::string& lerr) {
        EmModule mod;
        EmFunctionRecord r = ir_record(fname, 0, blobs[fname]);
        r.signature = sig;
        mod.functions.push_back(r);
        mod.entry_slot = 0;
        mod.name_table = {{fname, 0u}};
        LoadedModule lm;
        bool ok = load_em_bytes_ok(mod, lm, lerr, ir_policy(PERM_FFI));
        return ok && !lm.pages.empty();
    };
    Type sl = make_prim(Prim::Void); sl.is_slice = true; sl.elem = std::make_shared<Type>(make_prim(Prim::I64));
    std::string e;
    EmSignature honest; honest.ret = make_prim(Prim::I64); honest.params.push_back(sl);
    check(load_with("main", honest, e), "(control) honest signature (i64[]) -> i64 loads");
    if (!e.empty()) std::printf("    err: %s\n", e.c_str());
    EmSignature none; none.ret = make_prim(Prim::I64);
    e.clear();
    check(!load_with("main", none, e) && e.find("recorded signature") != std::string::npos,
          "slice-taking IR recorded as () -> i64 -> rejected");
    EmSignature as_int; as_int.ret = make_prim(Prim::I64); as_int.params.push_back(make_prim(Prim::I64));
    e.clear();
    check(!load_with("main", as_int, e) && e.find("i64[]") != std::string::npos,
          "slice-taking IR recorded as (i64) -> i64 -> rejected");
    EmSignature ret_void; ret_void.params.push_back(sl);
    e.clear();
    check(!load_with("main", ret_void, e) && e.find("returns") != std::string::npos,
          "i64-returning IR recorded as returning void -> rejected");
    EmSignature extra = honest; extra.params.push_back(make_prim(Prim::I64));
    e.clear();
    check(!load_with("main", extra, e), "record with an extra parameter -> rejected");
    // A hidden struct-return pointer must be backed by a struct return type.
    // The mutation gives the hidden pointer a real slot below the frame
    // (round 3b: a struct-returning function with struct_ret_ptr_offset 0 is
    // now rejected earlier, by validate_thin_function, see below), so this
    // still exercises the signature binding.
    {
        std::unordered_map<std::string, std::vector<uint8_t>> b2;
        std::unordered_map<std::string, int> s2;
        auto mut = [](ThinFunction& thf) {
            if (thf.name != "scal") return;
            thf.frame.returns_struct_by_ptr = true;
            const int32_t fs = thf.frame.frame_size;
            thf.frame.frame_size = fs + 16;
            thf.frame.struct_ret_ptr_offset = -(fs + 8);
        };
        if (!compile_blobs_ex(src, natives, b2, s2, {}, false, mut)) { check(false, "compile R6 sret fixture"); return false; }
        EmModule mod;
        mod.functions.push_back(ir_record("scal", 0, b2["scal"]));
        mod.entry_slot = 0; mod.name_table = {{"scal", 0u}};
        LoadedModule lm; std::string le;
        bool ok = load_em_bytes_ok(mod, lm, le, ir_policy(PERM_FFI));
        check(!ok && le.find("hidden struct pointer") != std::string::npos,
              "scalar-returning record over IR that writes through a hidden struct pointer -> rejected");
        if (ok || le.find("hidden struct pointer") == std::string::npos) std::printf("    err: %s\n", le.c_str());
    }
    // Round 3b (RC-18 class): returns_struct_by_ptr with struct_ret_ptr_offset
    // 0. emit_x64's emit_return reloads the hidden pointer from
    // [rbp + struct_ret_ptr_offset] unconditionally, i.e. it returned the
    // saved rbp; the offset was skipped as "no spill". Now validated.
    {
        std::unordered_map<std::string, std::vector<uint8_t>> b3;
        std::unordered_map<std::string, int> s3;
        auto mut0 = [](ThinFunction& thf) {
            if (thf.name == "scal") { thf.frame.returns_struct_by_ptr = true; thf.frame.struct_ret_ptr_offset = 0; }
        };
        if (!compile_blobs_ex(src, natives, b3, s3, {}, false, mut0)) { check(false, "compile R6 sret-0 fixture"); return false; }
        EmModule mod;
        mod.functions.push_back(ir_record("scal", 0, b3["scal"]));
        mod.entry_slot = 0; mod.name_table = {{"scal", 0u}};
        LoadedModule lm; std::string le;
        bool ok = load_em_bytes_ok(mod, lm, le, ir_policy(PERM_FFI));
        check(!ok && lm.pages.empty() && le.find("struct_ret_ptr_offset") != std::string::npos,
              "round 3b: hidden struct pointer at struct_ret_ptr_offset 0 (x86 return reads [rbp+0]) -> rejected");
        if (ok || le.find("struct_ret_ptr_offset") == std::string::npos) std::printf("    err: %s\n", le.c_str());
    }
    return true;
}

// R2 (XK-IR-CALL-LAYOUT): a CallScript's argument/return types must match the
// callee. Before the fix main(p, n) re-targeted from fake(i64, i64) to
// rd(i64[]) passed p/n as the slice {ptr, len}: main(&host_secret, 1) read
// host memory through the callee's bounds-checked s[0].
static int64_t r2_host_secret = 0x5ec12e7;
static bool test_r2_call_layout() {
    std::printf("R2: CallScript arguments/return must match the callee's signature\n");
    const std::string src =
        "fn rd(s: i64[]) -> i64 { return s[0]; }\n"
        "fn fake(p: i64, n: i64) -> i64 { return p + n; }\n"
        "fn f2() -> f64 { return 2.5; }\n"
        "fn main(p: i64, n: i64) -> i64 { return fake(p, n); }\n"
        "fn mid() -> i64 { let arr: i64[3] = [4, 5, 6]; let a: i64[] = arr[..]; let v: i64 = rd(a); return v; }\n";
    struct Variant { const char* name; std::function<void(ThinFunction&, std::unordered_map<std::string, int>&)> mut; const char* why; };
    const Variant variants[] = {
        {"honest", nullptr, nullptr},
        {"fake(i64,i64) call re-targeted to rd(i64[]) (forged slice)",
         [](ThinFunction& thf, std::unordered_map<std::string, int>& sl) {
             if (thf.name != "main") return;
             for (auto& b : thf.blocks) for (auto& in : b.instrs)
                 if (in.op == ThinOp::CallScript) in.meta.slot = sl["rd"];
         }, "i64[]"},
        {"call expects i64 from an f64-returning callee",
         [](ThinFunction& thf, std::unordered_map<std::string, int>& sl) {
             if (thf.name != "mid") return;
             for (auto& b : thf.blocks) for (auto& in : b.instrs)
                 if (in.op == ThinOp::CallScript) {
                     in.meta.slot = sl["f2"];
                     in.args.clear(); in.arg_types.clear(); in.arg_frame_offs.clear();
                 }
         }, "f64"},
        {"call drops the slice's length word",
         [](ThinFunction& thf, std::unordered_map<std::string, int>&) {
             if (thf.name != "mid") return;
             for (auto& b : thf.blocks) for (auto& in : b.instrs)
                 if (in.op == ThinOp::CallScript && in.args.size() == 2) {
                     in.args.pop_back(); in.arg_types.pop_back();
                     if (!in.arg_frame_offs.empty()) in.arg_frame_offs.pop_back();
                 }
         }, "second word"},
    };
    for (const auto& v : variants) {
        std::unordered_map<std::string, NativeSig> natives;
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        // slots are assigned in declaration order by the compile helper
        std::unordered_map<std::string, int> want = {{"rd", 0}, {"fake", 1}, {"f2", 2}, {"main", 3}, {"mid", 4}};
        auto mut = [&](ThinFunction& thf) { if (v.mut) v.mut(thf, want); };
        if (!compile_blobs_ex(src, natives, blobs, slots, {}, false, mut)) { check(false, "compile R2 fixture"); continue; }
        EmModule mod;
        for (const char* n : {"rd", "fake", "f2", "main", "mid"}) {
            mod.functions.push_back(ir_record(n, uint32_t(slots[n]), blobs[n]));
            mod.name_table.push_back({n, uint32_t(slots[n])});
        }
        mod.entry_slot = uint32_t(slots["main"]);
        LoadedModule lm; std::string lerr;
        const bool ok = load_em_bytes_ok(mod, lm, lerr, ir_policy(PERM_FFI));
        std::string what = std::string("(") + v.name + ") ";
        if (!v.mut) {
            check(ok && lm.pages.size() == 5, (what + "loads").c_str());
            if (!ok) { std::printf("    err: %s\n", lerr.c_str()); continue; }
#if REDTEAM_CAN_EXEC
            using F2 = int64_t(*)(int64_t, int64_t);
            check(reinterpret_cast<F2>(lm.entry_by_name("main"))(40, 2) == 42, (what + "main(40, 2) == 42").c_str());
            check(rt_call0(lm.entry_by_name("mid")) == 4, (what + "mid() == 4 (slice argument)").c_str());
#endif
        } else {
            check(!ok && lm.pages.empty() && lerr.find("does not match the callee") != std::string::npos &&
                  lerr.find(v.why) != std::string::npos, (what + "rejected at load").c_str());
            if (ok || lerr.find(v.why) == std::string::npos) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
        }
    }
    return true;
}

// R2 (CallIndirect): an indirect call through a forged handle. Before the fix
// call2's `f(a, b)` (a fn(i64,i64)->i64 site) reached rd(s: i64[]) when the
// handle was re-pointed at rd's slot (any registered slot passed the module
// allowlist), so main_forge(&host_secret, 1) read host memory through rd's
// bounds-checked s[0]. Now each function's indirect-call allowlist keeps only
// signature-compatible targets and the forged call traps BadCallTarget.
static bool test_r2_indirect_layout() {
    std::printf("R2: CallIndirect targets restricted to signature-compatible functions\n");
    const std::string src =
        "fn rd(s: i64[]) -> i64 { return s[0]; }\n"
        "fn add(a: i64, b: i64) -> i64 { return a + b; }\n"
        "fn neg(a: i64) -> i64 { return 0 - a; }\n"
        "fn call2(f: fn(i64, i64) -> i64, a: i64, b: i64) -> i64 { return f(a, b); }\n"
        "fn calls(f: fn(i64[]) -> i64, s: i64[]) -> i64 { return f(s); }\n"
        "fn main(a: i64, b: i64) -> i64 { return call2(&add, a, b); }\n"
        "fn main_forge(p: i64, n: i64) -> i64 { return call2(&add, p, n); }\n"
        "fn main_s() -> i64 { let arr: i64[3] = [7, 8, 9]; let s: i64[] = arr[..]; return calls(&rd, s); }\n";
    const char* names[] = {"rd", "add", "neg", "call2", "calls", "main", "main_forge", "main_s"};
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    // main_forge's handle constant is re-pointed from add (slot 1) to rd (slot 0).
    auto forge = [](ThinFunction& thf) {
        if (thf.name != "main_forge") return;
        for (auto& b : thf.blocks)
            for (auto& in : b.instrs)
                if (in.op == ThinOp::ConstInt && in.meta.type && in.meta.type->is_fn_handle) in.imm.i = 0;
    };
    if (!compile_blobs_ex(src, natives, blobs, slots, {}, true, forge)) { check(false, "compile R2 indirect fixture"); return false; }
    EmModule mod;
    for (const char* n : names) {
        mod.functions.push_back(ir_record(n, uint32_t(slots[n]), blobs[n]));
        mod.name_table.push_back({n, uint32_t(slots[n])});
    }
    mod.entry_slot = uint32_t(slots["main"]);
    EmLoadPolicy pol = ir_policy(PERM_FFI);
#if REDTEAM_CAN_EXEC
    pol.context_reg_guards = true;
    pol.trap_stub = reinterpret_cast<void*>(&rt_guard_trap);
#endif
    LoadedModule lm; std::string lerr;
    const bool ok = load_em_bytes_ok(mod, lm, lerr, pol);
    check(ok && lm.pages.size() == 8, "module with typed fn handles loads");
    if (!ok) { std::printf("    err: %s\n", lerr.c_str()); return false; }
    // call2's sites are fn(i64,i64)->i64: add (exact) and neg (bare-fn scalar
    // class) stay callable; rd (slice param) and the handle-taking/slice
    // functions do not. calls' site is fn(i64[])->i64: only rd.
    size_t li_call2 = SIZE_MAX, li_calls = SIZE_MAX;
    {
        // the per-function lists are created in function order for functions
        // with indirect sites: call2 first, then calls
        if (lm.indirect_allowlists.size() == 2) { li_call2 = 0; li_calls = 1; }
    }
    check(li_call2 != SIZE_MAX, "two per-function indirect allowlists (call2, calls)");
    if (li_call2 != SIZE_MAX) {
        auto bit = [&](size_t li, const char* n) {
            const uint32_t s = uint32_t(slots[n]);
            return (lm.indirect_allowlists[li][s / 8] >> (s % 8)) & 1u;
        };
        check(bit(li_call2, "add") && bit(li_call2, "neg") && !bit(li_call2, "rd") &&
              !bit(li_call2, "call2") && !bit(li_call2, "calls"),
              "call2 (fn(i64,i64)->i64 site): add + neg allowed; rd / handle-taking fns not");
        check(bit(li_calls, "rd") && !bit(li_calls, "add") && !bit(li_calls, "neg"),
              "calls (fn(i64[])->i64 site): only rd allowed");
    }
#if REDTEAM_CAN_EXEC
    {
        static context_t ctx;
        ctx.budget_remaining = 1000000; ctx.max_call_depth = 64; ctx.call_depth = 0; ctx.catch_depth = 0;
        ctx.last_trap = TrapReason::None; ctx.has_checkpoint = true;
        static volatile int64_t got = 0;
        static volatile bool trapped = false;
        trapped = false; got = 0;
        if (EMBER_SETJMP(ctx.checkpoint)) {
            trapped = true;
        } else {
            got = ember_call_i64_i64(lm.entry_by_name("main"), &ctx, 40, 2);
        }
        ctx.has_checkpoint = false;
        check(!trapped && got == 42, "(honest) main(40, 2) == 42 through call2(&add, ...)");
        ctx.reset_for_call(); ctx.budget_remaining = 1000000; ctx.max_call_depth = 64; ctx.has_checkpoint = true;
        trapped = false; got = 0;
        if (EMBER_SETJMP(ctx.checkpoint)) {
            trapped = true;
        } else {
            got = ember_call_i64_i64(lm.entry_by_name("main_forge"), &ctx,
                                     int64_t(intptr_t(&r2_host_secret)), 1);
        }
        ctx.has_checkpoint = false;
        check(trapped && ctx.last_trap == TrapReason::BadCallTarget,
              "forged handle rd reached through a fn(i64,i64) site -> BadCallTarget trap (no host read)");
        if (!trapped) std::printf("    returned 0x%llx (%s)\n", (unsigned long long)got,
                                  got == r2_host_secret ? "ARBITRARY READ" : "?");
        GuardRun c = run_guarded(lm.entry_by_name("main_s"), 0, 1000000, 64);
        check(!c.trapped && c.value == 7, "(honest) main_s() == 7 through calls(&rd, s)");
    }
#endif
    return true;
}

// CX-20 / B-L9: CallIndirect allowlists are bucketed by structural signature
// class with ONE bitmap per distinct site class (baked per CallIndirect site).
// Functions with multiple indirect sites of different signatures (`both`)
// validate each site against its own class instead of ANDing all sites in the
// function together: honest calls to `both(&add, &rd, s)` succeed while forged
// wrong-signature targets at either site still trap BadCallTarget.
static bool test_cx20_allowlist_classes() {
    std::printf("CX-20 / B-L9: per-site-class CallIndirect allowlists\n");
    const std::string src =
        "fn rd(s: i64[]) -> i64 { return s[0]; }\n"
        "fn add(a: i64, b: i64) -> i64 { return a + b; }\n"
        "fn neg(a: i64) -> i64 { return 0 - a; }\n"
        "fn call2(f: fn(i64, i64) -> i64, a: i64, b: i64) -> i64 { return f(a, b); }\n"
        "fn call2b(g: fn(i64, i64) -> i64, x: i64) -> i64 { return g(x, x) + g(1, x); }\n"
        "fn calls(f: fn(i64[]) -> i64, s: i64[]) -> i64 { return f(s); }\n"
        "fn both(f: fn(i64, i64) -> i64, h: fn(i64[]) -> i64, s: i64[]) -> i64 { return f(1, 2) + h(s); }\n"
        "fn main(a: i64, b: i64) -> i64 { return call2(&add, a, b) + call2b(&add, a); }\n"
        "fn run_both() -> i64 { let arr: i64[2] = [10, 20]; let s: i64[] = arr[..]; return both(&add, &rd, s); }\n"
        "fn forge_both_first() -> i64 { let arr: i64[2] = [10, 20]; let s: i64[] = arr[..]; return both(&add, &rd, s); }\n"
        "fn forge_both_second() -> i64 { let arr: i64[2] = [10, 20]; let s: i64[] = arr[..]; return both(&add, &rd, s); }\n";
    const char* names[] = {"rd", "add", "neg", "call2", "call2b", "calls", "both",
                           "main", "run_both", "forge_both_first", "forge_both_second"};
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    // Forge wrong-signature handles into each site of `both` (rd is slot 0, add is slot 1).
    auto forge = [](ThinFunction& thf) {
        if (thf.name == "forge_both_first") {
            for (auto& b : thf.blocks)
                for (auto& in : b.instrs)
                    if (in.op == ThinOp::ConstInt && in.meta.type && in.meta.type->is_fn_handle && in.imm.i == 1) {
                        in.imm.i = 0;  // replace &add with &rd at f's position
                        return;
                    }
        } else if (thf.name == "forge_both_second") {
            for (auto& b : thf.blocks)
                for (auto& in : b.instrs)
                    if (in.op == ThinOp::ConstInt && in.meta.type && in.meta.type->is_fn_handle && in.imm.i == 0) {
                        in.imm.i = 1;  // replace &rd with &add at h's position
                        return;
                    }
        }
    };
    if (!compile_blobs_ex(src, natives, blobs, slots, {}, true, forge)) { check(false, "compile CX-20 fixture"); return false; }
    EmModule mod;
    for (const char* n : names) {
        mod.functions.push_back(ir_record(n, uint32_t(slots[n]), blobs[n]));
        mod.name_table.push_back({n, uint32_t(slots[n])});
    }
    mod.entry_slot = uint32_t(slots["main"]);
    EmLoadPolicy pol = ir_policy(PERM_FFI);
#if REDTEAM_CAN_EXEC
    pol.context_reg_guards = true;
    pol.trap_stub = reinterpret_cast<void*>(&rt_guard_trap);
#endif
    LoadedModule lm; std::string lerr;
    const bool ok = load_em_bytes_ok(mod, lm, lerr, pol);
    check(ok, "CX-20 fixture loads");
    if (!ok) { std::printf("    err: %s\n", lerr.c_str()); return false; }
    // Two distinct site classes: fn(i64,i64)->i64 (call2, call2b, both site 1)
    // and fn(i64[])->i64 (calls, both site 2). Created in first-seen order.
    check(lm.indirect_allowlists.size() == 2,
          "one bitmap per distinct site class: 2 bitmaps shared across 4 functions");
    if (lm.indirect_allowlists.size() != 2) return false;
    auto bit = [&](size_t li, const char* n) {
        const uint32_t sl = uint32_t(slots[n]);
        return (lm.indirect_allowlists[li][sl / 8] >> (sl % 8)) & 1u;
    };
    check(bit(0, "add") && bit(0, "neg") && !bit(0, "rd") && !bit(0, "call2") && !bit(0, "both"),
          "fn(i64,i64)->i64 sites: add (exact) + neg (scalar class) allowed; rd / handle-taking fns not");
    check(bit(1, "rd") && !bit(1, "add") && !bit(1, "neg") && !bit(1, "calls"),
          "fn(i64[])->i64 site: only rd allowed");
#if REDTEAM_CAN_EXEC
    {
        GuardRun ok_run = run_guarded(lm.entry_by_name("run_both"), 0, 1000000, 64);
        check(!ok_run.trapped && ok_run.value == 13,
              "(B-L9) two-signature function both(&add, &rd, [10, 20]) succeeds and returns 13");
        if (ok_run.trapped || ok_run.value != 13)
            std::printf("    trapped=%d reason=%d val=%lld\n",
                        int(ok_run.trapped), int(ok_run.reason), (long long)ok_run.value);
        GuardRun bad1 = run_guarded(lm.entry_by_name("forge_both_first"), 0, 1000000, 64);
        check(bad1.trapped && bad1.reason == TrapReason::BadCallTarget,
              "(B-L9) forged &rd at both's fn(i64,i64)->i64 site still traps BadCallTarget");
        GuardRun bad2 = run_guarded(lm.entry_by_name("forge_both_second"), 0, 1000000, 64);
        check(bad2.trapped && bad2.reason == TrapReason::BadCallTarget,
              "(B-L9) forged &add at both's fn(i64[])->i64 site still traps BadCallTarget");
    }
#endif
    return true;
}

// R5 (K2-LOADER-HONEST-REJECT b): IndexAddr's meta.width is an element
// STRIDE; the deserializer only accepted 0/1/2/4/8, so honest IR indexing an
// array of slices or of 12/16-byte structs failed to load. A GLOBAL array of
// slices stays refused: its element headers are absolute pointers a loaded
// image cannot carry (an image-forged element was an arbitrary read).
static bool test_r5_index_stride() {
    std::printf("R5: IndexAddr element strides beyond 8 bytes\n");
    const std::string src =
        "struct T { a: i32; b: i32; c: i32; }\n"
        "struct P { x: i64; y: i64; }\n"
        "fn t12(k: i64) -> i64 { let arr: T[3] = [T { a: 1, b: 4, c: 0 }, T { a: 2, b: 5, c: 0 }, T { a: 3, b: 6, c: 0 }]; return arr[k].b as i64; }\n"
        "fn p16(k: i64) -> i64 { let arr: P[3] = [P { x: 1, y: 7 }, P { x: 2, y: 8 }, P { x: 3, y: 9 }]; return arr[k].y; }\n"
        "fn s16(k: i64) -> i64 { let a: i64[2] = [1, 2]; let b: i64[2] = [3, 4]; let ss: i64[][2] = [a[..], b[..]]; return ss[1][k]; }\n";
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    if (!compile_blobs_ex(src, natives, blobs, slots, {}, false)) { check(false, "compile R5 fixture"); return false; }
    for (const char* n : {"t12", "p16", "s16"}) {
        EmModule mod;
        mod.functions.push_back(ir_record(n, 0, blobs[n]));
        mod.entry_slot = 0; mod.name_table = {{n, 0u}};
        LoadedModule lm; std::string lerr;
        const bool ok = load_em_bytes_ok(mod, lm, lerr, ir_policy(PERM_FFI));
        std::string what = std::string("(honest) ") + n + " (stride > 8) loads";
        check(ok && lm.pages.size() == 1, what.c_str());
        if (!ok) { std::printf("    err: %s\n", lerr.c_str()); continue; }
#if REDTEAM_CAN_EXEC
        const int64_t want = std::string(n) == "t12" ? 5 : std::string(n) == "p16" ? 8 : 4;
        what = std::string("(honest) ") + n + "(1) == " + std::to_string(want);
        check(rt_call1(lm.entry_by_name(n), 1) == want, what.c_str());
#endif
    }
    {
        const std::string gsrc =
            "struct W { sl: i64[][2]; }\n"
            "fn zw() -> W { let r: W; return r; }\n"
            "global gw: W = zw();\n"
            "global gsl: i64[][2] = gw.sl;\n"
            "fn rd(k: i64) -> i64 { return gsl[1][k]; }\n";
        std::unordered_map<std::string, std::vector<uint8_t>> gb;
        std::unordered_map<std::string, int> gs;
        if (!compile_blobs_ex(gsrc, natives, gb, gs, {{"gw", 0}, {"gsl", 32}}, false)) { check(false, "compile R5 global fixture"); return false; }
        EmModule mod;
        mod.functions.push_back(ir_record("rd", 0, gb["rd"]));
        mod.entry_slot = 0; mod.name_table = {{"rd", 0u}};
        mod.globals.assign(64, 0);
        put_u64(mod.globals, 48, uint64_t(uintptr_t(&r2_host_secret)));  // gsl[1] = {&secret, 1}
        put_u64(mod.globals, 56, 1);
        LoadedModule lm; std::string lerr;
        const bool ok = load_em_bytes_ok(mod, lm, lerr, ir_policy(PERM_FFI));
        check(!ok && lm.pages.empty() && lerr.find("global array of slices") != std::string::npos,
              "global array of slices with an image-forged element header -> rejected");
        if (ok || lerr.find("global array of slices") == std::string::npos) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
    }
    return true;
}

// R11 (F190): the x86-64 emitters generate Win64-convention code even on a
// SysV host; the .em target-ABI hash must not claim `cc=sysv-x64` for it.
static bool test_r11_abi_stamp() {
    std::printf("R11: target-ABI hash stamps Linux x64 as sysv-x64/x64-v2 (distinct from x64-v1)\n");
#if defined(__linux__) && defined(__x86_64__)
    const uint32_t old_v1 = static_cast<uint32_t>(em_fnv1a64(
        "arch=x86_64;ptr=64;os=linux;cc=sysv-x64;code=x64-v1;type=ember-type-v1;reloc=em-v2"));
    const uint32_t sysv_v2 = static_cast<uint32_t>(em_fnv1a64(
        "arch=x86_64;ptr=64;os=linux;cc=sysv-x64;code=x64-v2;type=ember-type-v1;reloc=em-v2"));
    check(EM_TARGET_ABI_HASH != old_v1 && EM_TARGET_ABI_HASH == sysv_v2,
          "Linux x86-64 SysV JIT stamps cc=sysv-x64;code=x64-v2 (distinct from x64-v1)");
#elif !defined(_WIN32) && defined(__x86_64__)
#if defined(__APPLE__)
#define R11_OS "os=darwin;"
#else
#define R11_OS "os=unknown;"
#endif
    const uint32_t sysv = static_cast<uint32_t>(em_fnv1a64(
        "arch=x86_64;ptr=64;" R11_OS "cc=sysv-x64;code=x64-v1;type=ember-type-v1;reloc=em-v2"));
    const uint32_t honest = static_cast<uint32_t>(em_fnv1a64(
        "arch=x86_64;ptr=64;" R11_OS "cc=unsupported-win64-on-sysv;code=x64-v1;type=ember-type-v1;reloc=em-v2"));
#undef R11_OS
    check(EM_TARGET_ABI_HASH != sysv && EM_TARGET_ABI_HASH == honest,
          "Non-Linux SysV x86-64 build stamps cc=unsupported-win64-on-sysv (not cc=sysv-x64)");
#elif defined(__aarch64__) && (defined(__linux__) || defined(__APPLE__))
    // ARM64 emits one AAPCS64 code shape on every OS; only `os=` differs, so
    // a Darwin .em is refused on Linux (and vice versa) by the ABI hash.
    const uint32_t linux_a64 = static_cast<uint32_t>(em_fnv1a64(
        "arch=arm64;ptr=64;os=linux;cc=aapcs64;code=arm64-v1;type=ember-type-v1;reloc=em-v2"));
    const uint32_t darwin_a64 = static_cast<uint32_t>(em_fnv1a64(
        "arch=arm64;ptr=64;os=darwin;cc=aapcs64;code=arm64-v1;type=ember-type-v1;reloc=em-v2"));
#if defined(__linux__)
    check(EM_TARGET_ABI_HASH == linux_a64 && EM_TARGET_ABI_HASH != darwin_a64,
          "Linux AArch64 stamps os=linux;cc=aapcs64;code=arm64-v1 (distinct from Darwin)");
#else
    check(EM_TARGET_ABI_HASH == darwin_a64 && EM_TARGET_ABI_HASH != linux_a64,
          "Darwin AArch64 stamps os=darwin;cc=aapcs64;code=arm64-v1 (distinct from Linux)");
#endif
#else
    check(true, "(not a SysV x86-64 build: stamp unchanged)");
#endif
    return true;
}

// ═══════════════════════════════════════════════════════════════════════════
// Round 2 (group `loader`): RC42, RC59, TC71, TC72.
// ═══════════════════════════════════════════════════════════════════════════

// RC42 (K2-STOREGLOBAL-NULLTYPE): loaded IR must type every StoreGlobal. An
// untyped store's width and slice rebase were inferred from the source VReg;
// the validator admitted it with a 16-byte span (an untyped scalar store then
// loaded, an untyped slice store was left to the emitters' own refusal, and
// the interpreter stores word0 absolute). Now the validator refuses both
// before any executable page.
static bool test_rc42_untyped_store_global() {
    std::printf("RC42: an untyped StoreGlobal in loaded IR is rejected by the validator\n");
    const std::string src =
        "global s: i64[] = [10, 20, 30];\n"
        "global g: i64 = 5;\n"
        "fn sw(k: i64) -> i64 { s = s; return s[k]; }\n"
        "fn st() -> i64 { g = g + 2; return g; }\n";
    // Layout: s header at 0 (16 bytes), its backing at 16 (3 x i64), g at 40.
    std::vector<uint8_t> img(48, 0);
    put_u64(img, 0, 16); put_u64(img, 8, 3);
    put_u64(img, 16, 10); put_u64(img, 24, 20); put_u64(img, 32, 30);
    put_u64(img, 40, 5);
    auto build = [&](const std::string& fname, bool strip, EmModule& mod, int& stripped) -> bool {
        stripped = 0;
        std::unordered_map<std::string, NativeSig> natives;
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        auto mut = [&](ThinFunction& thf) {
            if (!strip || thf.name != fname) return;
            for (auto& b : thf.blocks)
                for (auto& in : b.instrs)
                    if (in.op == ThinOp::StoreGlobal && in.meta.type) { in.meta.type = nullptr; ++stripped; }
        };
        if (!compile_blobs_ex(src, natives, blobs, slots, {{"s", 0}, {"g", 40}}, false, mut)) return false;
        mod.functions.push_back(ir_record(fname, 0, blobs[fname]));
        mod.entry_slot = 0;
        mod.name_table = {{fname, 0}};
        mod.globals = img;
        return true;
    };
    for (const char* fname : {"sw", "st"}) {
        EmModule mod; int stripped = 0;
        bool built = build(fname, false, mod, stripped);
        LoadedModule lm; std::string lerr;
        bool ok = built && load_v5_with_globals(mod, lm, lerr);
        std::string what = std::string("(control) typed StoreGlobal in ") + fname + " loads";
        check(ok && lm.pages.size() == 1, what.c_str());
        if (!ok) std::printf("    err: %s\n", lerr.c_str());
#if REDTEAM_CAN_EXEC
        if (ok && std::string(fname) == "sw")
            check(rt_call1(lm.entry_by_name("sw"), 1) == 20, "(control) sw(1) == 20 after s = s");
        if (ok && std::string(fname) == "st")
            check(rt_call0(lm.entry_by_name("st")) == 7, "(control) st() == 7 (g = 5 + 2)");
#endif
    }
    struct Case { const char* fname; const char* what; };
    const Case cases[] = {
        {"sw", "slice StoreGlobal with meta.type stripped -> rejected by the validator"},
        {"st", "i64 StoreGlobal with meta.type stripped -> rejected (it used to load)"},
    };
    for (const auto& c : cases) {
        EmModule mod; int stripped = 0;
        bool built = build(c.fname, true, mod, stripped);
        LoadedModule lm; std::string lerr;
        bool ok = built && load_v5_with_globals(mod, lm, lerr);
        bool good = built && stripped > 0 && !ok && lm.pages.empty() &&
                    lerr.find("thin_ir_ser: validate: StoreGlobal with no meta.type") != std::string::npos;
        check(good, c.what);
        if (!good) std::printf("    built=%d stripped=%d ok=%d err: %s\n", int(built), stripped, int(ok), lerr.c_str());
    }
    return true;
}

// RC59 / R8 (K5): EmSignature has no coroutine flag, so a host that checks
// only signatures_by_slot ran a coroutine body as its entry (--load-em of a
// yielding `fn main() -> i64` returned 9 instead of refusing; the JIT path
// refuses it). The loader now marks every slot whose IR calls the
// coroutine-yield native, and entry() / entry_by_name() /
// resolve_entry_by_name() never return one.
static int64_t rc59_yield_stub(int64_t) { return 0; }
static bool test_rc59_coroutine_entry() {
    std::printf("RC59: a coroutine body is never a loaded module's host entry\n");
    const std::string src =
        "fn gen(n: i64) -> i64 { yield n; return n + 1; }\n"
        "fn main() -> i64 { yield 5; return 9; }\n"
        "fn plain() -> i64 { return 3; }\n";
    std::unordered_map<std::string, NativeSig> natives;
    {
        NativeSig y;
        y.name = "__ember_coro_yield";
        y.fn_ptr = reinterpret_cast<void*>(&rc59_yield_stub);
        y.ret = make_prim(Prim::I64);
        y.params = {make_prim(Prim::I64)};
        natives["__ember_coro_yield"] = y;
    }
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    if (!compile_blobs(src, natives, blobs, slots)) { check(false, "compile RC59 fixture"); return false; }
    EmModule mod;
    mod.functions.push_back(ir_record("gen", 0, blobs["gen"]));
    mod.functions.push_back(ir_record("main", 1, blobs["main"]));
    mod.functions.push_back(ir_record("plain", 2, blobs["plain"]));
    mod.entry_slot = 1;  // the yielding main, as `ember emit-em` records it
    mod.name_table = {{"gen", 0u}, {"main", 1u}, {"plain", 2u}};
    LoadedModule lm; std::string lerr;
    bool ok = load_v5_bytes(mod, &natives, lm, lerr);
    check(ok && lm.pages.size() == 3, "(control) a module with coroutine bodies still loads");
    if (!ok) { std::printf("    err: %s\n", lerr.c_str()); return false; }
    check(lm.coroutine_body_slots == std::vector<uint32_t>({0u, 1u}),
          "coroutine_body_slots == {gen, main} (the yielding functions only)");
    check(lm.is_coroutine_body(0) && lm.is_coroutine_body(1) && !lm.is_coroutine_body(2),
          "is_coroutine_body: gen/main yes, plain no");
    check(lm.entry() == nullptr, "entry() refuses the recorded entry slot (a coroutine body)");
    check(lm.entry_by_name("main") == nullptr && lm.entry_by_name("gen") == nullptr,
          "entry_by_name refuses coroutine bodies");
    check(lm.resolve_entry_by_name("gen", 0) == nullptr,
          "resolve_entry_by_name refuses coroutine bodies");
    check(lm.entry_by_name("plain") != nullptr && lm.entry_by_name("plain") == lm.dispatch[2],
          "(control) a plain function is still an entry");
    check(lm.dispatch[0] != nullptr && lm.dispatch[1] != nullptr,
          "(control) the bodies stay in the dispatch table (coroutine_start / script calls)");
    // The signature alone would have admitted main as a Void entry.
    check(lm.signatures_by_slot.size() == 3 && lm.signatures_by_slot[1].params.empty(),
          "(context) main's recorded signature is fn() -> i64 (a host signature check passes it)");
#if REDTEAM_CAN_EXEC
    check(rt_call0(lm.entry_by_name("plain")) == 3, "(control) plain() == 3");
#endif
    // Raw-code functions: a coroutine body is recognised by its native binding.
    {
        EmModule raw;
        EmFunctionRecord r;
        r.name = "rawgen"; r.slot_index = 0;
        r.code = std::vector<uint8_t>(16, 0xC3);
        r.signature.ret = make_prim(Prim::I64);
        EmNativeBinding nb;
        nb.offset = 2; nb.name = "__ember_coro_yield";
        nb.signature.ret = make_prim(Prim::I64);
        nb.signature.params = {make_prim(Prim::I64)};
        r.native_bindings.push_back(nb);
        raw.functions.push_back(r);
        raw.entry_slot = 0;
        raw.name_table = {{"rawgen", 0u}};
        std::vector<uint8_t> buf; std::string werr;
        bool wrote = write_em_bytes(raw, buf, &werr);
        LoadedModule rlm; std::string rerr;
        EmLoadPolicy pol{PERM_FFI, true};
        bool rok = wrote && load_em_bytes(buf.data(), buf.size(), rlm, &rerr, nullptr, &natives, nullptr, &pol);
        check(rok && rlm.is_coroutine_body(0) && rlm.entry() == nullptr &&
                  rlm.entry_by_name("rawgen") == nullptr,
              "raw-code body binding the yield native -> coroutine body, no host entry");
        if (!rok) std::printf("    wrote=%d err: %s %s\n", int(wrote), werr.c_str(), rerr.c_str());
    }
    return true;
}

// RX4 (round 3): a synthetic lambda body takes its capture environment as a
// hidden first parameter (`__env`) and dereferences it. entry() /
// entry_by_name() / resolve_entry_by_name() refused coroutine bodies (RC59)
// but still handed a lambda body to a host thunk, which then passes a script
// value (a pipe stage's input, the zeroed x0 of --load-em) as the env
// pointer. The loader now records lambda bodies (IR `__env` first param, or
// the reserved `__lambda_N` name for raw code) and refuses them as host
// entries; the dispatch table and name_table are unchanged, so script calls
// into a lambda body still work.
static bool test_rx4_lambda_entry() {
    std::printf("RX4: a lambda body is never a loaded module's host entry\n");
    // A real lifted lambda (the parser names it __lambda_0; sema gives it the
    // hidden __env param) plus a hand-shaped one: `shaped`'s first param is
    // renamed to __env after lowering (the exact IR a forged module carries).
    // The lambda is a global initializer so that no serialized function holds
    // a lambda-typed value (those are refused by the serializer, FX25(b)).
    const std::string src =
        "global gl: fn(i64) -> i64 = fn(x: i64) -> i64 { return x + 5; };\n"
        "fn shaped(e: i64, x: i64) -> i64 { return x + 1; }\n"
        "fn plain(x: i64) -> i64 { return x * 2; }\n"
        "fn caller() -> i64 { return shaped(0, 41); }\n";
    std::unordered_map<std::string, NativeSig> natives;
    std::unordered_map<std::string, std::vector<uint8_t>> blobs;
    std::unordered_map<std::string, int> slots;
    auto mut = [](ThinFunction& thf) {
        if (thf.name != "shaped") return;
        for (auto& p : thf.frame.params) if (p.ty) { p.name = "__env"; break; }
    };
    if (!compile_blobs(src, natives, blobs, slots, mut)) { check(false, "compile RX4 fixture"); return false; }
    if (!blobs.count("__lambda_0")) { check(false, "RX4 fixture lifts __lambda_0"); return false; }
    // Slots are the test's own (dense 0..3); CallScript slots in `caller`
    // name `shaped` by its source slot, so keep shaped at that index.
    const uint32_t s_shaped = uint32_t(slots["shaped"]);
    const uint32_t s_plain = uint32_t(slots["plain"]);
    const uint32_t s_caller = uint32_t(slots["caller"]);
    const uint32_t s_lam = uint32_t(slots["__lambda_0"]);
    EmModule mod;
    mod.functions.push_back(ir_record("shaped", s_shaped, blobs["shaped"]));
    mod.functions.push_back(ir_record("plain", s_plain, blobs["plain"]));
    mod.functions.push_back(ir_record("caller", s_caller, blobs["caller"]));
    mod.functions.push_back(ir_record("__lambda_0", s_lam, blobs["__lambda_0"]));
    // Also a plain function exported under a reserved lambda name, in the
    // first slot past the compiled functions.
    const uint32_t s_named = uint32_t(slots.size());
    {
        EmFunctionRecord named = ir_record("__lambda_7", s_named, blobs["plain"]);
        named.signature = ir_record("plain", s_plain, blobs["plain"]).signature;
        mod.functions.push_back(named);
    }
    mod.entry_slot = s_lam;   // a recorded entry slot naming a lambda body
    mod.name_table = {{"shaped", s_shaped}, {"plain", s_plain}, {"caller", s_caller},
                      {"__lambda_0", s_lam}, {"__lambda_7", s_named}};
    LoadedModule lm; std::string lerr;
    bool ok = load_v5_bytes(mod, &natives, lm, lerr);
    check(ok && lm.pages.size() == 5, "(control) a module with lambda bodies still loads");
    if (!ok) { std::printf("    err: %s\n", lerr.c_str()); return false; }
    std::vector<uint32_t> want = {s_shaped, s_lam, s_named};
    std::sort(want.begin(), want.end());
    check(lm.lambda_body_slots == want,
          "lambda_body_slots == {shaped (__env param), __lambda_0 (lifted), __lambda_7 (reserved name)}");
    check(lm.is_lambda_body(s_lam) && lm.is_host_entry_refused(s_lam) && !lm.is_lambda_body(s_plain) &&
              !lm.is_coroutine_body(s_lam),
          "is_lambda_body / is_host_entry_refused: lambda bodies yes, plain no (not a coroutine body)");
    check(lm.entry() == nullptr, "entry() refuses a recorded entry slot that is a lambda body");
    check(lm.entry_by_name("__lambda_0") == nullptr && lm.entry_by_name("shaped") == nullptr &&
              lm.entry_by_name("__lambda_7") == nullptr,
          "entry_by_name refuses lambda bodies");
    check(lm.resolve_entry_by_name("__lambda_0", 0) == nullptr &&
              lm.resolve_entry_by_name("shaped", 0) == nullptr,
          "resolve_entry_by_name refuses lambda bodies");
    check(lm.entry_by_name("plain") != nullptr && lm.entry_by_name("plain") == lm.dispatch[s_plain],
          "(control) a plain function is still an entry");
    check(lm.dispatch[s_lam] != nullptr && lm.dispatch[s_shaped] != nullptr,
          "(control) lambda bodies stay in the dispatch table (script calls / fn handles)");
#if REDTEAM_CAN_EXEC
    check(rt_call1(lm.entry_by_name("plain"), 21) == 42, "(control) plain(21) == 42");
    check(rt_call0(lm.entry_by_name("caller")) == 42,
          "(control) a script call into the lambda-shaped body still works (caller() == 42)");
#endif
    // Raw code: only the reserved name identifies a lambda body.
    {
        EmModule raw;
        EmFunctionRecord r;
        r.name = "__lambda_3"; r.slot_index = 0;
        r.code = std::vector<uint8_t>(16, 0xC3);
        r.signature.ret = make_prim(Prim::I64);
        r.signature.params = {make_prim(Prim::I64)};
        raw.functions.push_back(r);
        EmFunctionRecord q = r;
        q.name = "ns::__lambda_12"; q.slot_index = 1;
        raw.functions.push_back(q);
        EmFunctionRecord n = r;
        n.name = "__lambda_x"; n.slot_index = 2;   // not the reserved shape
        raw.functions.push_back(n);
        raw.entry_slot = 0;
        raw.name_table = {{"__lambda_3", 0u}, {"ns::__lambda_12", 1u}, {"__lambda_x", 2u}};
        std::vector<uint8_t> buf; std::string werr;
        bool wrote = write_em_bytes(raw, buf, &werr);
        LoadedModule rlm; std::string rerr;
        EmLoadPolicy pol{PERM_FFI, true};
        bool rok = wrote && load_em_bytes(buf.data(), buf.size(), rlm, &rerr, nullptr, &natives, nullptr, &pol);
        check(rok && rlm.is_lambda_body(0) && rlm.is_lambda_body(1) && !rlm.is_lambda_body(2) &&
                  rlm.entry() == nullptr && rlm.entry_by_name("__lambda_3") == nullptr &&
                  rlm.entry_by_name("ns::__lambda_12") == nullptr &&
                  rlm.entry_by_name("__lambda_x") != nullptr,
              "raw `__lambda_N` / `ns::__lambda_N` -> lambda body, no host entry; `__lambda_x` is not");
        if (!rok) std::printf("    wrote=%d err: %s %s\n", int(wrote), werr.c_str(), rerr.c_str());
    }
    return true;
}

// TC71 (F82 follow-up): ember::ed25519::sign itself is misuse-proof. It used
// to sign whatever it was handed (only write_em_file_signed checked the pair),
// so a stale pub / priv[32..64]-as-pub / NaCl seed||pk buffer leaked the
// private scalar through any other caller. Now it refuses, zeroes `out` and
// returns false; on success the result verifies under pub.
// TC72 (F142): ed25519_sign wipes its secret temporaries. Not observable from
// outside; the RFC 8032 test vector 1 known answer pins that the patched
// sign.c still produces the standard signature.
static bool test_tc71_tc72_checked_sign() {
    std::printf("TC71/TC72: ed25519::sign refuses mismatched / unclamped keys; RFC 8032 KAT\n");
    auto hex = [](const char* h, uint8_t* out, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            unsigned v = 0;
            std::sscanf(h + 2 * i, "%2x", &v);
            out[i] = uint8_t(v);
        }
    };
    // RFC 8032 section 7.1, TEST 1 (empty message).
    std::array<uint8_t, 32> seed{};
    hex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60", seed.data(), 32);
    ed25519::PubKey want_pub{};
    hex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", want_pub.data(), 32);
    ed25519::Sig want_sig{};
    hex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
        want_sig.data(), 64);
    ed25519::PubKey pub{}; ed25519::PrivKey priv{};
    ed25519::keypair_from_seed(seed, pub, priv);
    check(pub == want_pub, "KAT: keypair_from_seed(RFC 8032 TEST 1 seed) -> the RFC public key");
    check(ed25519::key_pair_ok(pub, priv), "key_pair_ok(pub, priv) for an honest pair");
    {
        ed25519::Sig sig{};
        const uint8_t none = 0;
        bool ok = ed25519::sign(&none, 0, pub, priv, sig);
        check(ok && sig == want_sig, "KAT: sign(empty message) == RFC 8032 TEST 1 signature (TC72 wipe kept output)");
        check(ed25519::verify(sig, &none, 0, pub), "KAT: the signature verifies");
        // A signature has one encoding: a scalar half at or above the group order is not accepted.
        static const uint8_t order_l[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                                            0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0,    0x10};
        ed25519::Sig longer = sig;
        unsigned carry = 0;
        for (int i = 0; i < 32; ++i) { carry += unsigned(longer[32 + i]) + order_l[i]; longer[32 + i] = uint8_t(carry); carry >>= 8; }
        check(longer != sig && (longer[63] & 0xE0) == 0, "(setup) the changed scalar half still fits in 253 bits, so only a range check can refuse it");
        check(!ed25519::verify(longer, &none, 0, pub), "a signature whose scalar half is above the group order is refused");
        ed25519::Sig equal_l = sig;
        std::memcpy(equal_l.data() + 32, order_l, 32);
        check(!ed25519::verify(equal_l, &none, 0, pub), "a signature whose scalar half equals the group order is refused");
    }
    const std::string msg = "ember .em payload";
    const uint8_t* m = reinterpret_cast<const uint8_t*>(msg.data());
    auto expect_refused = [&](const ed25519::PubKey& p, const ed25519::PrivKey& k, const char* what) {
        ed25519::Sig sig;
        sig.fill(0xAB);
        bool ok = ed25519::sign(m, msg.size(), p, k, sig);
        bool zero = true;
        for (uint8_t b : sig) zero = zero && b == 0;
        check(!ok && zero && !ed25519::key_pair_ok(p, k), what);
        if (ok || !zero) std::printf("    ok=%d out_zeroed=%d\n", int(ok), int(zero));
    };
    {
        ed25519::PubKey stale = pub; stale[5] ^= 0x10;
        expect_refused(stale, priv, "sign under a stale pub (one bit off) -> false, out zeroed");
    }
    {
        ed25519::PubKey nonce_prefix{};
        std::memcpy(nonce_prefix.data(), priv.data() + 32, 32);
        expect_refused(nonce_prefix, priv, "sign with pub = priv[32..64] -> false, out zeroed");
    }
    {
        ed25519::PrivKey nacl{};
        std::memcpy(nacl.data(), seed.data(), 32);
        std::memcpy(nacl.data() + 32, pub.data(), 32);
        expect_refused(pub, nacl, "sign with a NaCl seed||pk buffer as priv -> false, out zeroed");
    }
    {
        // Unclamped scalars, each paired with ITS OWN ge_scalarmult_base
        // output, so only the clamp rule can refuse them.
        auto own_pub = [](const ed25519::PrivKey& k) {
            ge_p3 a;
            ge_scalarmult_base(&a, k.data());
            ed25519::PubKey p{};
            ge_p3_tobytes(p.data(), &a);
            return p;
        };
        ed25519::PrivKey low = priv; low[0] |= 0x01;          // (priv[0] & 7) != 0
        expect_refused(own_pub(low), low, "sign with priv[0] & 7 != 0 (unclamped, own [s]B) -> false, out zeroed");
        ed25519::PrivKey high = priv; high[31] |= 0x80;       // top bit set
        expect_refused(own_pub(high), high, "sign with priv[31] & 0x80 set (unclamped, own [s]B) -> false, out zeroed");
        ed25519::PrivKey nobit = priv; nobit[31] &= uint8_t(~0x40u);  // bit 254 clear
        expect_refused(own_pub(nobit), nobit, "sign with priv[31] & 0x40 clear (unclamped, own [s]B) -> false, out zeroed");
        check(own_pub(priv) == pub, "(control) own_pub(priv) == pub for the clamped key");
    }
    {
        // A second honest pair signs and verifies (the check is not KAT-specific).
        ed25519::PubKey p2{}; ed25519::PrivKey k2{};
        ed25519::keypair_from_seed(seed_of(9), p2, k2);
        ed25519::Sig sig{};
        bool ok = ed25519::sign(m, msg.size(), p2, k2, sig);
        check(ok && ed25519::verify(sig, m, msg.size(), p2), "(control) a second honest pair signs + verifies");
        check(!ed25519::verify(sig, m, msg.size(), pub), "(control) ... and does not verify under another key");
    }
    return true;
}

// B-L11: compiler-internal `__ember_*` natives (such as `__ember_gc_alloc_env`
// and `__ember_gc_write_barrier`) rely on compiler/emitter invariants like GC
// frame-root maps that loaded .em modules do not establish. A crafted v5 .em
// calling `__ember_gc_alloc_env` against a host with ext_gc registered and an
// attached context received unpinned GC heap pointers that were freed on the
// next collection while still live. Reject `__ember_*` natives at load time
// except `__ember_coro_yield` (the legitimate lowering of `yield`).
static int64_t bl11_stub1(int64_t x) { return x + 1; }
static int64_t bl11_stub0() { return 7; }
static int64_t bl11_stub2(int64_t a, int64_t b) { return a + b; }
// What a function hands on has to be proven where it is handed on (thin_ir_memory.cpp): each case is accepted as the compiler
// wrote it and refused with one thing changed. tests/em_memory looks for cases nobody thought of.
static bool test_memory_hand_over() {
    std::printf("Memory check: what a function hands on\n");
    std::unordered_map<std::string, NativeSig> natives;
    Type fn_type = make_prim(Prim::I64);
    fn_type.is_fn_handle = true;
    Type bytes;
    bytes.is_slice = true;
    bytes.elem = std::make_shared<Type>(make_prim(Prim::U8));
    auto add_native = [&](const char* name, void* fn, std::vector<Type> params, bool reads_only) {
        NativeSig ns;
        ns.name = name; ns.fn_ptr = fn; ns.ret = make_prim(Prim::I64); ns.params = std::move(params); ns.slice_readonly = reads_only;
        natives[name] = ns;
    };
    add_native("host_calls", reinterpret_cast<void*>(&bl11_stub1), {fn_type}, false);
    add_native("host_reads", reinterpret_cast<void*>(&bl11_stub2), {bytes}, true);
    add_native("host_fills", reinterpret_cast<void*>(&bl11_stub2), {bytes}, true);      // marked as the list natives are: it writes
    natives["host_fills"].slice_written = true;
    add_native("host_names", reinterpret_cast<void*>(&bl11_stub2), {bytes}, false);     // makes a string of bytes it may change
    natives["host_names"].ret.struct_name = "string";
    auto const_before = [](ThinFunction& f, size_t b, size_t i, VReg v, int64_t n) {
        ThinInstr c;
        c.op = ThinOp::ConstInt; c.dst = v; c.imm.i = n; c.meta.type = &type_i64(); c.meta.width = 8;
        f.blocks[b].instrs.insert(f.blocks[b].instrs.begin() + long(i), c);
    };
    // the k-th argument of the first call `op` in `fn` becomes the number n
    auto number_for = [&](const char* fn, ThinOp op, size_t k, int64_t n) {
        return [=](ThinFunction& f) {
            if (f.name != fn) return;
            for (size_t b = 0; b < f.blocks.size(); ++b) for (size_t i = 0; i < f.blocks[b].instrs.size(); ++i) {
                const ThinInstr& in = f.blocks[b].instrs[i];
                if (in.op != op) continue;
                const_before(f, b, i, in.args[k], n);
                return;
            }
        };
    };
    // the literal itself and not a copy of it goes to the native `name`
    static Type string_type;
    string_type = make_prim(Prim::I64);
    string_type.struct_name = "string";
    auto literal_to = [](const char* name) {
        return [=](ThinFunction& f) {
            for (auto& b : f.blocks) for (auto& in : b.instrs) {
                if (in.op == ThinOp::StringDecrypt) { in.op = ThinOp::ConstStringRef; in.meta.data_temp_off = 0; in.imm.i = 0; }
                if (in.op != ThinOp::CallNative || in.meta.native_name != "host_reads") continue;
                in.meta.native_name = name;
                if (std::string(name) == "host_names") in.ret_type = in.meta.type = &string_type;
            }
        };
    };
    // the first number in main is given another type, or another width where it is stored
    static Type slice_type;
    slice_type = bytes;
    auto typed_as_slice = [](ThinFunction& f) {
        if (f.name != "main") return;
        for (auto& b : f.blocks) for (auto& in : b.instrs) if (in.op == ThinOp::ConstInt) { in.meta.type = &slice_type; return; }
    };
    // `plain` loads its number with the type of an array, or of a handle of four bytes
    static Type array_type, narrow_handle;
    array_type = make_prim(Prim::Void);
    array_type.array_len = 2;
    array_type.elem = std::make_shared<Type>(make_prim(Prim::I64));
    narrow_handle = make_prim(Prim::I32);
    narrow_handle.struct_name = "string";
    auto loaded_as = [](const Type* t) {
        return [=](ThinFunction& f) {
            if (f.name != "plain") return;
            for (auto& b : f.blocks) for (auto& in : b.instrs) if (in.op == ThinOp::LoadFrame && in.src1 == 0) { in.meta.type = t; return; }
        };
    };
    // the index 2 in `pick` is made on both ways to the block that uses it: in one place, in two, or on one of them as the first of two words
    auto made_before = [](int how) {
        return [=](ThinFunction& f) {
            if (f.name != "pick") return;
            for (auto& b : f.blocks) for (size_t i = 0; i < b.instrs.size(); ++i) {
                const ThinInstr c = b.instrs[i];
                if (c.op != ThinOp::ConstInt || c.imm.i != 2) continue;
                b.instrs.erase(b.instrs.begin() + long(i));
                const int32_t size = f.frame.frame_size;
                f.frame.frame_size += 32;
                int n = 0;
                for (auto& from : f.blocks) {
                    if (from.term.kind != TermKind::Jmp || from.term.target != b.id) continue;
                    from.instrs.push_back(c);
                    from.instrs.back().meta.frame_off = -size - 8 - (how == 1 ? 8 * n : 0);
                    if (how == 2 && n == 0) {
                        ThinInstr two;
                        two.op = ThinOp::LoadFrame; two.dst = c.dst; two.meta.type = &slice_type; two.meta.width = 8; two.meta.frame_off = -size - 32;
                        from.instrs.insert(from.instrs.end() - 1, two);
                    }
                    ++n;
                }
                return;
            }
        };
    };
    // a number is stored over the place where the literal in main left its slice, or beside it
    auto store_at_literal = [](bool over) {
        return [=](ThinFunction& f) {
            if (f.name != "main") return;
            VReg top = 0;
            for (auto& b : f.blocks) for (auto& in : b.instrs) top = std::max({top, in.dst, in.src1, in.src2});
            for (auto& b : f.blocks) for (size_t i = 0; i < b.instrs.size(); ++i) {
                if (b.instrs[i].op != ThinOp::StringDecrypt) continue;
                ThinInstr n, st;
                n.op = ThinOp::ConstInt; n.dst = top + 8; n.imm.i = 5; n.meta.type = &type_i64(); n.meta.width = 8;
                st.op = ThinOp::StoreFrame; st.src1 = n.dst; st.meta.type = &type_i64(); st.meta.width = 8;
                st.meta.frame_off = over ? b.instrs[i].meta.frame_off : -f.frame.frame_size - 8;
                f.frame.frame_size += 16;
                b.instrs.insert(b.instrs.begin() + long(i) + 1, {n, st});
                return;
            }
        };
    };
    // the register before the index 2 in `pick` gets a number, in the place where the index lies or beside it
    auto number_at_index = [](bool over) {
        return [=](ThinFunction& f) {
            if (f.name != "pick") return;
            for (auto& b : f.blocks) for (size_t i = 0; i < b.instrs.size(); ++i) {
                if (b.instrs[i].op != ThinOp::ConstInt || b.instrs[i].imm.i != 2) continue;
                ThinInstr n = b.instrs[i];
                n.dst -= 1; n.imm.i = 1000;
                if (!over) { n.meta.frame_off = -f.frame.frame_size - 8; }
                f.frame.frame_size += 16;
                b.instrs.insert(b.instrs.begin() + long(i) + 1, n);
                return;
            }
        };
    };
    // the slice main hands to `first` gets its length from another register
    auto other_length = [](int64_t n) {
        return [=](ThinFunction& f) {
            if (f.name != "main") return;
            VReg top = 0;
            for (auto& b : f.blocks) for (auto& in : b.instrs) { top = std::max({top, in.dst, in.src1, in.src2}); for (VReg v : in.args) top = std::max(top, v); }
            for (auto& b : f.blocks) for (size_t i = 0; i < b.instrs.size(); ++i) {
                if (b.instrs[i].op != ThinOp::CallScript || b.instrs[i].args.size() != 2) continue;
                ThinInstr c;
                c.op = ThinOp::ConstInt; c.dst = top + 8; c.imm.i = n; c.meta.type = &type_i64(); c.meta.width = 8;
                b.instrs[i].args[1] = c.dst;
                b.instrs.insert(b.instrs.begin() + long(i), c);
                return;
            }
        };
    };
    auto compared_length = [](ThinFunction& f) {
        if (f.name != "main") return;
        for (auto& b : f.blocks) for (size_t i = 0; i < b.instrs.size(); ++i) {
            if (b.instrs[i].op != ThinOp::CallScript || b.instrs[i].args.size() != 2) continue;
            ThinInstr c;
            c.op = ThinOp::Cmp; c.dst = b.instrs[i].args[1]; c.meta.type = &type_i64(); c.meta.width = 8;
            b.instrs.insert(b.instrs.begin() + long(i), c);
            return;
        }
    };
    auto numbers_as_slice = [](ThinFunction& f) {
        if (f.name != "pick") return;
        auto& I = f.blocks[0].instrs;
        for (size_t i = 0; i < I.size(); ++i) {
            if (I[i].op != ThinOp::ConstInt) continue;
            f.frame.frame_size += 16;
            ThinInstr c;
            c.op = ThinOp::StoreFrame; c.src1 = I[i].dst; c.meta.type = &slice_type; c.meta.width = 8; c.meta.frame_off = -f.frame.frame_size;
            I.push_back(c);
            return;
        }
    };
    auto literal_as_string = [](ThinFunction& f) {
        for (auto& b : f.blocks) for (auto& in : b.instrs) if (in.op == ThinOp::StringDecrypt) in.meta.type = &string_type;
    };
    auto blocks_changed = [](ThinFunction& f) { if (f.name == "pick" && f.blocks.size() > 2) std::swap(f.blocks[1], f.blocks[2]); };
    // the address of a[2] in `pick` moves by so many words; the load behind it, and its index, get another width
    auto address_moved = [](int words) {
        return [=](ThinFunction& f) {
            if (f.name != "pick") return;
            for (auto& b : f.blocks) for (size_t i = 0; i < b.instrs.size(); ++i) {
                if (b.instrs[i].op != ThinOp::IndexAddr) continue;
                ThinInstr c;
                c.op = ThinOp::Add; c.dst = c.src1 = b.instrs[i].dst; c.imm.i = words * 8; c.meta.type = &type_i64(); c.meta.width = 8;
                b.instrs.insert(b.instrs.begin() + long(i) + 1, c);
                return;
            }
        };
    };
    auto behind_address = [](int width, int step) {
        return [=](ThinFunction& f) {
            if (f.name != "pick") return;
            for (auto& b : f.blocks) for (auto& in : b.instrs) {
                if (in.op == ThinOp::IndexAddr) in.meta.width = step;
                if (in.op == ThinOp::LoadFrame && in.src1 != 0) in.meta.width = width;
            }
        };
    };
    auto untyped_cast = [](ThinFunction& f) {
        if (f.name != "plain") return;
        ThinInstr c;
        c.op = ThinOp::Cast;
        f.blocks[0].instrs.insert(f.blocks[0].instrs.begin() + 1, c);
    };
    auto stored_narrow = [](ThinFunction& f) {
        if (f.name != "main") return;
        for (auto& b : f.blocks) for (auto& in : b.instrs)
            if (in.op == ThinOp::StoreFrame && in.src2 == 0 && in.meta.type && !in.meta.type->is_slice) { in.meta.field_off = 8; in.meta.width = 1; return; }
    };
    auto returned = [&](ThinFunction& f) {
        if (f.name != "tail") return;
        for (size_t b = 0; b < f.blocks.size(); ++b)
            if (f.blocks[b].term.kind == TermKind::Return) { const_before(f, b, f.blocks[b].instrs.size(), f.blocks[b].term.ret + 1, 1000); return; }
    };
    const std::string src =
        "fn plain(x: i64) -> i64 { return x; }\n"
        "fn first(s: i64[]) -> i64 { return s.len > 0 ? s[0] : 0; }\n"
        "fn tail(s: i64[]) -> i64[] { return s[1..]; }\n"
        "fn main() -> i64 { let a: i64[3] = [7, 8, 9]; return first(tail(a[..])) + host_calls(&plain) + host_reads(\"abc\") + pick(a[0]); }\n"
        "fn pick(c: i64) -> i64 { let a: i64[3] = [7, 8, 9]; let mut r: i64 = 0; if (c > 0) { r = 1; } else { r = 3; } return a[2] + r; }\n";
    struct Case { const char* what; std::function<void(ThinFunction&)> change; bool loads; };
    const Case cases[] = {
        {"(control) the module as it was compiled loads", nullptr, true},
        {"a slice argument with another pointer is refused", number_for("main", ThinOp::CallScript, 0, 4096), false},
        {"a slice argument with a greater length is refused", number_for("main", ThinOp::CallScript, 1, 1000), false},
        {"the second register of a slice argument made anew with another length is refused", number_for("main", ThinOp::CallScript, 1, 2), false},
        {"... or as the outcome of a comparison", compared_length, false},
        {"(control) a literal with the type of a string still makes two registers", literal_as_string, true},
        {"two numbers stored as a slice are refused", numbers_as_slice, false},
        {"(control) ... with the same length loads", number_for("main", ThinOp::CallScript, 1, 3), true},
        {"(control) a slice argument with a smaller length in a register of its own loads", other_length(2), true},
        {"a slice argument with a greater length in a register of its own is refused", other_length(4), false},
        {"two blocks that change places but keep their numbers are refused", blocks_changed, false},
        {"(control) an address moved up inside the frame loads", address_moved(1), true},
        {"an address moved down is refused", address_moved(-1), false},
        {"a number loaded behind an address with no width is refused", behind_address(0, 8), false},
        {"(control) ... with its width loads", behind_address(8, 8), true},
        {"an index without a step is refused", behind_address(8, 0), false},
        {"a cast without a type is refused", untyped_cast, false},
        {"a returned slice with a greater length is refused", returned, false},
        {"a native may not call a function that takes a slice", number_for("main", ThinOp::CallNative, 0, 1), false},
        {"a number with the type of a slice is refused", typed_as_slice, false},
        {"a part of a struct stored at another width is refused", stored_narrow, false},
        {"a number with the type of an array is refused", loaded_as(&array_type), false},
        {"a handle of four bytes is refused", loaded_as(&narrow_handle), false},
        {"(control) a number stored beside the place of a literal loads", store_at_literal(false), true},
        {"a number stored over the place of a literal is refused", store_at_literal(true), false},
        {"(control) a number made beside the place of an index loads", number_at_index(false), true},
        {"a number made in the place of an index is refused", number_at_index(true), false},
        {"(control) an index made on both ways in one place loads", made_before(0), true},
        {"an index made on both ways in two places is refused", made_before(1), false},
        {"a register that is one word here and the first of two there is refused", made_before(2), false},
        {"(control) a literal may go to a native that only reads", literal_to("host_reads"), true},
        {"a literal goes to no native that writes its slices", literal_to("host_fills"), false},
        {"a literal goes to no other native that makes a string", literal_to("host_names"), false},
    };
    for (const Case& c : cases) {
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        if (!compile_blobs(src, natives, blobs, slots, c.change)) { check(false, "compile the memory cases"); return false; }
        EmModule mod;
        for (const char* n : {"plain", "first", "tail", "pick", "main"}) mod.functions.push_back(ir_record(n, uint32_t(slots[n]), blobs[n]));
        mod.entry_slot = uint32_t(slots["main"]);
        mod.name_table = {{"main", uint32_t(slots["main"])}};
        LoadedModule lm;
        std::string lerr;
        const bool ok = load_v5_bytes(mod, &natives, lm, lerr);
        const bool good = ok == c.loads && (ok || lerr.find("provenance") != std::string::npos);
        check(good, c.what);
        if (!good) std::printf("    ok=%d err: %s\n", int(ok), lerr.c_str());
    }
    return true;
}

static bool test_b_l11_internal_natives() {
    std::printf("B-L11: compiler-internal __ember_* natives rejected in loaded .em\n");
    std::unordered_map<std::string, NativeSig> natives;
    auto add_native = [&](const char* name, void* fn, std::vector<Type> params) {
        NativeSig ns;
        ns.name = name;
        ns.fn_ptr = fn;
        ns.ret = make_prim(Prim::I64);
        ns.params = std::move(params);
        natives[name] = ns;
    };
    add_native("gc_new", reinterpret_cast<void*>(&bl11_stub1), {make_prim(Prim::I64)});
    add_native("gc_collect", reinterpret_cast<void*>(&bl11_stub0), {});
    add_native("host_pair", reinterpret_cast<void*>(&bl11_stub2), {make_prim(Prim::I64), make_prim(Prim::I64)});
    add_native("__ember_gc_alloc_env", reinterpret_cast<void*>(&bl11_stub1), {make_prim(Prim::I64)});
    add_native("__ember_gc_collect", reinterpret_cast<void*>(&bl11_stub0), {});
    add_native("__ember_gc_live", reinterpret_cast<void*>(&bl11_stub0), {});
    add_native("__ember_gc_write_barrier", reinterpret_cast<void*>(&bl11_stub2), {make_prim(Prim::I64), make_prim(Prim::I64)});
    add_native("__ember_future_internal", reinterpret_cast<void*>(&bl11_stub1), {make_prim(Prim::I64)});
    add_native("__ember_coro_yield", reinterpret_cast<void*>(&bl11_stub1), {make_prim(Prim::I64)});

    // Control: normal host-registered script native loads and runs.
    {
        const std::string src = "fn f(x: i64) -> i64 { return gc_new(x); }\n";
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        if (!compile_blobs(src, natives, blobs, slots)) { check(false, "compile B-L11 control"); return false; }
        EmModule mod;
        mod.functions.push_back(ir_record("f", 0, blobs["f"]));
        mod.entry_slot = 0;
        mod.name_table = {{"f", 0u}};
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_bytes(mod, &natives, lm, lerr);
        check(ok && lm.pages.size() == 1, "(control) normal host native gc_new loads in v5 IR");
        if (!ok) std::printf("    err: %s\n", lerr.c_str());
#if REDTEAM_CAN_EXEC
        if (ok) check(rt_call1(lm.entry_by_name("f"), 41) == 42, "(control) gc_new(41) == 42");
#endif
    }

    // Crafted v5 IR rewriting a valid CallNative to each forbidden __ember_* native.
    struct Case { const char* src; const char* from; const char* to; const char* what; };
    const Case cases[] = {
        {"fn f(x: i64) -> i64 { return gc_new(x); }\n", "gc_new", "__ember_gc_alloc_env",
         "v5 IR CallNative __ember_gc_alloc_env -> rejected (no exec page)"},
        {"fn f() -> i64 { return gc_collect(); }\n", "gc_collect", "__ember_gc_collect",
         "v5 IR CallNative __ember_gc_collect -> rejected (no exec page)"},
        {"fn f() -> i64 { return gc_collect(); }\n", "gc_collect", "__ember_gc_live",
         "v5 IR CallNative __ember_gc_live -> rejected (no exec page)"},
        {"fn f(a: i64, b: i64) -> i64 { return host_pair(a, b); }\n", "host_pair", "__ember_gc_write_barrier",
         "v5 IR CallNative __ember_gc_write_barrier -> rejected (no exec page)"},
        {"fn f(x: i64) -> i64 { return gc_new(x); }\n", "gc_new", "__ember_future_internal",
         "v5 IR CallNative unknown __ember_* prefix -> rejected fail-closed"},
    };
    for (const auto& c : cases) {
        std::unordered_map<std::string, std::vector<uint8_t>> blobs;
        std::unordered_map<std::string, int> slots;
        int rewritten = 0;
        auto mut = [&](ThinFunction& thf) {
            for (auto& blk : thf.blocks)
                for (auto& in : blk.instrs)
                    if (in.op == ThinOp::CallNative && in.meta.native_name == c.from) {
                        in.meta.native_name = c.to;
                        ++rewritten;
                    }
        };
        if (!compile_blobs(c.src, natives, blobs, slots, mut)) { check(false, "compile B-L11 case"); return false; }
        EmModule mod;
        mod.functions.push_back(ir_record("f", 0, blobs["f"]));
        mod.entry_slot = 0;
        mod.name_table = {{"f", 0u}};
        LoadedModule lm; std::string lerr;
        bool ok = load_v5_bytes(mod, &natives, lm, lerr);
        bool good = rewritten == 1 && !ok && lm.pages.empty() &&
                    lerr.find("compiler-internal native") != std::string::npos;
        check(good, c.what);
        if (!good) std::printf("    rewritten=%d ok=%d err: %s\n", rewritten, int(ok), lerr.c_str());
    }

    // Crafted v3 raw-code binding to __ember_gc_alloc_env -> rejected even with allow_raw_x86.
    {
        EmModule raw;
        EmFunctionRecord r;
        r.name = "rawalloc"; r.slot_index = 0;
        r.code = std::vector<uint8_t>(16, 0xC3);
        r.signature.ret = make_prim(Prim::I64);
        EmNativeBinding nb;
        nb.offset = 2; nb.name = "__ember_gc_alloc_env";
        nb.signature.ret = make_prim(Prim::I64);
        nb.signature.params = {make_prim(Prim::I64)};
        r.native_bindings.push_back(nb);
        raw.functions.push_back(r);
        raw.entry_slot = 0;
        raw.name_table = {{"rawalloc", 0u}};
        std::vector<uint8_t> buf; std::string werr;
        bool wrote = write_em_bytes(raw, buf, &werr);
        LoadedModule rlm; std::string rerr;
        EmLoadPolicy pol{PERM_FFI, true};
        bool rok = wrote && load_em_bytes(buf.data(), buf.size(), rlm, &rerr, nullptr, &natives, nullptr, &pol);
        bool good = wrote && !rok && rlm.pages.empty() &&
                    rerr.find("compiler-internal native") != std::string::npos;
        check(good, "v3 raw binding to __ember_gc_alloc_env -> rejected (no exec page)");
        if (!good) std::printf("    wrote=%d rok=%d err: %s\n", int(wrote), int(rok), rerr.c_str());
    }
    return true;
}

int main() {
    std::printf("=== em_redteam_audit_test: .em format red-team audit fixes ===\n");

    std::printf("\n");
    test_perm_ffi_raw_x86();

    std::printf("\n");
    test_perm_ffi_v5_ir();

    std::printf("\n");
    test_raw_x86_rejection();

    std::printf("\n");
    test_v6_function_slot_oob();

    std::printf("\n");
    test_ir_native_signature();

    std::printf("\n");
    test_low_findings();

    std::printf("\n");
    test_f119_global_offsets();
    std::printf("\n");
    test_f174_slice_header();
    std::printf("\n");
    test_f67_v6_dispatch();
    std::printf("\n");
    test_f82_signed_writer();
    std::printf("\n");
    test_f138_weak_keys();
    std::printf("\n");
    test_f141_verify_before_parse();
    std::printf("\n");
    test_f164_signed_only_rejects_unsigned();
    std::printf("\n");
    test_f188_ir_count_precheck();
    std::printf("\n");
    test_f142_route_word_stable();
    std::printf("\n");
    test_f124_guards();
    std::printf("\n");
    test_r1_catch_balance();
    std::printf("\n");
    test_r6_signature_binding();
    std::printf("\n");
    test_r2_call_layout();
    std::printf("\n");
    test_r10_v6_padding_counts();
    std::printf("\n");
    test_r2_indirect_layout();
    test_cx20_allowlist_classes();
    std::printf("\n");
    test_r5_index_stride();
    std::printf("\n");
    test_r11_abi_stamp();
    std::printf("\n");
    test_rc42_untyped_store_global();
    std::printf("\n");
    test_rc59_coroutine_entry();
    std::printf("\n");
    test_rx4_lambda_entry();
    std::printf("\n");
    test_tc71_tc72_checked_sign();
    std::printf("\n");
    test_b_l11_internal_natives();
    std::printf("\n");
    test_memory_hand_over();

    std::printf("\n%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
