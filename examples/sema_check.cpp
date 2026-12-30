// sema_check - parse + sema check exe for the lang regression suite.
//
// Reads a .ember file (the one non-option argument; `--ffi` grants PERM_FFI),
// resolves imports, tokenizes, parses,
// assigns per-function dispatch slots, registers the SIX standard ember
// extensions (vec/quat/mat/string/array/math) into a NativeSig map + the four
// overload-bearing extensions' OpOverloadTable entries (vec/quat/mat/string),
// builds struct layouts, sets string_xor_key=0xA5, and runs sema. Exits 0 if
// sema OK, nonzero with the errors on stderr.
//
// The extension registration is EXACTLY ext_registration_test.cpp's lines
// 1-120 shape: ext_*::register_natives for all six, ext_*::register_overloads
// for the four that have operator overloads. A script that uses array/string
// natives (sema_valid_recovery_mix's default-param + struct-by-value, etc.)
// sema-checks against THIS registered set, not prism's process/render natives.
// Links ember + ember_frontend + ember_import + all six ember_ext_* so the
// registered natives resolve at link time.
#include "import.hpp"
#include "diag_util.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "list_store.hpp"
#include "safety.hpp"
#include "binding_builder.hpp"   // PERM_FFI
#include "lifecycle.hpp"         // assign_script_slots

#include "ext_vec.hpp"
#include "ext_quat.hpp"
#include "ext_mat.hpp"
#include "ext_string.hpp"
#include "ext_array.hpp"
#include "ext_math.hpp"
#include "ext_io.hpp"
#include "ext_gc.hpp"
#include "ext_coroutine.hpp"
#include "ext_thread.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>

int main(int argc, char** argv) {
    // usage: sema_check [--ffi|--allow-io] [--allow-native-code] [--strict-globals] [--debug] <file.ember>
    //   --ffi                grant PERM_FFI (all capability bits), as `ember_cli --ffi` does.
    //   --allow-io           deprecated alias of --ffi (warns on call_raw/make_executable).
    //   --allow-native-code  grant PERM_NATIVE_CODE only.
    uint32_t permissions = 0;
    bool ffi_mode = false;
    bool allow_io_mode = false;
    bool allow_native_code = false;
    ember::SemaLimits limits;   // --strict-globals (GA-SAFE-02)
    const char* path = nullptr;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--ffi") { ffi_mode = true; permissions |= ember::PERM_FFI; continue; }
        if (a == "--allow-io") { allow_io_mode = true; permissions |= ember::PERM_FFI; continue; }
        if (a == "--allow-native-code") { allow_native_code = true; permissions |= ember::PERM_NATIVE_CODE; continue; }
        if (a == "--strict-globals") { limits.strict_globals = true; continue; }
        if (a == "--debug") { limits.checked_arith = true; continue; }   // checked signed arithmetic
        if (!a.empty() && a[0] == '-') {
            std::fprintf(stderr, "sema_check: unknown option '%s'\n", argv[i]);
            return 2;
        }
        if (path) {
            std::fprintf(stderr, "usage: sema_check [--ffi|--allow-io] [--allow-native-code] [--strict-globals] [--debug] <file.ember>\n");
            return 2;
        }
        path = argv[i];
    }
    if (!path) {
        std::fprintf(stderr, "usage: sema_check [--ffi|--allow-io] [--allow-native-code] [--strict-globals] [--debug] <file.ember>\n");
        return 2;
    }

    std::ifstream f(path);
    if (!f) {
        std::fprintf(stderr, "cannot open %s\n", path);
        return 2;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    std::string src = ss.str();

    std::string base_dir = std::filesystem::path(path).parent_path().string();
    std::unordered_set<std::string> seen;
    ember::SourceMap smap;
    try {
        src = ember::resolve_imports(src, base_dir, seen, &smap, path);
    } catch (const std::exception& e) {
        if (smap.err_line)
            std::fprintf(stderr, "IMPORT_ERROR: %s:%u: %s\n", smap.err_file.c_str(), smap.err_line, e.what());
        else
            std::fprintf(stderr, "IMPORT_ERROR: %s\n", e.what());
        return 1;
    }

    auto lr = ember::tokenize(src, path);
    if (!lr.ok) {
        std::fprintf(stderr, "LEX_ERROR: %s\n",
                     ember::format_diag(smap, lr.err_line, lr.err_col, lr.error).c_str());
        return 1;
    }

    auto pr = ember::parse(std::move(lr.toks));
    if (!pr.ok) {
        std::fprintf(stderr, "PARSE_ERROR:\n");
        for (const auto& l : ember::parse_diag_lines(smap, pr)) std::fprintf(stderr, "%s\n", l.c_str());
        return 1;
    }

    // per-function dispatch slots, keyed by QUALIFIED name (`Ns::f` and `f`
    // never share a key; TC51), exactly as the real hosts build them.
    std::unordered_map<std::string, int> slots = ember::assign_script_slots(pr.program);

    // register the SIX standard extensions into one native table, exactly as
    // ext_registration_test.cpp does (lines 1-120: register_natives for all
    // six, register_overloads for the four with operator overloads).
    std::unordered_map<std::string, ember::NativeSig> natives;
    ember::ext_vec::register_natives(natives);
    ember::ext_quat::register_natives(natives);
    ember::ext_mat::register_natives(natives);
    ember::ext_string::register_natives(natives);
    ember::ext_array::register_natives(natives);
    ember::ext_math::register_natives(natives);
    // Realtime-negative language probes need the real forbidden bindings to
    // resolve before the post-type-check @realtime validator rejects them.
    ember::ext_io::register_natives(natives, /*console_free=*/true);
    ember::ext_gc::register_natives(natives);
    ember::register_list_natives(natives);   // growable lists T[..]
    // coroutine_start / thread_spawn and friends, as ember_cli registers them,
    // so sema_invalid fixtures about their argument rules fail on THAT rule
    // (pinnable with `// expect-error:`) instead of "unknown function".
    ember::ext_coroutine::register_natives(natives);
    ember::ext_thread::register_natives(natives);

    // The task's historical spelling predates ext_gc's public `gc_new` name.
    // Register an equivalent test-only gc_alloc signature so the realtime
    // diagnostic is tested without changing the extension's public API.
    {
        ember::NativeSig s;
        s.name = "gc_alloc";
        s.fn_ptr = natives.at("gc_new").fn_ptr;
        s.ret = ember::type_i64();
        s.params = {ember::type_i64()};
        natives[s.name] = std::move(s);
    }

    // Slice-escape safety Stage 2 (C3) test surface: a RETAINING native. No
    // shipped native retains a slice ptr (string_from_slice copies), so C3 is
    // "accidentally safe" in production. To exercise the C3 guard's reject
    // path (a stack-backed slice passed to a retains=true native -> sema
    // error), register a test-only retaining native here. It takes a u8[]
    // slice and is flagged retains=true; sema then rejects a stack-backed
    // slice arg to it (sema_invalid_local_slice_native_retain.ember). The fn
    // ptr is never called (sema_check runs sema only, no execution), so a
    // stub null ptr is fine — only the signature + retains flag matter.
    {
        ember::NativeSig s;
        s.name = "test_retain_slice";
        s.fn_ptr = nullptr;
        s.ret = ember::type_i64();
        s.params.push_back(ember::make_slice(std::make_shared<ember::Type>(ember::make_prim(ember::Prim::U8))));
        s.permission = 0;
        s.retains = true;
        natives["test_retain_slice"] = std::move(s);
    }

    // Test surface for sema's native by-value aggregate cap (TC84/F161,
    // reject_large_native_aggregate: "maximum is 128 bytes"). No shipped native
    // takes a script struct by value, so without this no fixture can reach the
    // rule. test_native_big_struct(v: NativeBig) -> i64: the parameter names
    // the script struct `NativeBig`, so a script that declares it larger than
    // 128 bytes (tests/lang/sema_invalid_large_native_aggregate_arg.ember: 17
    // i64 fields = 136 bytes) must be rejected at the call. Never executed.
    {
        ember::NativeSig s;
        s.name = "test_native_big_struct";
        s.fn_ptr = nullptr;
        s.ret = ember::type_i64();
        s.params.push_back(ember::make_struct("NativeBig"));
        s.permission = 0;
        natives[s.name] = std::move(s);
    }

    ember::OpOverloadTable overloads;
    ember::ext_vec::register_overloads(overloads);
    ember::ext_quat::register_overloads(overloads);
    ember::ext_mat::register_overloads(overloads);
    ember::ext_string::register_overloads(overloads);

    auto struct_layouts = ember::build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0xA5;

    std::remove_cv_t<decltype(ember::sema(pr.program, natives, slots, 0, &overloads, &struct_layouts))> sr;
    try {
        sr = ember::sema(pr.program, natives, slots, permissions, &overloads, &struct_layouts,
                        nullptr, &limits);
    } catch (const ember::safety::DepthLimitExceeded& e) {
        std::fprintf(stderr, "SEMA_ERROR: %s\n", e.what());
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "SEMA_ERROR: %s\n", e.what());
        return 1;
    }
    if (!sr.ok) {
        std::fprintf(stderr, "SEMA_ERROR (%zu):\n", sr.errors.size());
        for (auto& e : sr.errors) {
            std::fprintf(stderr, "  %s\n", ember::format_diag(smap, e.line, e.col, e.msg).c_str());
        }
        return 1;
    }

    if (allow_io_mode && !ffi_mode && !allow_native_code &&
        !sr.first_native_code_call.empty()) {
        std::fprintf(stderr,
                     "sema_check: warning: --allow-io is deprecated for native code ('%s'); "
                     "pass --allow-native-code (or --ffi) instead\n",
                     sr.first_native_code_call.c_str());
    }
    std::printf("OK: %zu funcs type-checked\n", pr.program.funcs.size());
    return 0;
}
