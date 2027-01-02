// ember_cli - standalone ember language runner (docs/planning/RESTRUCTURE_PLAN.md).
//
// A minimal, prism-decoupled CLI that exercises the full
// parse -> sema -> codegen -> finalize -> call pipeline against the
// REAL ember frontend + the full eight-extension addon surface. This is
// the host shape proven by examples/em_roundtrip_test.cpp (the
// parse/sema/codegen/finalize/call sequence) plus examples/ext_registration_test.cpp
// (the eight-extension natives + overloads registration), combined into one
// runnable program. No prism linkage: no prism_script_host, no VFS, no
// memory backend, no proc/shader api, no pak/assets. Just: read file,
// resolve imports, compile, run, exit code.
//
// Usage:
//   ember run <file.ember> [--fn <name>] [--dump] [--emit-em <output.em>]
//                           [--tick [--tick-count N] [--tick-interval MS]]
//   ember emit-em <input.ember> <output.em>
//   ember bundle <input.ember> <output.exe> [--stub PATH] [--fn NAME]
//                [--permissions none|native-code|ffi] [--output-permissions stub|preserve]
//   ember run --load-em <file.em> [--fn <name>]
//   ember emit-wasm <input.ember> <output.wasm> [--profile script|audio] [--passes default|none|LIST]
//                   [--export NAME]... [--print-sites] [--print-imports]
//
//   run        compiles <file.ember> and calls the entry function unless
//              --emit-em selects precompile-only output.
//   emit-em    precompiles input to the explicit positional output path.
//   --fn NAME  entry function to call (default: main).
//   --dump     after compile, print each fn's name, slot, byte size, and
//              reloc (AbsFixup) count, mirroring em_roundtrip's reloc capture.
//
// Return convention: if the entry returns i64, that value is the process
// exit code (the validation signal); if it returns void, exit 0. The runner
// never echoes the return value - scripts that want output call a native.
// There is no print_i64 in the standard extension set (vec/quat/mat/string/
// array/math/sync/lifecycle), so YAGNI: keep it to exit-code-as-signal.
//
// Build: linked against ember + ember_frontend + all eight ember_ext_* libs.
//        The native host backing (ext_*::register_natives populates
//        NativeSig::fn_ptr, which sema stamps onto CallExpr::native_fn and
//        codegen bakes as a direct `mov rax, imm64(fn); call rax`) requires
//        NO extra trampoline - registration is the entire binding. Verified
//        against src/sema.cpp (c->native_fn = nit->second.fn_ptr) and
//        src/codegen.cpp (e.mov_reg_imm64(rax, c->native_fn); call rax).

#include "../src/suggest.hpp"
#include "../src/engine.hpp"      // CompiledFn, finalize, free_executable
#include "../src/trap_locs.hpp"   // GA-DIAG-04: format_trap_message / format_trap_callers
#include "../src/source_map.hpp"
#include "../src/dispatch_table.hpp"
#include "../src/lexer.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"
#include "../src/codegen.hpp"     // CodeGenCtx, compile_func, g_globals_for_codegen, GlobalsBlock
#include "../src/import.hpp"      // resolve_imports
#include "diag_util.hpp"             // path:line:col diagnostics (GA-DIAG-01)
#include "../src/opt_levels.hpp"     // speed-only -O0/-O1/-O2 level specs (GA-COMP-04)
#include "../src/native_docs.hpp"    // deterministic native reference exporter (GA-TOOL-05)
#include "../src/diagnostics.hpp"    // unified human/json/tsv diagnostic renderer (GA-DIAG-02)
#include "../src/test_discovery.hpp" // @test discovery & TAP v13 formatter (GA-TOOL-02)
#include "../src/jit_memory.hpp"  // free_executable
#include "../src/lifecycle.hpp"    // v0.6 get_annotated_functions (@on_tick discovery)
#include "../src/typed_containers.hpp"
#include "../src/list_store.hpp"   // growable lists T[..]: the module-owned store and its natives
#include "../src/globals.hpp"      // v1.0 eval_global_initializers (seed const globals at load)
#include "../src/context.hpp"     // context_t, TrapStub, TrapReason (v0.4 safe execution)
#include "../src/safety.hpp"      // process-wide failsafes: RSS memory cap, deadline (incident post-mortem)
#include "../src/module_registry.hpp" // v0.5 live modules (ModuleRegistry)
#include "../src/module_linker.hpp"  // v0.5 live modules (link_em_file, build_*_exports)
#include "../src/module_build.hpp"   // Red 9: compile_publish_module_checked (the required --profile/--passes host boundary)
#include "../src/hot_reload.hpp"    // Family C: `ember live` (HotReloadDomain + ExecutionGuard)
#include "../src/module_search_path.hpp"  // bare-name `link` module search path
#include "../src/em_loader.hpp"      // v0.5 live modules (LoadedModule, for linked .em modules)
#include "../src/em_file.hpp"        // v0.5 --emit-em (EmModule/EmFunctionRecord)
#include "../src/em_writer.hpp"       // v0.5 --emit-em (write_em_file)
#include "../src/thin_ir.hpp"         // THIN_MAX_FRAME_BYTES (RC54 stack sizing)
#include "../src/thin_lower.hpp"      // RC68: emit-em lowers each fn to ThinIR
#include "../src/thin_interp.hpp"     // GA-IOS-02: --backend interp host execution
#include "../src/wasm_build.hpp"       // emit-wasm: ThinIR to WebAssembly (plan_WASM_BACKEND.md)
#include "../src/thin_ir_ser.hpp"     // RC68: serialize_thin_function (v5 IR records)

#include "ext_vec.hpp"
#include "ext_quat.hpp"
#include "ext_mat.hpp"
#include "ext_string.hpp"
#include "ext_array.hpp"
#include "ext_math.hpp"
#include "ext_map.hpp"
#include "ext_sync.hpp"
#include "ext_lifecycle.hpp"
#include "ext_opt.hpp"        // Stage C: register_passes (IR optimization passes)
#include "ext_obf.hpp"         // Stage C Step 5: register_passes (IR obfuscation passes)
#include "ext_io.hpp"          // OS I/O (console + file + path), core subset
#include "ext_thread.hpp"      // Tier 4: in-context threads (thread_spawn/join + atomics)
#include "ext_coroutine.hpp"     // #21 coroutines with yield (Windows fibers)
#if !defined(EMBER_NO_JIT) && !defined(EMBER_WASM_INTERP)
#include "ext_call_raw.hpp"     // self-hosting Stage 4 gap: call_raw(fn_ptr,arg)->i64
#endif
#include "ext_audio.hpp"        // realtime-safe raw f32/f64/i32 audio buffer access
#include "ext_gc.hpp"          // tracing GC runtime: lambda env heap management (#20)
#include "../src/ember_pass.hpp"       // Stage C: EmberPassManager
#include "../src/ember_pass_registry.hpp" // Stage C: EmberPassRegistry
#include "../src/ember_pass_pipeline.hpp" // Stage C: build_pipeline_from_string
#include "../src/pipeline_profile.hpp"   // Red 8: PipelineProfile + registry
#include "../src/polymorphic_options.hpp" // Red 8: PolymorphicPassOptions
#include "../src/seed_derivation.hpp"     // Red 8: u64_to_root / FixedRootSeedDeriver

#include <cstdio>
#include <csetjmp>   // setjmp/longjmp (v0.4 safe-execution checkpoint)
#include <thread>    // v0.6 --tick tick thread
#include <atomic>     // v0.6 --tick stop flag
#include <chrono>     // v0.6 --tick interval
#include <functional> // RC54: cli_run_on_big_stack bodies
#include <mutex>      // RC54: spawned-worker registry
#if defined(_WIN32)
#  include <conio.h>     // v0.6 --tick keybind (Windows _kbhit/_getch)
#  include <io.h>        // _dup/_dup2: `ember test` stderr capture (F161)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>   // RC54: CreateThread with a reserved big stack
#else
#  include <pthread.h>   // RC54: big-stack threads (pthread_attr_setstacksize)
// POSIX: fork/waitpid for `ember test` child-process isolation (each .ember
// file runs in a forked child so the parent never executes a test and every
// child inherits pristine state — see run_test_command). Mirrors the fork+
// _exit+waitpid pattern proven in em_cli_emit_test.cpp.
#  include <unistd.h>
#  include <fcntl.h>     // open(O_EXCL, 0600): `ember test` stderr capture file
#  include <csignal>     // GA-DIAG-04: --debug SIGSEGV/SIGILL crash handler
#  if !defined(EMBER_WASM_INTERP) && !defined(__EMSCRIPTEN__)
#    if defined(__APPLE__)
#      include <sys/ucontext.h>
#    else
#      include <ucontext.h>
#    endif
#  endif
#  include <sys/wait.h>
#  include <sys/types.h>
#  include <cerrno>
// Linux/macOS stubs for the --tick keybind (no conio.h). Keyboard termination
// is Windows-only; on Linux the tick count / timeout stops the loop instead.
static inline int _kbhit() { return 0; }
static inline int _getch() { return 0; }
#endif

// F165: `ember test` children end with _exit(), which skips LeakSanitizer's
// atexit leak check, so an ASan build would never leak-check a test script.
// The child runs the recoverable check explicitly (Linux only: LSan is the
// leak checker CI uses; macOS ASan has no LSan). GCC < 14 lacks
// __has_feature, so guard it before use.
#if defined(__SANITIZE_ADDRESS__)
#  define EMBER_CLI_ASAN 1
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(leak_sanitizer)
#    define EMBER_CLI_ASAN 1
#  endif
#endif
#if defined(EMBER_CLI_ASAN) && defined(__linux__)
#  include <sanitizer/lsan_interface.h>
#  define EMBER_CLI_LSAN_CHECK 1
#endif
#include <cstdlib>
#include <cstdint>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <algorithm>   // Family A: ember bench (std::sort for percentile stats)
#include <cmath>      // Family A: ember bench (std::sqrt for stddev)

// Extension headers resolve via each ember_ext_* lib's PUBLIC include dir
// (extensions/<name>), which flows transitively to this target because we
// link all eight extension libs below.

namespace fs = std::filesystem;

// Shared with ember_bundle.exe via the ember_bundler library.
namespace ember_bundle { int command(int argc, char** argv); }

static std::string read_file(const char* path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::string();
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}

// ─── Red 8: fixed --pass-seed parsing ───
//
// Parse a 64-bit fixed root seed from a CLI string. Accepts decimal and hex
// (with a `0x` prefix, any case). 0 and UINT64_MAX are accepted (the documented
// edge seeds). A leading sign, any non-numeric character, an empty string, or a
// value that overflows uint64 is rejected with a structured diagnostic written
// to *err (the caller exits 2). The parse uses an explicit overflow-aware
// accumulation so a too-large hex value (e.g. 0x10000000000000000) is rejected,
// not silently wrapped to a small value, and so a legitimate UINT64_MAX
// (0xFFFFFFFFFFFFFFFF) is accepted regardless of letter case.
//
// Returns true + *out on success; false + *err on failure. Never prints.
static bool parse_pass_seed(const char* s, uint64_t* out, std::string* err) {
    if (!s || s[0] == '\0') {
        if (err) *err = "--pass-seed needs a value (decimal or 0x-prefixed hex u64)";
        return false;
    }
    // Reject a leading sign: the seed is an unsigned u64; '-1' is not UINT64_MAX
    // via a signed parse (it would wrap, hiding the rejection).
    if (s[0] == '-' || s[0] == '+') {
        if (err) *err = std::string("--pass-seed '") + s +
                        "' must not have a sign (expected an unsigned 64-bit value)";
        return false;
    }
    // Detect hex vs decimal by a `0x` / `0X` prefix.
    bool hex = (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'));
    const char* digits = hex ? (s + 2) : s;
    if (hex && digits[0] == '\0') {
        if (err) *err = "--pass-seed '0x' has no hex digits";
        return false;
    }
    // Validate every digit is a legal char for the base, and accumulate with an
    // explicit overflow check. Leading zeros are allowed and skipped. The
    // accumulation detects overflow BEFORE the wrap so UINT64_MAX is accepted
    // but anything strictly greater is rejected.
    uint64_t value = 0;
    bool any_digit = false;
    for (const char* p = digits; *p; ++p) {
        char c = *p;
        uint64_t digit;
        if (c >= '0' && c <= '9') {
            digit = uint64_t(c - '0');
        } else if (hex && c >= 'a' && c <= 'f') {
            digit = uint64_t(c - 'a' + 10);
        } else if (hex && c >= 'A' && c <= 'F') {
            digit = uint64_t(c - 'A' + 10);
        } else {
            if (err) *err = std::string("--pass-seed '") + s +
                            "' is malformed (expected " +
                            (hex ? "hex" : "decimal") + " digits)";
            return false;
        }
        any_digit = true;
        // Overflow-aware shift+add: value = value*base + digit, but detect
        // overflow before it wraps. For base 16 and 10 this is exact.
        uint64_t base = hex ? 16ull : 10ull;
        // value*base overflows iff value > (UINT64_MAX - digit) / base.
        if (value > (UINT64_MAX - digit) / base) {
            if (err) *err = std::string("--pass-seed '") + s +
                            "' overflows a 64-bit unsigned value";
            return false;
        }
        value = value * base + digit;
    }
    if (!any_digit) {
        if (err) *err = std::string("--pass-seed '") + s +
                        "' has no digits";
        return false;
    }
    *out = value;
    return true;
}

// v0.4 safe-execution trap stub: the JIT calls this (Win64: rcx=context_t*,
// edx=TrapReason, r8=const char* detail) when a trap fires (bounds, budget,
// stack-overflow, @obf_keyed). It records the reason + detail on the context,
// then longjmps back to the ember_call checkpoint so the trap becomes a
// recoverable error (printed + nonzero exit) instead of process death
// (REDSHELL V6-DoS / V7: pre-v0.4 these were SIGSEGV/SIGILL -> crash).
// `ctx` is the process-wide ember context (CLI is single-call; nested
// ember_call checkpoints are v1.0).
extern "C" void ember_cli_trap(ember::context_t* ctx, int reason, const char* detail) {
    if (ctx) {
        ctx->last_trap = static_cast<ember::TrapReason>(reason);
        ctx->last_error = detail ? detail : "<no detail>";
        if (ctx->has_checkpoint) {
            // longjmp (not std::longjmp): restores saved rsp/rbp/ip
            // WITHOUT walking SEH/unwind tables. JIT'd frames have no .pdata,
            // so std::longjmp's table walk faults; the builtin is a direct
            // register restore (matches the spec's "directly, not libc setjmp/longjmp").
            EMBER_LONGJMP(ctx->checkpoint, 1);
        }
    }
    std::fprintf(stderr, "ember: unhandled trap (no checkpoint): %s\n", detail ? detail : "?");
    std::abort();
}

static void cli_track_thread_spawns(std::unordered_map<std::string, ember::NativeSig>& natives);

static void register_standard_bindings(
        std::unordered_map<std::string, ember::NativeSig>& natives,
        ember::OpOverloadTable* overloads_out=nullptr) {
    using namespace ember;
    ext_vec::register_natives(natives); ext_quat::register_natives(natives);
    ext_mat::register_natives(natives); ext_string::register_natives(natives);
    ext_array::register_natives(natives); ext_math::register_natives(natives);
    ext_map::register_natives(natives);
    ember::ext_sync::register_natives(natives); ember::ext_lifecycle::register_natives(natives);
    ember::ext_io::register_natives(natives, /*console_free=*/true);
    ember::ext_coroutine::register_natives(natives);
#if !defined(EMBER_NO_JIT) && !defined(EMBER_WASM_INTERP)
    ember::ext_call_raw::register_natives(natives);
#endif
    ember::ext_audio::register_natives(natives);
    ember::ext_thread::register_natives(natives);
    cli_track_thread_spawns(natives);           // RC54: the host joins unjoined workers
    ember::ext_gc::register_natives(natives);   // __ember_gc_alloc_env/collect/live (lambda env heap)
    ember::register_list_natives(natives);      // growable lists T[..] (src/list_store.cpp)
    OpOverloadTable overloads;
    ext_vec::register_overloads(overloads); ext_quat::register_overloads(overloads);
    ext_mat::register_overloads(overloads); ext_string::register_overloads(overloads);
    // Overloads are semantically separate from ordinary source-call natives,
    // but .em loader binding uses one symbolic host allowlist. Publish every
    // exact sema-resolved overload name/signature into that allowlist.
    for(const auto& item:overloads.entries){
        const OpOverload& o=item.second;
        NativeSig sig;sig.name=o.fn_name;sig.fn_ptr=o.fn_ptr;sig.ret=o.ret;sig.params=o.params;
        natives[o.fn_name]=std::move(sig);
    }
    if(overloads_out)*overloads_out=std::move(overloads);
}

static void usage(FILE* out) {
    std::fprintf(out,
        "ember - standalone ember language runner\n"
        "usage:\n"
        "  ember run <input.ember> [--fn NAME] [--dump] [--emit-em OUTPUT.em]\n"
        "                          [--tick [--tick-count N] [--tick-interval MS]]\n"
        "                          [--passes SPEC] [--profile light|balanced|heavy]\n"
        "                          [--jit-level 0|1|2|WORDS]\n"
        "                          [--pass-seed <u64>]\n"
        "  ember emit-em <input.ember> <output.em>\n"
        "  ember bundle <input.ember> <output.exe> [--stub PATH] [--fn NAME]\n"
        "               [--permissions none|native-code|ffi]\n"
        "               [--output-permissions stub|preserve]\n"
        "  ember run --load-em <input.em> [--fn NAME]\n"
        "  ember emit-wasm <input.ember> <output.wasm> [--profile script|audio]\n"
        "                  [--passes default|none|LIST] [--export NAME]...\n"
        "                  [--print-sites] [--print-imports]\n"
        "  ember bench <input.ember> [--fn NAME] [--iters N] [--warmup N]\n"
        "  ember natives [--md|--json] [--include-internal]\n"
        "                       export the CLI's live NativeSig table as Markdown or JSON\n"
        "  ember test [dir|file.ember] [--in-process] [--strict-expect] [--trust-test-flags] [--shard K/N | EMBER_TEST_SHARD=K/N]\n"
        "                       run every .ember file in <dir> (default tests/lang/),\n"
        "                       or discover and run @test functions in <file.ember> (TAP v13);\n"
        "                       each file runs in a forked child for state isolation\n"
        "                       (--in-process runs them in one process for debugging;\n"
        "                       --strict-expect compares the entry's full return value\n"
        "                       with `// expect: N` instead of the exit code;\n"
        "                       --trust-test-flags honours a file's permission-\n"
        "                       widening `// flags: --ffi` header, which otherwise\n"
        "                       fails that test without running it).\n"
        "                       Unannotated files are fully front-end compiled\n"
        "                       (parse + imports + sema), so files that need host\n"
        "                       or FFI natives fail; name them `parse_only_*` to\n"
        "                       opt out, or add `// flags: --ffi` with\n"
        "                       --trust-test-flags. `// expect-error: TEXT` marks\n"
        "                       a negative test under any file name.\n"
        "  ember pipe <config>  run a dataflow pipeline (Family C)\n"
        "  ember live <file.ember> [--tick [--tick-count N] [--tick-interval MS]\n"
        "                       [--poll-ms MS]]  live-coding reload runner (Family C)\n"
        "\n"
        "  run                 compile and call the entry function\n"
        "                      --jit-level N (or env EMBER_JIT_LEVEL) compiles with the ThinIR backend at code generation level N\n"
        "                      (0 plain, 1 tidy, 2 lean, or option words; docs/planning/plan_ARM_SPEED.md section 4)\n"
        "  emit-em             compile without running and write <output.em>\n"
        "  emit-wasm           compile ahead of time to one WebAssembly module (exit 3 and\n"
        "                      every reason when the emitter refuses a construct)\n"
        "  bundle              create a standalone executable using the sibling\n"
        "                      ember_stub_main executable; source permissions are\n"
        "                      none by default, PERM_NATIVE_CODE with --permissions native-code,\n"
        "                      or FFI/IO with --permissions ffi\n"
        "  bench               microbenchmark the entry fn: warmup + N timed iters;\n"
        "                      print min/median/mean/p99/stddev + return value +\n"
        "                      machine/compiler metadata (closes the audit's\n"
        "                      benchmark-methodology gap)\n"
        "  test                native test runner: classify each .ember file by\n"
        "                      expected outcome (// expect: N comment or filename\n"
        "                      convention), compile+run or sema-check each, compare\n"
        "                      actual vs expected, print TAP-ish summary, exit\n"
        "                      non-zero if any failed\n"
        "  pipe                dataflow pipeline runner: load several modules (.ember\n"
        "                      compiled or .em loaded), wire their functions into a\n"
        "                      linear chain of i64->i64 stages, run a stream of i64\n"
        "                      values through it, report the transformed result.\n"
        "                      Exit code = sum of outputs (mod 2^31). Config is a\n"
        "                      text file: `module <alias> <path>`, `stage\n"
        "                      <alias>::<fn>`, `input <start> <count>` (default 1 5)\n"
        "  live                live-coding/reload runner: compile <file.ember>, run\n"
        "                      @on_tick in a loop, poll the file content, recompile +\n"
        "                      reload on change so the tick output evolves live.\n"
        "                      Uses HotReloadDomain + ExecutionGuard (the hot-reload\n"
        "                      API). --tick-count N auto-stops; otherwise runs until\n"
        "                      'q'\n"
        "\n"
        "  Diagnostics print as `path:line:col: message`, using the original file and\n"
        "  line after `import`.\n"
        "\n"
        "  --poll-ms MS        live: file-content poll interval (default 500)\n"
        "  --fn NAME           entry function (default: main)\n"
        "  --dump              print each compiled fn: name, slot, byte size, reloc count\n"
        "  --emit-em PATH      run-mode precompile output; compile and write without running\n"
        "  --tick              run @on_tick and dynamic routines on a tick thread\n"
        "  --tick-count N      stop automatically after N ticks (default: keypress)\n"
        "  --tick-interval MS  tick interval in milliseconds (default: 16)\n"
        "  -O0 | -O1 | -O2    speed-only optimization level (separate from --profile;\n"
        "                     cannot be combined with --passes or --profile)\n"
        "  --diag-format FMT  diagnostic output format: human (default), json, or tsv\n"
        "  --passes SPEC      run IR optimization passes (e.g. constprop,cse,dce,licm,subst)\n"
        "  --profile NAME     ordinary pipeline profile: light, balanced, or heavy\n"
        "                     (a named recipe expanded through the pass registry;\n"
        "                      --pass-profile is a documented alias). heavy is an\n"
        "                      explicitly experimental bounded-density variant\n"
        "  --pass-seed U64    fixed 64-bit root seed (decimal or 0x-hex) for the\n"
        "                     profile's configured obfuscation factories; 0 and\n"
        "                     UINT64_MAX accepted; malformed/overflow rejected.\n"
        "                     An explicit --passes replaces the profile recipe while\n"
        "                     retaining the profile's seed/options. Requires --profile\n"
        "  --ffi              grant FFI permission: enable files, folders, processes, read_line\n"
        "                     and native code (print/println need no flag)\n"
        "  --allow-io         deprecated alias of --ffi (warns on call_raw/make_executable;\n"
        "                     pass --allow-native-code for raw native code)\n"
        "  --allow-native-code grant PERM_NATIVE_CODE only (call_raw, make_executable)\n"
        "                     without granting file, folder, process, or read_line access\n"
        "  --debug            debug build: signed + - * neg ++ -- += -= *= trap 'integer overflow'\n"
        "                     (default: release, wraps); .em modules are mode-checked on load.\n"
        "                     A runtime trap also reports 'file:line:col in fn', the operands\n"
        "                     (bounds-check index/length, the thrown value) and the calling frames\n"
        "  --strict-globals   make a non-const global initializer that cannot be folded at load\n"
        "                     (a call, another mutable global) a compile error; by default it\n"
        "                     is a warning and the global starts at zero/null\n"
        "  --backend jit|interp execution backend (default: jit, or interp in EMBER_NO_JIT builds;\n"
  "                     EMBER_BACKEND overrides the default)\n"
  "  --budget N         per-call instruction budget (default 100000000; K/M/G\n"
        "                     suffixes are binary as for --mem-limit, so 100M is a little\n"
        "                     more; 0 = unlimited). Also `// flags: --budget=N` in\n"
        "                     ember test (a file may lower it, never raise it)\n"
        "  --max-depth N      call-depth limit, 1 to 512 (default 512, which is also the\n"
        "                     most). Also `// flags: --max-depth=N` in ember test (lower only)\n"
        "  --mem-limit SIZE   per-context cap on extension-store memory (strings, arrays,\n"
        "                     maps, vec/quat/mat, sync objects, ...): bytes, K/M/G\n"
        "                     suffixes, 0 = unlimited (default 256M). Exceeding it traps\n"
        "                     'out of memory'. Also `// flags: --mem-limit=N` in ember test\n"
        "  --allow-unsigned-em load unsigned v5/v6 IR modules: --load-em, a pipe's .em\n"
        "                     modules and a script's `link \"x.em\"` (refused by default:\n"
        "                     such a module runs with the rights of this program, so only\n"
        "                     for modules you trust; docs/spec/SAFETY_AND_SANDBOX.md)\n"
        "  --allow-raw-em     also load RAW native code there (v1-v4 / v5 is_ir=0; emit-em\n"
        "                     writes it for a --passes/--profile build or a module whose\n"
        "                     IR the loader cannot re-emit); implies --allow-unsigned-em\n"
        "  --link-any-path    let a script's `link` path leave the script's directory\n"
        "  --module-path DIR  search DIR for foo.em to resolve bare `link \"foo\";` (repeatable,\n"
        "                     in order; names limited to [A-Za-z0-9_-]; .em policy still applies)\n"
        "  --deny-raw-em      refuse raw native .em for --load-em / pipe modules (the\n"
        "                     default; wins over --allow-raw-em)\n");
}

// The TYPED globals-block layout (chunk c3) is computed by the shared,
// overflow-checked ember::compute_host_globals_layout (src/lifecycle.hpp, K6):
// per-global (offset, size) + per-slice-global backing offset + the total
// block size, all in uint64 with a 64 MiB cap. It used to be computed here in
// uint32, so a script declaring a >=4 GiB global (or several whose total
// wrapped) got a tiny block while codegen still bounds-checked against the
// declared length — a script-controlled host-heap read/write (F15/F43).
static_assert(ember::HOST_MAX_GLOBALS_BYTES == ember::MAX_GLOBALS,
              "host globals cap must match the .em loader's MAX_GLOBALS");

// Per-outer-call instruction budget. Every host -> script outer call (run,
// each bench iteration, each tick callback, each pipe stage call, live ticks,
// --load-em) starts with this much budget: context_t::reset_for_call() does
// NOT refill it (context.hpp), so a host that set it once per run made long
// --tick/pipe/bench runs trap spuriously once their CUMULATIVE cost passed it.
static constexpr int64_t kCliDefaultCallBudget = 100000000;
// `--budget N` (run, test, live, ...): the per-outer-call budget; `// flags: --budget=N`
// in a test file may only LOWER it. 0 = unlimited.
static int64_t g_cli_call_budget = kCliDefaultCallBudget;
// `--max-depth N`: the call-depth limit, 1..kCliMaxCallDepthCap (the default and
// the most the CLI's stack holds); `// flags: --max-depth=N` may only lower it.
static constexpr int32_t kCliMaxCallDepthCap = 512;
static int32_t g_cli_max_depth = kCliMaxCallDepthCap;

// --mem-limit SIZE (GA-SAFE-03): the per-context extension-store byte quota
// (store_context.hpp). Applied to every context the CLI creates; 0 = unlimited.
static bool g_cli_mem_limit_set = false;
// `ember test --shard K/N` (1-based): run only the files whose sorted position i has i % N == K-1. CI runs the N shards on N machines.
static unsigned g_test_shard_k = 1, g_test_shard_n = 1;
static bool parse_test_shard(const char* text) {
    unsigned k = 0, n = 0; char junk = 0;
    if (std::sscanf(text, "%u/%u%c", &k, &n, &junk) != 2 || n < 1 || k < 1 || k > n) return false;
    g_test_shard_k = k; g_test_shard_n = n;
    return true;
}
static uint64_t g_cli_mem_limit = 0;
static void cli_apply_mem_limit(ember::context_t& c, bool set, uint64_t v) {
    if (set && c.store_quota) c.store_quota->set_mem_limit(v);
}
// Parse SIZE: decimal digits with an optional K/M/G suffix (KiB steps; an
// optional trailing B/iB is accepted). False on malformed input or overflow.
static bool parse_mem_size(const std::string& in, uint64_t* out) {
    size_t i = 0;
    if (in.empty() || !std::isdigit((unsigned char)in[0])) return false;
    unsigned __int128 v = 0;
    while (i < in.size() && std::isdigit((unsigned char)in[i])) {
        v = v * 10 + unsigned(in[i] - '0');
        if (v > (unsigned __int128)UINT64_MAX) return false;
        ++i;
    }
    std::string suf = in.substr(i);
    for (auto& ch : suf) ch = char(std::toupper((unsigned char)ch));
    if (suf == "B" || suf.empty()) {}
    else {
        unsigned sh = 0;
        if (suf[0] == 'K') sh = 10; else if (suf[0] == 'M') sh = 20; else if (suf[0] == 'G') sh = 30;
        else return false;
        const std::string rest = suf.substr(1);
        if (!(rest.empty() || rest == "B" || rest == "IB")) return false;
        v <<= sh;
        if (v > (unsigned __int128)UINT64_MAX) return false;
    }
    *out = (uint64_t)v;
    return true;
}
// " (raise with --mem-limit)" after an out-of-memory trap report.
static ember::diag::Format g_cli_diag_format = ember::diag::Format::Human;

static void emit_structured_diag(ember::diag::Severity sev, const char* code,
                                 const ember::SourceMap& smap, uint32_t line,
                                 uint32_t col, const std::string& msg) {
    ember::diag::Diagnostic d;
    d.severity = sev;
    if (code) d.code = code;
    if (line > 0) {
        ember::SourceMap::Pos p = smap.map(line);
        d.path = smap.file_name(p.file);
        d.line = p.line;
    } else {
        d.path = smap.file_name(0);
    }
    d.col = col;
    d.message = msg;
    const std::string out = ember::diag::format(d, g_cli_diag_format);
    std::fwrite(out.data(), 1, out.size(), stderr);
}

static void emit_raw_diag(ember::diag::Severity sev, const char* code,
                          const std::string& path, uint32_t line,
                          uint32_t col, const std::string& msg) {
    ember::diag::Diagnostic d;
    d.severity = sev;
    if (code) d.code = code;
    d.path = path;
    d.line = line;
    d.col = col;
    d.message = msg;
    const std::string out = ember::diag::format(d, g_cli_diag_format);
    std::fwrite(out.data(), 1, out.size(), stderr);
}

static const char* cli_trap_hint(ember::TrapReason r) {
    if (r == ember::TrapReason::BudgetExceeded) return " (raise with --budget)";
    // Only when the limit was lowered: the default is also the most there is.
    if (r == ember::TrapReason::StackOverflow)
        return g_cli_max_depth < kCliMaxCallDepthCap ? " (raise with --max-depth)" : "";
    return r == ember::TrapReason::OutOfMemory ? " (raise with --mem-limit)" : "";
}

// GA-DIAG-04: with a captured location (--debug only) the report is
// "<file>:<line>:<col> in <fn>: <detail> (<reason>)[ operands]" followed by one
// "ember:   called from ..." line per calling frame. Without one (release, or a
// trap with no known pc) every site prints exactly what it always did.
static std::string cli_loc_detail(const std::string& detail, ember::TrapReason r,
                                  const ember::TrapLocation& loc) {
    return loc.known ? ember::format_trap_message(detail, r, loc) : detail;
}
static void cli_print_callers(const ember::TrapLocation& loc) {
    for (const std::string& l : ember::format_trap_callers(loc))
        std::fprintf(stderr, "ember:   %s\n", l.c_str());
}
// pipe / live: "<detail> (<reason>)", with "file:line:col in fn: " in front
// under --debug (a captured location), then the calling frames.
static std::string cli_trap_text(const ember::context_t& c) {
    const ember::TrapReason r = ember::effective_trap(c);
    const ember::TrapLocation loc = ember::effective_trap_loc(c);
    const std::string d = ember::effective_trap_detail(c);
    return loc.known ? ember::format_trap_message(d, r, loc)
                     : ember::trap_detail_with_reason(d, r);
}
static void cli_print_trap(const std::string& detail, ember::TrapReason r,
                           const ember::TrapLocation& loc) {
    std::fprintf(stderr, "ember: RUNTIME TRAP: %s%s\n",
                 ember::format_trap_message(detail, r, loc).c_str(), cli_trap_hint(r));
    cli_print_callers(loc);
}

// GA-DIAG-04 follow-up: POSIX --debug crash handler for SIGSEGV/SIGILL that do
// not go through the trap stub (e.g. a real crash in call_raw or a ud2/udf).
// Uses write() + _exit(128 + sig) with a re-entrancy guard.
#if !defined(_WIN32) && !defined(EMBER_WASM_INTERP) && !defined(__EMSCRIPTEN__)
namespace {
volatile sig_atomic_t g_crash_in_handler = 0;
bool g_crash_installed = false;
struct sigaction g_prev_segv{};
struct sigaction g_prev_ill{};

static void crash_write_str(const char* s) {
    if (!s) return;
    size_t n = 0;
    while (s[n]) ++n;
    ssize_t r = ::write(STDERR_FILENO, s, n);
    (void)r;
}
static void crash_write_u64(uint64_t v, unsigned base) {
    char buf[32];
    int pos = 0;
    if (v == 0) buf[pos++] = '0';
    while (v != 0 && pos < 30) {
        uint64_t d = v % base;
        buf[pos++] = char(d < 10 ? ('0' + d) : ('a' + (d - 10)));
        v /= base;
    }
    char out[32];
    for (int i = 0; i < pos; ++i) out[i] = buf[pos - 1 - i];
    ssize_t r = ::write(STDERR_FILENO, out, size_t(pos));
    (void)r;
}
static uintptr_t crash_extract_pc(void* uctx) {
    if (!uctx) return 0;
    auto* uc = static_cast<ucontext_t*>(uctx);
#if defined(__linux__) && defined(__x86_64__)
    return uintptr_t(uc->uc_mcontext.gregs[REG_RIP]);
#elif defined(__linux__) && defined(__aarch64__)
    return uintptr_t(uc->uc_mcontext.pc);
#elif defined(__APPLE__) && defined(__aarch64__)
    return uintptr_t(uc->uc_mcontext->__ss.__pc);
#elif defined(__APPLE__) && defined(__x86_64__)
    return uintptr_t(uc->uc_mcontext->__ss.__rip);
#else
    (void)uc;
    return 0;
#endif
}
static void cli_debug_crash_handler(int sig, siginfo_t* /*info*/, void* uctx) {
    if (g_crash_in_handler) _exit(128 + sig);
    g_crash_in_handler = 1;
    const uintptr_t pc = crash_extract_pc(uctx);
    crash_write_str("ember: CRASH (");
    crash_write_str(sig == SIGILL ? "SIGILL" : (sig == SIGSEGV ? "SIGSEGV" : "SIGNAL"));
    crash_write_str(")");
    uint32_t off = 0;
    auto tbl = pc ? ember::debug_locs_find(reinterpret_cast<const void*>(pc), &off) : nullptr;
    uint32_t line = 0, col = 0;
    if (tbl && tbl->lookup(off, line, col)) {
        ember::TrapFrame f = ember::make_trap_frame(*tbl, line, col);
        crash_write_str(" at ");
        crash_write_str(f.file.c_str());
        crash_write_str(":");
        crash_write_u64(f.line, 10);
        crash_write_str(":");
        crash_write_u64(f.col, 10);
        crash_write_str(" in ");
        crash_write_str(f.fn.c_str());
    } else if (pc) {
        crash_write_str(" at pc=0x");
        crash_write_u64(uint64_t(pc), 16);
    }
    crash_write_str("\n");
    _exit(128 + sig);
}
static void cli_install_debug_crash_handler(bool enable) {
    if (!enable || g_crash_installed) return;
    struct sigaction sa{};
    sa.sa_sigaction = &cli_debug_crash_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO;
    if (sigaction(SIGSEGV, &sa, &g_prev_segv) == 0 &&
        sigaction(SIGILL, &sa, &g_prev_ill) == 0) {
        g_crash_installed = true;
    }
}
static void cli_restore_debug_crash_handler() {
    if (!g_crash_installed) return;
    sigaction(SIGSEGV, &g_prev_segv, nullptr);
    sigaction(SIGILL, &g_prev_ill, nullptr);
    g_crash_installed = false;
}
} // namespace
#else
static void cli_install_debug_crash_handler(bool) {}
static void cli_restore_debug_crash_handler() {}
#endif

// Reset the per-call context state before an outer host -> script call.
static void prepare_outer_call(ember::context_t& c) {
    c.reset_for_call();
    c.budget_remaining = g_cli_call_budget;
}

// RV-runtime-10 (round 3b): ext_gc meters a script's collections (gc_collect,
// the collect-before-alloc of gc_new / a GC lambda env) against the thread's
// METERED context: the GC-attached context, else ember::tls_worker_context.
// With neither, collection work is neither charged nor refused, so a script
// could run unbounded collector work under a finite budget. run / test /
// bench / --tick attach their context. pipe, live and run --load-em do not:
// a loaded .em module (run --load-em, a .em pipe stage) is re-emitted
// without GC frame records, so its lambda envs are only safe while pinned,
// which an attachment would stop; live and .ember pipe stages compile with
// use_gc_env=false (no GC-heap envs) and stay unattached for uniformity. These
// paths instead declare their context for metering ONLY, through
// tls_worker_context, for the scope of their script calls. ext_gc then
// charges and refuses against that context's budget, and rooting is
// unchanged: ext_gc roots through a declared context only when some host
// thread gc_attach_context'ed it (sync_worker_attach requires that host
// registration), and these contexts are never attached.
// Declare it in the function that owns the setjmp checkpoint, so a trap
// longjmp lands inside the scope and the destructor still restores it.
struct CliGcMeterScope {
    ember::context_t* prev;
    ember::context_t* prev_store;
    explicit CliGcMeterScope(ember::context_t* c)
        : prev(ember::tls_worker_context), prev_store(ember::tls_store_context) {
        ember::tls_worker_context = c;
        // GA-SAFE-03: the same context is the one extension stores charge.
        ember::tls_store_context = c;
        cli_apply_mem_limit(*c, g_cli_mem_limit_set, g_cli_mem_limit);
    }
    ~CliGcMeterScope() {
        ember::tls_worker_context = prev;
        ember::tls_store_context = prev_store;
    }
    CliGcMeterScope(const CliGcMeterScope&) = delete;
    CliGcMeterScope& operator=(const CliGcMeterScope&) = delete;
};

// ---- RC54: stacks that hold the whole call-depth limit ----
// The only runtime guard against script recursion is the call-depth counter
// (context_t::max_call_depth, read by the JIT through the context register).
// Every backend caps one function's frame at THIN_MAX_FRAME_BYTES, so a stack
// with room for kCliMaxCallDepth such frames (+ call overhead and native
// headroom) cannot be overrun by script recursion. The process main thread
// (8 MiB on macOS/Linux, 1 MiB on Windows) and a std::thread (512 KiB on
// macOS) hold only a few dozen worst-case frames: a recursion with ~30 KB
// frames SIGSEGV'd the host well inside the 512-call limit. So the CLI runs on
// a big, lazily committed stack (cli_run_on_big_stack: main() and the --tick
// thread), and every context's limit is clamped to what the stack it really
// runs on can hold (cli_stack_depth_limit), in case that stack could not be
// created.
// The sizing rule is shared with every other host (src/lifecycle.hpp,
// FX17): host_script_stack_bytes / host_stack_depth_limit.
static constexpr int32_t kCliMaxCallDepth = 512;
// `--max-depth N` is g_cli_max_depth (declared above, next to the budget):
// 1..kCliMaxCallDepth, the big stack is sized for that many worst-case frames.
static_assert(kCliMaxCallDepth == kCliMaxCallDepthCap, "the --max-depth cap follows the big stack");
// 512 worst-case frames (~66 MiB) + 16 MiB for the host's own frames, natives
// and the frontend's recursion. Reserved address space, committed on use.
static constexpr size_t kCliBigStackBytes = ember::host_script_stack_bytes(kCliMaxCallDepth);

// The largest call depth (<= want) the CURRENT thread's remaining stack can
// hold at the worst-case frame size (ember::host_stack_depth_limit).
static int32_t cli_stack_depth_limit(int32_t want = 0) {
    return ember::host_stack_depth_limit(want > 0 ? want : g_cli_max_depth);
}

// Run body() to completion on a fresh kCliBigStackBytes stack (a joined
// thread). If that thread cannot be created, run it on the calling thread
// (cli_stack_depth_limit then clamps the depth to that smaller stack).
#if defined(_WIN32)
static DWORD WINAPI cli_big_stack_proc(LPVOID p) {
    (*static_cast<const std::function<void()>*>(p))();
    return 0;
}
static void cli_run_on_big_stack(const std::function<void()>& body) {
    HANDLE h = CreateThread(nullptr, kCliBigStackBytes, cli_big_stack_proc,
                            const_cast<std::function<void()>*>(&body),
                            STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!h) { body(); return; }
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
}
#else
static void* cli_big_stack_proc(void* p) {
    (*static_cast<const std::function<void()>*>(p))();
    return nullptr;
}
static void cli_run_on_big_stack(const std::function<void()>& body) {
    pthread_attr_t attr;
    bool ran = false;
    if (pthread_attr_init(&attr) == 0) {
        pthread_t t;
        if (pthread_attr_setstacksize(&attr, kCliBigStackBytes) == 0 &&
            pthread_create(&t, &attr, cli_big_stack_proc,
                           const_cast<std::function<void()>*>(&body)) == 0) {
            pthread_join(t, nullptr);
            ran = true;
        }
        pthread_attr_destroy(&attr);
    }
    if (!ran) body();
}
#endif

// ---- RC54: never tear down while a script worker still runs ----
// A legacy thread_spawn worker shares the run's context_t, dispatch table and
// JIT pages, and runs whenever it gets the context's call_mutex - including
// AFTER the entry returned. A script that returned without joining its
// workers made the host free the code, reset coroutines and destroy the
// context under a running worker (SIGSEGV/SIGABRT in ~30% of runs). The CLI
// therefore records every handle thread_spawn returns (the native is wrapped
// at registration) and, before any teardown, joins each one through the real
// thread_join native while holding the context's call_mutex - the same
// protocol a script join uses (it releases the mutex while it waits). A
// worker's run is bounded by the shared per-call budget and no native blocks
// indefinitely, so the join terminates.
static std::mutex g_cli_workers_mu;
static std::vector<int64_t> g_cli_workers;          // handles not yet host-joined
static std::atomic<void*> g_cli_real_thread_spawn{nullptr};
static std::atomic<void*> g_cli_real_thread_join{nullptr};

extern "C" {
static int64_t ember_cli_thread_spawn(int64_t fn_handle, int64_t arg) {
    auto real = reinterpret_cast<int64_t (*)(int64_t, int64_t)>(
        g_cli_real_thread_spawn.load(std::memory_order_acquire));
    if (!real) return 0;
    const int64_t h = real(fn_handle, arg);
    if (h > 0) {
        std::lock_guard<std::mutex> g(g_cli_workers_mu);
        g_cli_workers.push_back(h);
    }
    return h;
}
}

// Wrap the registered thread_spawn native (same signature, so sema and the
// .em native binding are unchanged) and remember the real thread_join.
static void cli_track_thread_spawns(std::unordered_map<std::string, ember::NativeSig>& natives) {
    auto sit = natives.find("thread_spawn");
    auto jit = natives.find("thread_join");
    if (sit == natives.end() || jit == natives.end()) return;
    if (sit->second.fn_ptr != reinterpret_cast<void*>(&ember_cli_thread_spawn)) {
        g_cli_real_thread_spawn.store(sit->second.fn_ptr, std::memory_order_release);
        sit->second.fn_ptr = reinterpret_cast<void*>(&ember_cli_thread_spawn);
    }
    g_cli_real_thread_join.store(jit->second.fn_ptr, std::memory_order_release);
}

// Join every worker the script spawned (and every worker THEY spawned).
// PRECONDITION: the caller holds the call_mutex of the context thread_init
// registered (the one the workers share), and that context's per-call stack
// state is consistent (normal return, or reset_for_call() after a trap: the
// joiner publishes its GC frame chain to running workers' collectors).
static void cli_join_script_workers() {
    auto join = reinterpret_cast<int64_t (*)(int64_t)>(
        g_cli_real_thread_join.load(std::memory_order_acquire));
    for (;;) {
        std::vector<int64_t> hs;
        {
            std::lock_guard<std::mutex> g(g_cli_workers_mu);
            hs.swap(g_cli_workers);
        }
        if (hs.empty() || !join) return;
        // A handle already joined (by the script) or being joined by another
        // worker returns at once; that worker is itself in the list.
        for (int64_t h : hs) (void)join(h);
    }
}
static void cli_forget_script_workers() {
    std::lock_guard<std::mutex> g(g_cli_workers_mu);
    g_cli_workers.clear();
}

// .em load policy (F90/F117, D1(d)). The v5/v6 IR loader is no proof of memory
// safety and this program has no keyring, so every unsigned .em is refused
// unless the operator passes --allow-unsigned-em (all-IR v5/v6) or
// --allow-raw-em (raw native v1-v4 / v5 is_ir=0, which implies
// --allow-unsigned-em): a script's `link "x.em"`, `--load-em` and the .em
// modules of a pipe alike. A script's link path must also stay inside the
// script's directory unless --link-any-path. --deny-raw-em keeps raw code out
// of --load-em and pipe modules even under --allow-raw-em.
struct CliEmPolicy {
    bool allow_unsigned = false;               // --allow-unsigned-em (or --allow-raw-em)
    bool allow_raw = false;                    // --allow-raw-em
    bool link_any_path = false;                // --link-any-path
    bool deny_raw_operator = false;            // --deny-raw-em
};
static CliEmPolicy g_em_policy;
static ember::ModuleSearchPath g_module_paths;   // --module-path (repeatable)

// Bare-name `link "foo";` that is not already registered: search the
// --module-path dirs for foo.em. Returns 0 = nothing to load (registered, or
// no search path configured: v0.5 host-driven behaviour), 1 = *path set (load
// it through link_em_file), -1 = error in *err.
static int resolve_bare_link(const ember::ModuleRegistry& reg, const std::string& name,
                             std::string& path, std::string* err) {
    if (reg.find_by_name(name) != UINT32_MAX) return 0;
    if (g_module_paths.module_paths().empty()) {
        // Still vet the name so a hostile spelling fails closed.
        return 0;
    }
    if (!ember::ModuleSearchPath::valid_bare_name(name, err)) return -1;
    if (!g_module_paths.resolve(name, path, err)) return -1;
    if (!g_em_policy.allow_unsigned) {
        *err = "unsigned .em script links are disabled by default "
               "(pass --allow-unsigned-em to allow unsigned v5/v6 IR, or --allow-raw-em for raw native code)";
        return -1;
    }
    return 1;
}

// F124: the CLI enters loaded .em code only through ember_call_* with a live
// context_t + trap checkpoint (--load-em, pipe stages) or from JIT code that
// runs in context-register mode (a script `link`, pipe/live compile_script).
// So every load asks the loader to re-emit v5/v6 IR WITH context-register
// budget/depth guards that trap through ember_cli_trap: a runaway loop or
// recursion in a loaded IR module is a recoverable trap (exit 70) instead of
// running unmetered / overflowing the native stack. Raw v1-v4 (and v5
// is_ir=0) code is copied, not re-emitted, so this changes nothing for it.
// --debug (checked arithmetic) for the pipe / live drivers, which compile through
// compile_script and load .em modules without a RunOptions in hand.
static bool g_cli_debug = false;

// `debug` selects which arithmetic mode of .em the loader accepts: a mismatch is
// refused before any code is published (EmArithMode, em_loader.hpp).
static ember::EmLoadPolicy cli_em_policy(uint32_t perms, bool allow_raw, bool debug) {
    ember::EmLoadPolicy p{perms, allow_raw};
    p.allow_unsigned_ir = g_em_policy.allow_unsigned;
    p.arith_mode = debug ? ember::EmArithMode::DebugOnly : ember::EmArithMode::ReleaseOnly;
    p.context_reg_guards = true;
    p.trap_stub = reinterpret_cast<void*>(&ember_cli_trap);
    return p;
}

// A loader refusal that a flag of this program answers (unsigned IR, raw code,
// the arithmetic mode --debug vs release): returns true after printing which
// one, false when `lerr` is some other load error.
static bool report_em_refusal(const std::string& path, const std::string& lerr) {
    const bool built_debug = lerr.find("compiled with --debug") != std::string::npos;
    const bool built_release = lerr.find("compiled without --debug") != std::string::npos;
    const bool raw = lerr.find("allow_raw_x86=true") != std::string::npos;
    if (raw || lerr.find("allow_unsigned_ir=true") != std::string::npos) {
        std::fprintf(stderr, raw
            ? "em: %s holds raw native code, which is refused by default (pass --allow-raw-em if you trust who made it)\n"
            : "em: %s is unsigned, which is refused by default (pass --allow-unsigned-em if you trust who made it)\n",
            path.c_str());
        return true;
    }
    if (!built_debug && !built_release) return false;
    const char* had = built_debug ? "with" : "without";
    std::fprintf(stderr, "em: %s was compiled %s --debug; rebuild it or run %s --debug\n",
                 path.c_str(), had, had);
    return true;
}

// Resolve + vet a script-chosen `link "path"` target. Relative paths resolve
// against the script's directory; the result must be a regular file inside
// that directory tree (symlinks followed) unless --link-any-path. Returns
// false + *err on rejection.
static bool resolve_script_link_path(const std::string& target, const std::string& base_dir,
                                     std::string& out, std::string* err) {
    std::error_code ec;
    fs::path base = fs::weakly_canonical(fs::path(base_dir.empty() ? "." : base_dir), ec);
    if (ec) { if (err) *err = "cannot resolve script directory"; return false; }
    fs::path p(target);
    if (!p.is_absolute() && !(target.size() >= 2 && target[1] == ':') &&
        !(!target.empty() && (target[0] == '/' || target[0] == '\\')))
        p = base / p;
    fs::path canon = fs::weakly_canonical(p, ec);
    if (ec) { if (err) *err = "cannot resolve path"; return false; }
    if (!g_em_policy.link_any_path) {
        fs::path rel = canon.lexically_relative(base);
        if (rel.empty() || rel.is_absolute() || *rel.begin() == "..") {
            if (err) *err = "link path escapes the script's directory (pass --link-any-path to allow)";
            return false;
        }
    }
    if (!fs::is_regular_file(canon, ec)) {
        if (err) *err = "not a regular file";
        return false;
    }
    out = canon.string();
    return true;
}

// ---- Family A: reusable compile-to-entry helper ----
// Extracted from main()'s compile flow so `ember run`, `ember bench`,
// `--emit-em`, `--tick`, and the new `ember test` subcommand all share ONE
// pipeline. The helper takes a file path + RunOptions and returns a RunResult
// with the process exit code. On ALL return paths (success, compile error,
// runtime trap) it frees JIT executable memory + resets the extension host
// stores — critical for `ember test` which calls this N times in one process.
//
// `sema_only` (used by `ember test` for sema-valid/sema-invalid classification):
// stop after sema. Return 0 if sema OK, 2 if lex/parse/import/sema failed.
// No codegen, no call, no stdout output on success.
// Why compile_func + finalize produced no executable. The legacy compile_func
// wrapper drops the structured failure reason (e.g. lowering refused an
// unsupported construct), so on the ERROR path only it is recomputed through
// the checked boundary; the happy path is unchanged. compile never allocates
// exec memory (finalize does), so the extra compile leaks nothing.
static std::string compile_fail_reason(const ember::FuncDecl& fn, const ember::CodeGenCtx& ctx,
                                       const ember::CompiledFn& cf) {
    if (!cf.bytes.empty()) return "alloc_executable failed";
    try {
        ember::CompileResult cr = ember::compile_func_checked(fn, ctx);
        if (!cr.reason.empty()) return "compile failed: " + cr.reason;
    } catch (const std::exception& e) {
        return std::string("compile failed: ") + e.what();
    }
    return "compile produced no code";
}

// K5 check for one dynamic lifecycle routine, which the tick loop calls as
// fn(i64) through ember_call_i64. The routine's slot is script-supplied, so it
// is resolved to a real script function and its declared signature validated
// BEFORE the table is touched. Out of line on purpose (F151): no std::string
// may be alive in the tick loop across the JIT call a trap longjmps out of.
// Returns the validated slot, or -1 after printing why it cannot be called.
static int checked_routine_slot(const ember::Program& prog, int64_t slot64,
                                unsigned long long tick) {
    const int rslot = (slot64 >= 0 && slot64 <= INT32_MAX) ? int(slot64) : -1;
    const ember::FuncDecl* rd = ember::find_func_by_slot(prog, rslot);
    std::string why;
    if (!rd || !ember::host_signature_ok(*rd, ember::HostThunk::I64Arg, &why)) {
        std::fprintf(stderr, "\nember: tick %llu: dynamic routine slot %lld cannot be "
                     "called by the host: %s\n", tick, (long long)slot64,
                     rd ? why.c_str() : "not a script function");
        return -1;
    }
    return rslot;
}

// The code generation level asked for by --jit-level or EMBER_JIT_LEVEL (empty: none, the tree-walking generator). Set once in cli_main.
static std::string g_cli_jit_level;
static std::string g_cli_backend;

struct RunOptions {
    std::string fn_name = "main";
    bool fn_explicit = false;   // --fn was given (emit-em: a bad entry is an error)
    bool dump = false;
    std::string emit_em_path;
    std::string passes_spec;
    // --jit-level / EMBER_JIT_LEVEL (docs/planning/plan_ARM_SPEED.md section 4): the code generation level of the ThinIR emitter, the one the console
    // uses. Empty (the default): the tree-walking generator, as ever. Given (even "0"): the ThinIR backend at that level, so a run of the language
    // suite at a level tests the emitter the console runs.
    std::string jit_level;
    std::string backend;        // "jit" or "interp" (GA-IOS-02)
    // Red 8: ordinary pipeline profiles + fixed root seed. `profile` is the
    // selected built-in profile name ("light"/"balanced"/"heavy") or empty
    // (no profile). `pass_seed` is the fixed root seed for the profile's
    // configured obf factories (0 by default = fully deterministic). The seed
    // only reaches a PROFILE's configured factories: `--pass-seed` without
    // `--profile` is rejected at argument parsing (F140) instead of being
    // silently ignored (bare --passes obf passes use the fixed seed-0
    // legacy defaults).
    std::string profile;
    uint64_t pass_seed = 0;
    bool tick_mode = false;
    int tick_interval_ms = 16;
    int tick_max = 0;
    bool bench_mode = false;
    int bench_iters = 20;
    int bench_warmup = 5;
    bool ffi_mode = false;
    bool allow_io_mode = false;      // --allow-io (alias of --ffi; warns on call_raw/make_executable)
    bool allow_native_code = false;  // --allow-native-code (grants PERM_NATIVE_CODE only)
    uint32_t effective_perms() const {
        return ((ffi_mode || allow_io_mode) ? ember::PERM_FFI : 0u) |
               (allow_native_code ? ember::PERM_NATIVE_CODE : 0u);
    }
    bool sema_only = false;   // ember test: stop after sema, return 0=OK / 2=fail
    bool parse_only = false;  // ember test: stop after parse, return 0=OK / 2=fail
    bool gc_env = false;      // --gc-env: allocate lambda envs on the tracing GC heap
    bool strict_globals = false;  // --strict-globals: a non-foldable global initializer is a sema error
    bool debug = false;           // --debug: signed + - * neg ++ -- += -= *= trap IntegerOverflow
    bool mem_limit_set = false;   // --mem-limit / `// flags: --mem-limit=N`: per-context store byte quota
    uint64_t mem_limit = 0;       // bytes; 0 = unlimited
};

// `status` tells the `ember test` runner HOW the run ended, so a compile
// failure (exit 2) or a trap (exit 70) can never satisfy a `// expect: 2` /
// `// expect: 70` that a script returning that value would (F160). The
// default is NotRun: every early compile/usage-error `return {2}` keeps it.
enum class RunStatus : uint8_t { NotRun = 0, Ran = 1, Trapped = 2 };
struct RunResult {
    int exit_code = 0;
    RunStatus status = RunStatus::NotRun;
    // The entry's return value as its DECLARED type (status == Ran; 0 for a
    // void entry). The `ember test` oracle compares this full value against
    // `// expect: N`, not the 8-bit process exit code.
    int64_t entry_ret = 0;
};

// The value a script entry returned, as its declared return type: a narrow
// integer or bool return only defines the low bits of the GP return register,
// so it is sign-/zero-extended from its width (an i32 -1 is -1, not
// 0x00000000FFFFFFFF). Never changes the low 8 bits (the POSIX exit code).
static int64_t normalize_entry_ret(int64_t raw, const ember::Type& t) {
    if (t.is_bool()) return int64_t(uint64_t(raw) & 0xFF);
    if (!t.is_int()) return raw;
    switch (t.byte_size()) {
    case 1: return t.prim == ember::Prim::I8  ? int64_t(int8_t(raw))  : int64_t(uint8_t(raw));
    case 2: return t.prim == ember::Prim::I16 ? int64_t(int16_t(raw)) : int64_t(uint16_t(raw));
    case 4: return t.prim == ember::Prim::I32 ? int64_t(int32_t(raw)) : int64_t(uint32_t(raw));
    default: return raw;
    }
}

static RunResult run_ember_file(const std::string& file, const RunOptions& opts) {
    using namespace ember;

    // Declare fns early so do_cleanup can capture it by reference. On early
    // return paths (lex/parse/sema errors) fns is empty — the free loop is a
    // no-op, but the extension reset still runs (safe on empty stores; ensures
    // `ember test`'s N-th call starts from clean extension state).
    std::vector<CompiledFn> fns;
    auto do_cleanup = [&]() {
        for (auto& fn : fns) if (fn.exec) free_executable(fn.exec);
        ext_vec::reset(); ext_quat::reset(); ext_mat::reset();
        ext_string::reset(); ext_array::reset(); ember::ext_map::reset();
        ember::ext_sync::reset();
        ember::ext_lifecycle::reset();
        ember::ext_io::reset();
        ember::ext_coroutine::coroutine_reset();
        ember::ext_thread::thread_reset();
        cli_forget_script_workers();   // RC54: every exit path joined them already
#if !defined(EMBER_NO_JIT) && !defined(EMBER_WASM_INTERP)
        ember::ext_call_raw::reset();  // stateless (no-op), for symmetry
#endif
        ember::ext_gc::gc_reset();     // clear the GC heap + roots (lambda envs)
        // ext_math is stateless (no reset()).
    };

    if (!fs::exists(file)) {
        std::fprintf(stderr, "ember: no such file: %s\n", file.c_str());
        do_cleanup(); return {2};
    }

    // ---- read + resolve imports (textual `import "path";` inlining) ----
    std::string raw = read_file(file.c_str());
    if (raw.empty() && fs::file_size(file) == 0) {
        // empty file is valid (will fail at parse with a clearer message).
    // (raw.empty() && file_size>0 can't happen - read_file covers that.)
    } else if (raw.empty()) {
        std::fprintf(stderr, "ember: cannot read '%s'\n", file.c_str()); do_cleanup(); return {2};
    }
    std::string base_dir = fs::path(file).parent_path().string();
    std::unordered_set<std::string> seen;
    ember::SourceMap smap;
    std::string src;
    try {
        std::string canon = fs::weakly_canonical(fs::path(file)).string();
        seen.insert(canon);
        src = resolve_imports(raw, base_dir, seen, &smap, file);
    } catch (const std::exception& e) {
        if (g_cli_diag_format != ember::diag::Format::Human) {
            emit_raw_diag(ember::diag::Severity::Error, "import", smap.err_line ? smap.err_file : file, smap.err_line, 0, e.what());
        } else if (smap.err_line)
            std::fprintf(stderr, "ember: import error: %s:%u: %s\n", smap.err_file.c_str(), smap.err_line, e.what());
        else
            std::fprintf(stderr, "ember: import error: %s\n", e.what());
        do_cleanup(); return {2};
    }

    // ---- lex ----
    auto lr = tokenize(src, file.c_str());
    if (!lr.ok) {
        if (g_cli_diag_format != ember::diag::Format::Human)
            emit_structured_diag(ember::diag::Severity::Error, "lex", smap, lr.err_line, lr.err_col, lr.error);
        else
            std::fprintf(stderr, "ember: lex error: %s\n",
                         format_diag(smap, lr.err_line, lr.err_col, lr.error).c_str());
        do_cleanup(); return {2};
    }

    // ---- parse ----
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) {
        if (g_cli_diag_format != ember::diag::Format::Human) {
            if (pr.errors.empty()) {
                emit_structured_diag(ember::diag::Severity::Error, "parse", smap, pr.err_line, pr.err_col, pr.error);
            } else {
                for (const auto& e : pr.errors)
                    emit_structured_diag(ember::diag::Severity::Error, "parse", smap, e.line, e.col, e.msg);
            }
        } else {
            std::fprintf(stderr, "ember: parse error: %s\n", parse_diag_text(smap, pr).c_str());
        }
        do_cleanup(); return {2};
    }
    if (pr.program.funcs.empty()) {
        std::fprintf(stderr, "ember: no functions in '%s'\n", file.c_str()); do_cleanup(); return {2};
    }

    // ---- parse-only mode: `ember test` parse-only classification ----
    // Stop after parse (no sema, no codegen). Return 0 (OK) if we got here
    // without a lex/parse/import error, 2 if an earlier stage failed (those
    // paths already returned). Used for valid_* files that parse OK but may
    // have sema issues (the bash script only parse-checks these).
    if (opts.parse_only) {
        do_cleanup();
        return {0};
    }

    // ---- slot assignment (mirror em_roundtrip_test + prism_script_host) ----
    // Tier 1 namespaces: namespaced fns are only accessible via the qualified
    // name (Ns::fn), not the bare name. This avoids slot collisions between a
    // top-level fn and a namespaced fn with the same short name (shared
    // helper, also used by ember_bundle / game_host / the VST3 host — F89).
    std::unordered_map<std::string, int> slots = assign_script_slots(pr.program);

    // ---- register ALL eight extensions: natives + overloads ----
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    register_standard_bindings(natives,&overloads);
    // array, math, sync, and lifecycle expose natives but no operators.
    if (opts.sema_only) {
        // Slice-escape safety Stage 2 (C3) test surface, mirroring
        // examples/sema_check.cpp: never executed (sema_only stops before
        // codegen), so `ember test` checks the retain rule instead of
        // passing on "unknown function".
        NativeSig s;
        s.name = "test_retain_slice";
        s.fn_ptr = nullptr;
        s.ret = type_i64();
        s.params.push_back(make_slice(std::make_shared<Type>(make_prim(Prim::U8))));
        s.permission = 0;
        s.retains = true;
        natives[s.name] = std::move(s);
    }

    // ---- struct layouts + string key + sema ----
    auto struct_layouts = build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0xA5;

    // ---- v0.5 live-module link resolution (docs/MODULES.md §5) ----
    ModuleRegistry registry(64);
    std::vector<LoadedModule> linked_ems;
    linked_ems.reserve(pr.program.links.size());
    ModuleExportTable module_exports;
    for (const auto& ld : pr.program.links) {
        if (ld.is_file) {
            // F90/F117/D1(d): the path comes from the (untrusted) script.
            // Confine it + require a regular file, refuse unsigned .em links
            // unless the operator passed --allow-unsigned-em (or --allow-raw-em),
            // and only accept raw native code with --allow-raw-em.
            std::string path, perr;
            if (!resolve_script_link_path(ld.target, base_dir, path, &perr)) {
                std::fprintf(stderr, "ember: link '%s' rejected: %s\n", ld.target.c_str(), perr.c_str());
                do_cleanup(); return {2};
            }
            if (!g_em_policy.allow_unsigned) {
                std::fprintf(stderr,
                    "ember: link '%s' rejected: unsigned .em script links are disabled by default "
                    "(pass --allow-unsigned-em to allow unsigned v5/v6 IR, or --allow-raw-em for raw native code)\n",
                    ld.target.c_str());
                do_cleanup(); return {2};
            }
            linked_ems.emplace_back();
            std::string lerr;
            EmLoadPolicy em_policy = cli_em_policy(opts.effective_perms(),
                                                   g_em_policy.allow_raw, opts.debug);
            if (!link_em_file(registry, path.c_str(), ld.alias, linked_ems.back(), &lerr, &natives, nullptr, &em_policy)) {
                if (!report_em_refusal(path, lerr))
                    std::fprintf(stderr, "ember: link '%s' failed: %s\n", ld.target.c_str(), lerr.c_str());
                do_cleanup(); return {2};
            }
            uint32_t id = registry.find_by_name(ld.alias);
            add_exports(module_exports, ld.alias, build_em_exports(linked_ems.back(), id));
        } else {
            std::string path, perr;
            int rr = resolve_bare_link(registry, ld.target, path, &perr);
            if (rr < 0) {
                std::fprintf(stderr, "ember: link '%s' rejected: %s\n", ld.target.c_str(), perr.c_str());
                do_cleanup(); return {2};
            }
            if (rr == 1) {
                ember::ModuleSearchPath::Guard g(g_module_paths, ld.target);
                if (!g.ok()) { std::fprintf(stderr, "ember: link '%s' rejected: circular link\n", ld.target.c_str()); do_cleanup(); return {2}; }
                linked_ems.emplace_back();
                std::string lerr;
                EmLoadPolicy em_policy = cli_em_policy(opts.effective_perms(),
                                                       g_em_policy.allow_raw, opts.debug);
                if (!link_em_file(registry, path.c_str(), ld.alias, linked_ems.back(), &lerr, &natives, nullptr, &em_policy)) {
                    if (!report_em_refusal(path, lerr))
                        std::fprintf(stderr, "ember: link '%s' failed: %s\n", ld.target.c_str(), lerr.c_str());
                    do_cleanup(); return {2};
                }
                uint32_t id = registry.find_by_name(ld.alias);
                add_exports(module_exports, ld.alias, build_em_exports(linked_ems.back(), id));
            }
        }
    }

    SemaResult sr;
    SemaLimits sema_limits;
    sema_limits.gc_env = opts.gc_env;
    sema_limits.strict_globals = opts.strict_globals;
    sema_limits.checked_arith = opts.debug;
    try {
        sr = sema(pr.program, natives, slots, opts.effective_perms(),
                  &overloads, &struct_layouts, &module_exports, &sema_limits);
    } catch (const safety::DepthLimitExceeded& e) {
        std::fprintf(stderr, "ember: fatal: %s\n", e.what());
        do_cleanup(); return {2};
    }
    if (!sr.ok) {
        if (g_cli_diag_format != ember::diag::Format::Human) {
            for (auto& e : sr.errors)
                emit_structured_diag(ember::diag::Severity::Error, "sema", smap, e.line, e.col, e.msg);
        } else {
            std::fprintf(stderr, "ember: sema errors (%zu):\n", sr.errors.size());
            for (auto& e : sr.errors) std::fprintf(stderr, "  %s\n", format_diag(smap, e.line, e.col, e.msg).c_str());
        }
        do_cleanup(); return {2};
    }
    // Non-fatal deprecation warnings (e.g. `auto` -> use `let x = expr;`).
    if (!sr.warnings.empty()) {
        if (g_cli_diag_format != ember::diag::Format::Human) {
            for (auto& w : sr.warnings)
                emit_structured_diag(ember::diag::Severity::Warning, "sema", smap, w.line, w.col, w.msg);
        } else {
            std::fprintf(stderr, "ember: sema warnings (%zu):\n", sr.warnings.size());
            for (auto& w : sr.warnings) std::fprintf(stderr, "  %s\n", format_diag(smap, w.line, w.col, w.msg).c_str());
        }
    }
    // GA-SAFE-04: one-release deprecation warning before --allow-io narrows
    // off native code (call_raw / make_executable).
    if (opts.allow_io_mode && !opts.ffi_mode && !opts.allow_native_code &&
        !sr.first_native_code_call.empty()) {
        std::string msg = "--allow-io is deprecated for native code ('" +
                          sr.first_native_code_call +
                          "'); pass --allow-native-code (or --ffi) instead";
        if (g_cli_diag_format != ember::diag::Format::Human) {
            emit_structured_diag(ember::diag::Severity::Warning, "perms", smap, 0, 0, msg);
        } else {
            std::fprintf(stderr, "ember: warning: %s\n", msg.c_str());
        }
    }

    // ---- sema-only mode: `ember test` sema-valid/sema-invalid classification ----
    // Stop after sema. Return 0 (OK) if we got here without a compile error,
    // 2 if any earlier stage failed (those paths already returned). No
    // codegen, no call, no stdout output — the test runner prints TAP lines.
    if (opts.sema_only) {
        do_cleanup();
        return {0};
    }

    // ---- globals block (TYPED layout, chunk c3; sized from declared globals) ----
    GlobalsBlock gb;
    HostGlobalsLayout tgl;
    {
        std::string lerr;
        if (!compute_host_globals_layout(pr.program, struct_layouts, tgl, &lerr)) {
            std::fprintf(stderr, "ember: globals layout error: %s\n", lerr.c_str());
            do_cleanup(); return {2};
        }
    }
    {
        // Bare + `Ns::` keys, never overwriting (K6: two globals sharing a
        // bare name used to alias one slot).
        std::string rerr;
        if (!register_host_globals(pr.program, tgl, gb, &rerr)) {
            std::fprintf(stderr, "ember: globals layout error: %s\n", rerr.c_str());
            do_cleanup(); return {2};
        }
    }
    std::vector<uint8_t> gb_store(size_t(tgl.total_size), 0);
    gb.base = int64_t(gb_store.data());
    // growable lists: the store owns every block, lives as long as the globals block (declared after it, so it goes first)
    std::unique_ptr<ember::ListStore> list_store;
    {
        auto lp = ember::list_places(pr.program, gb.offsets, struct_layouts);
        if (!lp.empty())
            list_store = std::make_unique<ember::ListStore>(
                gb_store.data(), gb_store.size(), std::move(lp), nullptr,
                std::getenv("EMBER_LIST_GUARD") ? &ember::list_guard_allocator() : nullptr);   // EMBER_LIST_GUARD: tests
    }
    g_globals_for_codegen = nullptr;
    auto string_alloc_thunk = [](const char* bytes, int64_t len) -> int64_t {
        return ember::ext_string::alloc(std::string(bytes, size_t(len > 0 ? len : 0)));
    };
    GlobalInitCtx gic{gb_store, gb.index, gb.types};
    gic.string_alloc_fn = string_alloc_thunk;
    gic.offsets = &gb.offsets;
    gic.sizes = &gb.sizes;
    gic.backing_offsets = &tgl.backing_offsets;
    gic.structs = &struct_layouts;
    eval_global_initializers(pr.program, gic);

    // ---- precise GC: build the typed-global GC-root descriptor ----
    // Lists the byte offsets of GC-pointer words in the globals block (the
    // env_ptr half of every lambda-typed global, at offset+8). Attached to the
    // context before the call so the collector's trace callback roots them.
    ember::gc::GcGlobalRoots gc_global_roots;
    gc_global_roots.base = uint64_t(gb.base);
    for (const auto& g : pr.program.globals) {
        if (!g.ty) continue;
        auto oit = gb.offsets.find(g.key());
        if (oit != gb.offsets.end()) {
            collect_gc_ref_offsets(g.ty.get(), int32_t(oit->second), &struct_layouts,
                                   gc_global_roots.offs);
        }
    }

    // ---- dispatch table + codegen ctx (mirrors em_roundtrip_test) ----
    DispatchTable table(pr.program.funcs.size());
    CodeGenCtx ctx;
    ctx.checked_arith = opts.debug;   // --debug: signed arithmetic traps IntegerOverflow
    if (!opts.jit_level.empty()) {
        std::string lerr;
        int level = 0;
        if (!ember::apply_codegen_spec(ctx, opts.jit_level, &level, &lerr)) {
            std::fprintf(stderr, "ember: --jit-level: %s\n", lerr.c_str());
            do_cleanup(); return {2};
        }
        ctx.enable_ir_backend = true;
    }
    // GA-DIAG-04: --debug also records pc -> line tables so a runtime trap names file:line:col.
    ctx.debug_trap_locs = opts.debug;
    if (opts.debug) ctx.debug_source_map = std::make_shared<ember::SourceMap>(smap);
    ctx.globals_base = gb.base;
    ctx.globals_index = &gb.index;
    ctx.globals_types = &gb.types;
    ctx.globals_offsets = &gb.offsets;
    ctx.dispatch_base = int64_t(table.base());
    ctx.natives = &natives;
    ctx.script_slots = &slots;
    ctx.structs = &struct_layouts;
    ctx.registry_base = int64_t(registry.base());
    // Red 9 host boundary: the __main__ module-registry entry is published
    // ONLY after every function has compiled + finalized. The no-profile /
    // no-pass (legacy) path registers __main__ here (before compile) and uses
    // the existing compile_func loop; the --profile / --passes (required)
    // path DEFERS the __main__ registration to compile_publish_module_checked's
    // publication step so a compile/finalize failure leaves the registry +
    // dispatch table byte-for-byte unchanged (no partial record visible).
    // registry_base + dispatch_base are the STABLE bases baked into the JIT'd
    // code (both stable from construction), so deferring the __main__ ENTRY
    // does not move any baked address.
    const bool needs_recipe = !opts.passes_spec.empty() || !opts.profile.empty();
    std::string reg_err;
    uint32_t self_id = UINT32_MAX;
    if (!needs_recipe) {
        self_id = registry.register_module("__main__", table.base(), &reg_err);
        (void)self_id;
        // X1 redesign: publish __main__'s dispatch-table slot count so a loaded v5
        // .em that calls back into the host via CallCrossModule range-checks its
        // slot against the REAL host dispatch size at load time.
        registry.set_dispatch_slot_count(self_id, int64_t(table.slots.size()));
    }

    // ---- v0.4/v1.0 safe-execution context ----
    context_t ectx;
    ectx.budget_remaining = g_cli_call_budget;
    ectx.max_call_depth = cli_stack_depth_limit();   // RC54: what this stack can hold
    ectx.has_checkpoint = false;
    // GA-SAFE-03: extension stores charge this context's quota. Declared in the
    // frame that owns the setjmp checkpoint (a trap longjmp lands inside it).
    cli_apply_mem_limit(ectx, opts.mem_limit_set, opts.mem_limit);
    ember::StoreContextScope store_scope(&ectx);
    if (opts.emit_em_path.empty()) ctx.trap_stub = reinterpret_cast<void*>(&ember_cli_trap);
    // RC68: emit-em writes a v5 module whose functions carry ThinIR (is_ir=1),
    // which every loader re-emits with ITS OWN guards (context-register budget
    // / depth checks, its trap stub, its call-target allowlists): a runaway
    // loop or a bounds trap in a loaded module is a recoverable exit 70, and
    // the loader checks each record's signature against its IR. Only a
    // function that cannot be serialized as IR (and every function of a
    // --passes/--profile build, whose optimized/obfuscated code the IR would
    // not reproduce) is written as raw native code (is_ir=0 / v3).
    // F118: that raw code is copied, never re-emitted, so its guards must be
    // position-independent to survive serialization. Context-register mode
    // reads the budget/depth counters through x19/r14 = the context_t* every
    // host call thunk (ember_call_void/_i64) installs, so the emitted budget
    // and depth checks ARE enforced by --load-em / pipe / a JIT `link` caller.
    // There is no trap stub in raw code (a stub pointer is process-local), so
    // a guard that fires there executes udf/ud2 and the LOADING process dies
    // with SIGILL — bounded, but not a recoverable exit 70. The process-local
    // fn-reference allowlist is not baked either (indirect-call provenance is
    // unchecked in raw code).
    ctx.use_context_reg = true;
    ctx.safe_defaults();
    ctx.max_call_depth = ectx.max_call_depth;
    std::vector<uint8_t> fn_allowlist = build_fn_allowlist(slots, int(slots.size()));
    if (opts.emit_em_path.empty()) {
        ctx.fn_allowlist_base = int64_t(fn_allowlist.data());
        ctx.fn_slot_count = int64_t(slots.size());
    }

    // #21 coroutines: register the context + dispatch table the coroutine
    // natives call into, + convert the calling thread to a fiber (fibers
    // require the thread to be a fiber first so GetCurrentFiber() returns the
    // caller's fiber — coroutine_next uses it as the yield switch-back
    // target). Only in the JIT run path (emit-em is a pre-compile, no run).
    if (opts.emit_em_path.empty()) {
        ember::ext_coroutine::coroutine_init(&ectx, table.base(), int64_t(slots.size()));
        ember::ext_thread::thread_init(&ectx, table.base(), int64_t(slots.size()));
        // #20 GC-managed lambda envs: allocate the thread-local GcHeap so
        // __ember_gc_alloc_env has a heap to allocate on when use_gc_env is
        // set. Init unconditionally (cheap; idempotent) so the heap is ready
        // even if only some functions use GC envs.
        ember::ext_gc::gc_init();
    }
    ctx.use_gc_env = opts.gc_env || pr.program.uses_gc_heap;

    // Stage C: --passes <spec>  +  Red 8: --profile <name> [--pass-seed <u64>]
    //
    // Profiles are ORDINARY NAMED RECIPES expanded through the existing
    // EmberPassRegistry + build_pipeline_from_string into a fresh
    // EmberPassManager — no hidden pass-manager modes. Selecting a profile
    // configures the obf factories with the profile's options (derived from the
    // fixed root seed) ONLY AFTER the seed/options overrides are resolved, then
    // expands the profile's recipe. An explicit `--passes` REPLACES the selected
    // profile recipe while retaining the profile's options/seed (the obf factories
    // stay configured by the profile's options so a profile-selected seed still
    // drives diversification in the explicit recipe's obf passes). Neither
    // option silently appends or alters instrumentation. With no profile and no
    // --passes the pass manager stays empty (the existing no-pass behavior is
    // preserved exactly).
    EmberPassRegistry pass_reg;
    ext_opt::register_passes(pass_reg);
    // Configure the obf factories: if a profile is selected, use the profile's
    // options (seed-bound); otherwise use the deterministic defaults so an
    // explicit --passes recipe resolves obf names the way it always has.
    PolymorphicPassOptions obf_options;
    std::string profile_recipe;  // the profile's recipe (empty if no profile)
    bool profile_selected = !opts.profile.empty();
    if (profile_selected) {
        PipelineProfileRegistry preg;
        ExtensionStatus pst = register_builtin_profiles(preg, opts.pass_seed);
        if (!bool(pst)) {
            std::fprintf(stderr, "ember: --profile: internal error: %s\n",
                          pst.error ? pst.error->message.c_str() : "unknown");
            do_cleanup(); return {2};
        }
        const PipelineProfile* prof = preg.get(opts.profile);
        if (!prof) {
            std::fprintf(stderr, "ember: --profile: unknown profile '%s' "
                          "(expected light, balanced, or heavy)\n",
                          opts.profile.c_str());
            do_cleanup(); return {2};
        }
        obf_options = prof->options;
        profile_recipe = prof->recipe;
        if (prof->is_experimental) {
            std::fprintf(stderr, "ember: --profile: note: '%s' is an experimental "
                          "profile (bounded higher density)\n", opts.profile.c_str());
        }
        ext_obf::register_passes(pass_reg, obf_options);
    } else {
        ext_obf::register_passes(pass_reg);  // deterministic defaults
    }
    EmberPassManager pass_pm;
    // Decide the effective recipe. An explicit --passes REPLACES the profile
    // recipe (the profile's options/seed are retained for the obf factories).
    // If only a profile is selected, the profile recipe is the pipeline. If
    // neither is given, the pass manager stays empty.
    std::string effective_recipe;
    bool have_recipe = false;
    if (!opts.passes_spec.empty()) {
        // Explicit --passes replaces the profile recipe; the profile's options
        // already configured the obf factories above (profile_selected branch).
        effective_recipe = opts.passes_spec;
        have_recipe = true;
    } else if (profile_selected) {
        effective_recipe = profile_recipe;
        have_recipe = true;
    }
    if (have_recipe) {
        std::string pass_err;
        if (!build_pipeline_from_string(effective_recipe, pass_reg, pass_pm, &pass_err)) {
            std::fprintf(stderr, "ember: %s: %s\n",
                          opts.passes_spec.empty() ? "--profile" : "--passes",
                          pass_err.c_str());
            do_cleanup(); return {2};
        }
        ctx.pass_manager = &pass_pm;
        ctx.enable_ir_backend = true;
        ctx.enable_regalloc = true;  // regalloc runs once after the whole pass pipeline
        // run_ember_file is a one-shot static compile (run/test/bench); live
        // reload (`ember live`) uses compile_script and keeps this false.
        ctx.inline_assume_static_module = true;
    }

    // ---- compile + finalize + publish each function ----
    // Red 9 host boundary: the --profile / --passes (required) path uses
    // compile_publish_module_checked — compile_func_checked for EVERY fn,
    // private staged ownership, atomic publication of the dispatch slots +
    // __main__ registry metadata only after every fn compiled + finalized.
    // On any required failure it frees every staged exec allocation and
    // leaves the dispatch table + registry + name state byte-for-byte
    // unchanged (the structured ModuleBuildReport records per-function
    // compile/validation/regalloc/emission/finalization/publication status,
    // proving a validation failure reached none of the later stages).
    //
    // TreeWalker rejection: a named --profile is a REQUIRED optimized build —
    // a CompileBackend::TreeWalker fallback is a hard failure (the IR backend
    // is required for every fn in a profile build). Bare --passes (the pass-
    // VALIDATION path, e.g. optimization_validation.ember) intentionally
    // exercises features that lower to the tree-walker (for-each, match,
    // structs); the passes still run on the IR-backend functions and the
    // tree-walker functions run unoptimized, so a tree-walker fallback is
    // ACCEPTED for bare --passes (reject_trewalker = profile-selected only).
    // This preserves the documented pass-validation semantics (validation
    // returns 177) while a named profile enforces the optimized-build contract.
    // The no-profile / no-pass (legacy) path keeps the existing compile_func +
    // inline finalize + table.set loop (behavior unchanged; __main__ was
    // registered before compile in that path).
    // GA-IOS-02: interpreter backend (`--backend interp` / EMBER_BACKEND=interp / EMBER_NO_JIT default).
    if (opts.backend == "interp" && opts.emit_em_path.empty()) {
        auto sit = slots.find(opts.fn_name);
        if (sit == slots.end()) {
            std::fprintf(stderr, "ember: entry function '%s' not found\n", opts.fn_name.c_str());
            do_cleanup(); return {2};
        }
        const FuncDecl* entry_decl = find_func_by_slot(pr.program, sit->second);
        {
            std::string why;
            if (!entry_decl || !host_signature_ok(*entry_decl, HostThunk::Void, &why)) {
                std::fprintf(stderr, "ember: entry function '%s' cannot be called by the host: %s\n",
                             opts.fn_name.c_str(), entry_decl ? why.c_str() : "no declaration");
                do_cleanup(); return {2};
            }
        }
        ctx.debug_trap_locs = opts.debug;
        std::vector<ThinFunction> thfs(pr.program.funcs.size());
        InterpDispatch idisp(slots.size(), nullptr);
        EmberAnalysisManager am;
        for (size_t fi = 0; fi < pr.program.funcs.size(); ++fi) {
            auto& fn = pr.program.funcs[fi];
            thfs[fi] = lower_function(fn, ctx);
            if (thfs[fi].non_serializable && thfs[fi].blocks.empty()) {
                std::fprintf(stderr, "ember: --backend interp: cannot lower '%s'\n", fn.name.c_str());
                do_cleanup(); return {2};
            }
            if (ctx.pass_manager) {
                PassRunReport st = ctx.pass_manager->run_checked(thfs[fi], am);
                if (st.stop_reason != PassStopReason::Completed &&
                    st.stop_reason != PassStopReason::Converged) {
                    std::fprintf(stderr, "ember: --backend interp: pass failed for '%s': %s\n",
                                 fn.name.c_str(), st.error.c_str());
                    do_cleanup(); return {2};
                }
            }
            if (size_t(fn.slot) < idisp.size()) idisp[size_t(fn.slot)] = &thfs[fi];
        }
        if (size_t(sit->second) >= idisp.size() || !idisp[size_t(sit->second)]) {
            std::fprintf(stderr, "ember: entry '%s' did not lower\n", opts.fn_name.c_str());
            do_cleanup(); return {2};
        }
        if (opts.gc_env) ectx.gc_frame_head = nullptr;
        ember::ext_gc::gc_attach_context(&ectx, gc_global_roots.empty() ? nullptr : &gc_global_roots);
        ectx.call_mutex.lock();
        prepare_outer_call(ectx);
        bool trapped = false;
        int64_t entry_ret = interpret_thin_i64_safe(*idisp[size_t(sit->second)], idisp, ctx, &ectx, nullptr, 0, &trapped);
        const bool pending_after = ectx.pending_trap != ember::TrapReason::None;
        const std::string trap_detail = ember::effective_trap_detail(ectx);
        const ember::TrapReason trap_reason = ember::effective_trap(ectx);
        const ember::TrapLocation trap_loc = ember::effective_trap_loc(ectx);
        if (trapped || pending_after) ectx.reset_for_call();
        cli_join_script_workers();
        ectx.call_mutex.unlock();
        ember::ext_gc::gc_detach_context(&ectx);
        ectx.has_checkpoint = false;
        if (trapped || pending_after) {
            cli_print_trap(trap_detail, trap_reason, trap_loc);
            do_cleanup();
            return {70, RunStatus::Trapped, 0};
        }
        const bool returns_void = !entry_decl->ret || entry_decl->ret->is_void();
        int exit_code = 0;
        if (returns_void) entry_ret = 0;
        else {
            exit_code = int(uint64_t(entry_ret) & 0x7fffffff);
            entry_ret = normalize_entry_ret(entry_ret, *entry_decl->ret);
        }
        do_cleanup();
        return {exit_code, RunStatus::Ran, entry_ret};
    }

    fns.reserve(pr.program.funcs.size());
    if (needs_recipe) {
        std::string mb_err;
        ModuleBuildReport mb = compile_publish_module_checked(
            pr.program.funcs, slots, ctx, table, registry,
            "__main__", fns, /*reject_trewalker=*/profile_selected, &mb_err);
        if (!mb.ok) {
            // The helper freed every staged exec allocation; the dispatch
            // table + registry are unchanged. Report the first failure with
            // the per-function stage evidence so a host can see WHICH fn +
            // WHICH stage failed (compile / checked-passes / pre-emit-verify /
            // emission / finalize / publication / trewalker-fallback).
            std::fprintf(stderr, "ember: %s\n", mb.fail_reason.c_str());
            for (const auto& fr : mb.fn_reports) {
                if (!fr.compile_ok || !fr.first_failure.empty()) {
                    std::fprintf(stderr, "ember:   %s: backend=%d first_failure=%s reason=%s\n",
                                 fr.name.c_str(), int(fr.backend),
                                 fr.first_failure.c_str(), fr.reason.c_str());
                }
            }
            do_cleanup(); return {2};
        }
        // Publication succeeded: dispatch slots + __main__ registry metadata
        // are committed. fns holds the caller-owned finalized CompiledFns.
    } else {
        try {
            for (auto& fn : pr.program.funcs) {
                CompiledFn cf = compile_func(fn, ctx);
                if (!finalize(cf)) {
                    std::fprintf(stderr, "ember: %s for %s\n",
                                 compile_fail_reason(fn, ctx, cf).c_str(), fn.name.c_str());
                    do_cleanup(); return {2};
                }
                table.set(fn.slot, cf.entry);
                fns.push_back(std::move(cf));
            }
        } catch (const safety::DepthLimitExceeded& e) {
            std::fprintf(stderr, "ember: fatal: %s\n", e.what());
            do_cleanup(); return {2};
        }
    }

    // ---- v0.5 --emit-em: pre-compile the parsed module to a .em bundle ----
    if (!opts.emit_em_path.empty()) {
        // A growable list lives in memory its module's host owns (a ListStore); a .em file holds no such memory, and a
        // loader offers no list natives. Refuse here, with the way round, instead of writing a file nobody can load.
        for (const StructDecl& sd : pr.program.structs)
            if (sd.synthesized && ember::tc::is_growable_name(sd.name)) {
                std::fprintf(stderr, "ember: the growable %s `%s` cannot be written to a .em file: a .em module has no memory "
                                     "for lists and maps. Use a bounded list `T[..N]`, or run the script from source.\n",
                             ember::tc::is_map_name(sd.name) ? "map" : "list", sd.name.c_str());
                do_cleanup(); return {2};
            }
        EmModule mod;
        mod.checked_arith = opts.debug;   // header flag EM_FLAG_CHECKED_ARITH
        if (opts.debug) {
            mod.debug_info = std::make_shared<EmDebugInfo>();
            mod.debug_info->smap = ctx.debug_source_map;
        }
        mod.functions.reserve(fns.size());
        const std::vector<uint8_t>& globals_bytes = gb_store;
        size_t raw_fns = 0;
        std::string first_raw;   // the first function kept as raw code, and why
        for (size_t fi=0; fi<fns.size(); ++fi) {
            const auto& cf=fns[fi];
            const auto& decl=pr.program.funcs[fi];
            EmFunctionRecord rec;
            rec.name = cf.name;
            rec.slot_index = uint32_t(decl.slot);
            // RC68/R6: the DECLARED signature; the loader rejects a v5 IR
            // record whose IR does not match it.
            rec.signature.ret=decl.ret?*decl.ret:Type{};
            for(const auto& p:decl.params)rec.signature.params.push_back(p.ty?*p.ty:Type{});
            // RC68: ship ThinIR when the function serializes (never for a
            // --passes/--profile build: see the note at the ctx setup).
            std::string why_raw = needs_recipe ? "a --passes/--profile build keeps its compiled code" : "";
            if (!needs_recipe) {
                try {
                    ThinFunction thf = lower_function(decl, ctx);
                    std::string serr;
                    if (thf.blocks.empty())
                        why_raw = thf.non_serializable_reason.empty() ? "lowering produced no IR"
                                                                      : thf.non_serializable_reason;
                    else if (!thf.non_serializable_reason.empty())
                        why_raw = thf.non_serializable_reason;
                    else if (!serialize_thin_function(thf, rec.ir_blob, &serr)) {
                        rec.ir_blob.clear();
                        why_raw = serr.empty() ? "IR serialization failed" : serr;
                    }
                } catch (const std::exception& e) {
                    rec.ir_blob.clear();
                    why_raw = e.what();
                }
            }
            if (rec.ir_blob.empty()) {
                ++raw_fns;
                if (first_raw.empty()) first_raw = cf.name + " (" + why_raw + ")";
            }
            // The raw native body is always recorded too: it is the whole
            // module if the v3 fallback below is taken (the v5 copy strips it
            // from every IR record).
            rec.code = cf.bytes;
            rec.rodata = cf.rodata;
            rec.non_serializable_reason = cf.non_serializable_reason;
            for (const auto& af : cf.abs_fixups) { EmReloc r; r.offset = af.code_offset; r.kind = uint8_t(af.kind); r.addend=af.addend; rec.relocs.push_back(r); }
            for(const auto& nf:cf.native_fixups){EmNativeBinding b;b.offset=nf.code_offset;b.name=nf.name;b.signature.ret=nf.ret;b.signature.params=nf.params;rec.native_bindings.push_back(std::move(b));}
            if (opts.debug && mod.debug_info && cf.debug_locs && !cf.debug_locs->entries.empty()) {
                EmFnDebugLocs dt;
                dt.slot_index = rec.slot_index;
                dt.entries.reserve(cf.debug_locs->entries.size());
                for (const auto& e : cf.debug_locs->entries) dt.entries.push_back({e.off, e.line, e.col});
                mod.debug_info->fns.push_back(std::move(dt));
            }
            mod.functions.push_back(std::move(rec));
        }
        mod.globals = globals_bytes;
        uint32_t entry_slot = EM_NO_ENTRY;
        for (const auto& fn : pr.program.funcs) for (const auto& a : fn.annotations) if (a.name == "entry") { entry_slot = uint32_t(fn.slot); break; }
        if (entry_slot == EM_NO_ENTRY) { auto sit2 = slots.find("main"); if (sit2 != slots.end()) entry_slot = uint32_t(sit2->second); }
        mod.entry_slot = entry_slot;
        // K5 at build time (K5-10): --load-em and the bundle stub call the
        // recorded entry through ember_call_void and refuse any other shape at
        // load. Say so now instead of writing an artifact whose entry no host
        // will call. A warning, not an error: a library module (called only
        // through `link`) has no host entry to satisfy.
        if (entry_slot != EM_NO_ENTRY) {
            const FuncDecl* ed = find_func_by_slot(pr.program, int(entry_slot));
            std::string why;
            if (ed && !host_signature_ok(*ed, HostThunk::Void, &why))
                std::fprintf(stderr, "ember: warning: the module entry '%s' (slot %u) cannot be called "
                             "by --load-em or a bundle stub: %s\n",
                             ed->name.c_str(), entry_slot, why.c_str());
        }
        mod.name_table.reserve(pr.program.funcs.size());
        // Export table: a namespaced fn is exported ONLY under its qualified
        // `Ns::f` name (F89: under the bare name, a namespaced fn declared
        // first took over `l::f` link calls and the `--fn f` lookup of a
        // top-level `f`). Compiler-generated lambda bodies are never exports.
        for (const auto& fn : pr.program.funcs)
            if (fn.is_exported && !fn.is_lambda)
                mod.name_table.push_back({fn.ns.empty() ? fn.name : fn.ns + "::" + fn.name,
                                          uint32_t(fn.slot)});
        std::string werr;
        // RC68: v5 (IR + per-function raw fallback) when any function carries
        // IR AND this process's loader accepts the result: the module is
        // trial-loaded here with the CLI's own --load-em natives and policy
        // (exec pages allocated and freed, nothing runs), so an IR shape the
        // loader cannot re-emit yet (e.g. a by-value struct call) falls back
        // to the raw v3 container this command always wrote, instead of
        // producing a module that does not load.
        bool write_v5 = raw_fns < mod.functions.size();
        std::vector<uint8_t> v5_bytes;
        if (write_v5) {
            // The v5 module: an IR record carries ONLY its IR (a v5 reader
            // takes no code/rodata/relocs/bindings after an is_ir=1 record);
            // the v3 module (`mod`) keeps every raw body.
            EmModule mod_v5 = mod;
            if (opts.debug && mod.debug_info) {
                auto v5_dbg = std::make_shared<EmDebugInfo>();
                v5_dbg->smap = mod.debug_info->smap;
                // Keep per-fn tables only for raw fallback functions; IR
                // functions re-emit fresh pc->line tables using smap on load.
                for (const auto& dt : mod.debug_info->fns) {
                    for (const auto& r : mod_v5.functions) {
                        if (r.slot_index == dt.slot_index && r.ir_blob.empty()) {
                            v5_dbg->fns.push_back(dt);
                            break;
                        }
                    }
                }
                mod_v5.debug_info = std::move(v5_dbg);
            }
            for (auto& r : mod_v5.functions) {
                if (r.ir_blob.empty()) continue;
                r.code.clear(); r.rodata.clear(); r.relocs.clear(); r.native_bindings.clear();
                r.non_serializable_reason.clear();
            }
            for (auto& r : mod.functions) r.ir_blob.clear();
            std::string lerr;
            LoadedModule trial;
            EmLoadPolicy trial_policy = cli_em_policy(opts.effective_perms(), /*allow_raw=*/true, opts.debug);
            if (!write_em_bytes_v5(mod_v5, v5_bytes, &lerr)) {
                write_v5 = false;
            } else if (!load_em_bytes(v5_bytes.data(), v5_bytes.size(), trial, &lerr, nullptr,
                                      &natives, nullptr, &trial_policy)) {
                write_v5 = false;
            }
            if (!write_v5)
                std::fprintf(stderr, "ember: note: the IR (v5) module does not load here (%s); "
                             "writing raw native v3 instead\n", lerr.c_str());
        }
        if (write_v5) {
            std::ofstream out(opts.emit_em_path, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(v5_bytes.data()), std::streamsize(v5_bytes.size()));
            out.flush();
            if (!out) {
                std::fprintf(stderr, "ember: --emit-em write failed: could not write %s\n",
                             opts.emit_em_path.c_str());
                do_cleanup(); return {2};
            }
        } else if (!write_em_file(mod, opts.emit_em_path.c_str(), &werr)) {
            std::fprintf(stderr, "ember: --emit-em write failed: %s\n", werr.c_str());
            do_cleanup(); return {2};
        }
        const size_t shipped_raw = write_v5 ? raw_fns : mod.functions.size();
        if (shipped_raw > 0)
            std::fprintf(stderr,
                "ember: note: %zu of %zu function(s) are written as raw native code%s%s%s; raw code is "
                "for TRUSTED loaders only (loading it needs the raw opt-in; a guard trap in it kills "
                "the loading process, and its indirect calls are not provenance-checked)\n",
                shipped_raw, mod.functions.size(), write_v5 ? " (first: " : "",
                write_v5 ? first_raw.c_str() : "", write_v5 ? ")" : "");
        std::printf("ember: wrote %s (v%d, %zu fns [%zu IR, %zu raw], %zu globals block bytes, entry slot %u)\n",
                    opts.emit_em_path.c_str(), write_v5 ? 5 : 3, mod.functions.size(),
                    mod.functions.size() - shipped_raw, shipped_raw, mod.globals.size(), mod.entry_slot);
        do_cleanup(); return {0};
    }

    // ---- EMBER_CODE_DUMP=<dir>: write every function's emitted bytes and stop
    // (tests/release-identity tooling; never runs the program). The directory
    // comes from the invoking user's own environment, the same trust level as
    // the --emit-em path, and is written the same way (std::ofstream); only the
    // fixed names <slot>.bin and index.txt are created inside it. ----
    if (const char* dump_env = std::getenv("EMBER_CODE_DUMP"); dump_env && *dump_env) {
        const fs::path dump_dir = fs::path(dump_env).lexically_normal();
        std::error_code dec;
        fs::create_directories(dump_dir, dec);
        std::string idx;
        for (size_t i = 0; i < pr.program.funcs.size() && i < fns.size(); ++i) {
            const auto& fn = pr.program.funcs[i];
            const auto& cf = fns[i];
            std::ofstream out(dump_dir / (std::to_string(fn.slot) + ".bin"), std::ios::binary | std::ios::trunc);
            if (out && !cf.bytes.empty())
                out.write(reinterpret_cast<const char*>(cf.bytes.data()), (std::streamsize)cf.bytes.size());
            idx += std::to_string(fn.slot) + " " + fn.name + " " + std::to_string(cf.bytes.size()) + "\n";
        }
        std::ofstream out(dump_dir / "index.txt", std::ios::binary | std::ios::trunc);
        if (out) out.write(idx.data(), (std::streamsize)idx.size());
        do_cleanup(); return {0};
    }

    // ---- optional dump (reloc capture print, em_roundtrip style) ----
    if (opts.dump) {
        for (size_t i = 0; i < pr.program.funcs.size(); ++i) {
            const auto& fn = pr.program.funcs[i];
            const auto& cf = fns[i];
            std::printf("fn %-20s slot=%-3d bytes=%-6zu relocs=%zu\n",
                        fn.name.c_str(), fn.slot, cf.bytes.size(), cf.abs_fixups.size());
            if (fn.name == "main" || fn.name == "mk") {
                std::printf("  %s bytes:", fn.name.c_str());
                for (size_t b = 0; b < cf.bytes.size(); ++b) { if (b % 16 == 0) std::printf("\n  %04zx:", b); std::printf(" %02x", cf.bytes[b]); }
                std::printf("\n"); std::fflush(stdout);
            }
        }
    }
    // ---- locate the entry function ----
    auto sit = slots.find(opts.fn_name);
    if (sit == slots.end()) {
        std::fprintf(stderr, "ember: entry function '%s' not found\n", opts.fn_name.c_str());
        {   // say what to write: the nearest function name, or how to add the entry
            std::vector<std::string> names;
            for (const auto& kv : slots) names.push_back(kv.first);
            std::sort(names.begin(), names.end());
            const std::string nearest = ember::suggest_nearest(opts.fn_name, names);
            if (!nearest.empty())
                std::fprintf(stderr, "ember: did you mean '%s'? (or pass --fn NAME to run another function)\n", nearest.c_str());
            else
                std::fprintf(stderr, "ember: write `fn %s() -> i64 { ... }`, or pass --fn NAME to run another function\n",
                             opts.fn_name.c_str());
        }
        do_cleanup(); return {2};
    }
    // Resolve the decl BY SLOT (the function actually called): a bare-name
    // scan picked a namespaced `Ns::main` declared before the real `main`, and
    // found nothing for `--fn Ns::f`.
    const FuncDecl* entry_decl = find_func_by_slot(pr.program, sit->second);
    // K5 (F0/F42): the entry is called through ember_call_void, which leaves
    // the entry address + context_t* in the argument registers. A declared
    // parameter would bind them (a slice param = a bounds-checked view over
    // context_t / the host stack), so the signature must be exactly
    // fn() -> void|int|bool before ANY call (run, bench, --tick).
    {
        std::string why;
        if (!entry_decl || !host_signature_ok(*entry_decl, HostThunk::Void, &why)) {
            std::fprintf(stderr, "ember: entry function '%s' cannot be called by the host: %s\n",
                         opts.fn_name.c_str(), entry_decl ? why.c_str() : "no declaration");
            do_cleanup(); return {2};
        }
    }

    void* entry = table.get(sit->second);
    if (!entry) {
        std::fprintf(stderr, "ember: entry '%s' did not compile\n", opts.fn_name.c_str());
        do_cleanup(); return {2};
    }

    // ---- call the entry ----
    int exit_code = 0;
    int64_t entry_ret = 0;
    bool returns_void = !entry_decl->ret || entry_decl->ret->is_void();
    ectx.has_checkpoint = true;

    // ---- Family A: `ember bench` — microbenchmark the entry fn ----
    if (opts.bench_mode) {
        // F147: every warmup/timed iteration is its own outer call with a
        // fresh budget (refilled before t0, outside the timed window); the
        // budget used to be set once for warmup + all iterations, so a bench
        // whose single call was cheap trapped "budget exceeded" cumulatively.
        // Precise GC: attach the context (frame chain + typed global roots)
        // for the whole bench, as the run path does; detached on every exit.
        if (opts.gc_env) ectx.gc_frame_head = nullptr;
        ember::ext_gc::gc_attach_context(&ectx, gc_global_roots.empty() ? nullptr : &gc_global_roots);
        for (int w = 0; w < opts.bench_warmup; ++w) {
            // In-context threads share ectx's checkpoint. Hold call_mutex for
            // every outer call so thread_join can hand it to a worker safely.
            // Raw lock/unlock is intentional: a trap longjmp skips destructors.
            ectx.call_mutex.lock();
            prepare_outer_call(ectx);   // under the lock (a worker may share ectx)
            if (EMBER_SETJMP(ectx.checkpoint)) {
                std::fprintf(stderr, "ember: bench warmup trap: %s%s\n",
                             cli_loc_detail(ember::effective_trap_detail(ectx), ember::effective_trap(ectx),
                                            ember::effective_trap_loc(ectx)).c_str(),
                             cli_trap_hint(ember::effective_trap(ectx)));
                cli_print_callers(ember::effective_trap_loc(ectx));
                ectx.reset_for_call();        // drop the abandoned frames' state first
                cli_join_script_workers();    // RC54: still under call_mutex
                ectx.call_mutex.unlock();
                ectx.has_checkpoint = false;
                ember::ext_gc::gc_detach_context(&ectx);
                do_cleanup();
                return {70, RunStatus::Trapped};
            }
            const int64_t r = ember::ember_call_void(entry, &ectx);
            if (!returns_void) entry_ret = r;
            cli_join_script_workers();   // RC54: this iteration's workers end here
            const bool warm_pending = ectx.pending_trap != ember::TrapReason::None;
            if (warm_pending) {
                // A pending trap (OutOfMemory) from a program that never reached
                // a budget check again: still a trap.
                std::fprintf(stderr, "ember: bench warmup trap: %s%s\n",
                             ectx.pending_detail.c_str(), cli_trap_hint(ectx.pending_trap));
                ectx.reset_for_call();
                ectx.call_mutex.unlock();
                ectx.has_checkpoint = false;
                ember::ext_gc::gc_detach_context(&ectx);
                do_cleanup();
                return {70, RunStatus::Trapped};
            }
            ectx.call_mutex.unlock();
        }
        std::vector<double> ns; ns.reserve(size_t(opts.bench_iters));
        bool bench_trapped = false;
        for (int it = 0; it < opts.bench_iters; ++it) {
            ectx.call_mutex.lock();
            prepare_outer_call(ectx);
            if (EMBER_SETJMP(ectx.checkpoint)) {
                std::fprintf(stderr, "ember: bench iter %d trap: %s%s\n", it,
                             cli_loc_detail(ember::effective_trap_detail(ectx), ember::effective_trap(ectx),
                                            ember::effective_trap_loc(ectx)).c_str(),
                             cli_trap_hint(ember::effective_trap(ectx)));
                cli_print_callers(ember::effective_trap_loc(ectx));
                ectx.reset_for_call();
                cli_join_script_workers();   // RC54
                ectx.call_mutex.unlock();
                bench_trapped = true; break;
            }
            auto t0 = std::chrono::steady_clock::now();
            const int64_t r = ember::ember_call_void(entry, &ectx);
            auto t1 = std::chrono::steady_clock::now();
            if (!returns_void) entry_ret = r;
            cli_join_script_workers();   // RC54 (outside the timed window)
            if (ectx.pending_trap != ember::TrapReason::None) {
                std::fprintf(stderr, "ember: bench iter %d trap: %s%s\n", it,
                             ectx.pending_detail.c_str(), cli_trap_hint(ectx.pending_trap));
                ectx.reset_for_call();
                ectx.call_mutex.unlock();
                bench_trapped = true; break;
            }
            ectx.call_mutex.unlock();
            ns.push_back(double(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
        }
        ember::ext_gc::gc_detach_context(&ectx);
        if (bench_trapped) {
            ectx.has_checkpoint = false; ectx.reset_for_call();
            do_cleanup(); return {70, RunStatus::Trapped};
        }
        std::sort(ns.begin(), ns.end());
        double mn = ns.front(), mx = ns.back();
        double mean = 0; for (double v : ns) mean += v; mean /= double(ns.size());
        double sd = 0; for (double v : ns) sd += (v - mean) * (v - mean); sd = ns.size() > 1 ? std::sqrt(sd / double(ns.size() - 1)) : 0.0;
        double median = ns[ns.size() / 2];
        double p99 = ns[size_t(double(ns.size() - 1) * 0.99)];
#if defined(__GNUC__)
        const char* cc = "gcc"; const char* ccver = __VERSION__;
#elif defined(_MSC_VER)
        const char* cc = "msvc"; const char* ccver = "?";
#else
        const char* cc = "unknown"; const char* ccver = "?";
#endif
        std::printf("# ember bench %s [--fn %s] --iters %d --warmup %d\n", file.c_str(), opts.fn_name.c_str(), opts.bench_iters, opts.bench_warmup);
        std::printf("#   compiler: %s %s\n", cc, ccver);
        std::printf("#   platform: %s (ptr=%zu-bit)\n",
#if defined(__x86_64__) || defined(_M_X64)
                    "x86-64", sizeof(void*)*8
#elif defined(__aarch64__) || defined(_M_ARM64)
                    "aarch64", sizeof(void*)*8
#else
                    "unknown", sizeof(void*)*8
#endif
        );
        std::printf("#   date:     %s %s\n", __DATE__, __TIME__);
        std::printf("#   iters=%d  warmup=%d  entry_returns=%s\n", opts.bench_iters, opts.bench_warmup, returns_void ? "void" : "i64");
        std::printf("result        %lld\n", (long long)entry_ret);
        std::printf("min_ns        %.1f\n", mn);
        std::printf("median_ns     %.1f\n", median);
        std::printf("mean_ns       %.1f\n", mean);
        std::printf("p99_ns        %.1f\n", p99);
        std::printf("max_ns        %.1f\n", mx);
        std::printf("stddev_ns     %.1f\n", sd);
        std::printf("cv_pct        %.2f\n", mean > 0 ? (sd / mean) * 100.0 : 0.0);
        ectx.has_checkpoint = false;
        do_cleanup();
        return {0};
    }

    // The host's outer call participates in the same mutex protocol as
    // spawned workers. This prevents a worker from replacing ectx.checkpoint
    // while the main thread is executing and potentially trapping.
    // Precise GC: attach the context (frame-chain + global-root trace callback)
    // before the call so any collect (auto or explicit) sees the active frame
    // chain + typed global roots. Detached on every normal/trap exit below.
    if (opts.gc_env) ectx.gc_frame_head = nullptr;
    // K5: every @on_tick callback is validated BEFORE the entry runs, so a
    // mismatched tick signature is a compile-style rejection (exit 2), never
    // a call through ember_call_void with host registers as parameters.
    std::vector<ember::AnnotatedFn> ticks;
    if (opts.tick_mode) {
        ticks = ember::get_annotated_functions(pr.program, "@on_tick");
        for (const auto& af : ticks) {
            std::string why;
            if (!host_signature_ok(af, HostThunk::Void, &why)) {
                std::fprintf(stderr, "ember: @on_tick function '%s' cannot be called by the host: %s\n",
                             af.name.c_str(), why.c_str());
                do_cleanup(); return {2};
            }
        }
    }
    RunStatus run_status = RunStatus::Ran;
    cli_install_debug_crash_handler(opts.debug);
    ember::ext_gc::gc_attach_context(&ectx, gc_global_roots.empty() ? nullptr : &gc_global_roots);
    ectx.call_mutex.lock();
    prepare_outer_call(ectx);
    if (EMBER_SETJMP(ectx.checkpoint)) {
        // Capture the diagnostic BEFORE reset_for_call(), which clears
        // last_trap/last_error (every trap used to print " (none)").
        // effective_trap: an OutOfMemory raised by an extension store arrives
        // as a pending trap, the JIT then trapped BudgetExceeded.
        const std::string trap_detail = ember::effective_trap_detail(ectx);
        const ember::TrapReason trap_reason = ember::effective_trap(ectx);
        const ember::TrapLocation trap_loc = ember::effective_trap_loc(ectx);   // GA-DIAG-04 (empty in release)
        ectx.reset_for_call();        // the abandoned frames' GC chain must not be published
        cli_join_script_workers();    // RC54: still under call_mutex, before any teardown
        ectx.call_mutex.unlock();
        ember::ext_gc::gc_detach_context(&ectx);
        cli_restore_debug_crash_handler();
        cli_print_trap(trap_detail, trap_reason, trap_loc);
        exit_code = 70;
        run_status = RunStatus::Trapped;
    } else {
        entry_ret = ember::ember_call_void(entry, &ectx);
        // RC54: unjoined workers run here (they need call_mutex, which the
        // join hands over) and are finished before anything is torn down.
        cli_join_script_workers();
        // A pending trap (OutOfMemory) that no budget check turned into a trap
        // (a program that never reaches one) still ends the run as a trap.
        const bool pending_after_run = ectx.pending_trap != ember::TrapReason::None;
        const ember::TrapReason pending_reason = ectx.pending_trap;
        const std::string pending_detail = ectx.pending_detail;
        if (pending_after_run) ectx.reset_for_call();
        ectx.call_mutex.unlock();
        ember::ext_gc::gc_detach_context(&ectx);
        cli_restore_debug_crash_handler();
        if (pending_after_run) {
            cli_print_trap(pending_detail, pending_reason, ember::TrapLocation{});
            exit_code = 70;
            run_status = RunStatus::Trapped;
        } else if (returns_void) entry_ret = 0;
        else {
            exit_code = int(uint64_t(entry_ret) & 0x7fffffff);
            entry_ret = normalize_entry_ret(entry_ret, *entry_decl->ret);
        }
    }
    ectx.has_checkpoint = false;

    // ---- v0.6 --tick mode: run @on_tick fns on a thread until a keybind ----
    if (opts.tick_mode && run_status == RunStatus::Ran) {
        bool entry_says_stay = !returns_void ? (entry_ret > 0) : true;
        auto dyn_routines = ember::ext_lifecycle::host_routines();
        if (!entry_says_stay) {
            std::printf("ember: @entry returned <= 0, module unloaded (no tick)\n");
        } else if (ticks.empty() && dyn_routines.empty()) {
            std::printf("ember: --tick mode but no @on_tick functions and no dynamically-registered routines; nothing to tick\n");
        } else {
            std::printf("ember: --tick mode — %zu @on_tick fn(s) + %zu dynamic routine(s), %dms interval. Press 'q' to unload + exit.\n",
                        ticks.size(), dyn_routines.size(), opts.tick_interval_ms);
            std::atomic<bool> stop{false};
            std::atomic<uint64_t> tick_count{0};
            std::atomic<bool> tick_trapped{false};
            // RC54: the tick loop runs on a big stack (a std::thread has
            // 512 KiB on macOS, a handful of worst-case script frames).
            std::thread tick_thread([&]() { cli_run_on_big_stack([&]() {
                context_t tick_ctx; tick_ctx.max_call_depth = cli_stack_depth_limit(); tick_ctx.budget_remaining = g_cli_call_budget;
                // GA-SAFE-03: the tick thread's stores charge tick_ctx's quota
                // (--tick never resets stores: a session that allocates every
                // tick ends in OutOfMemory, raise it with --mem-limit).
                cli_apply_mem_limit(tick_ctx, opts.mem_limit_set, opts.mem_limit);
                ember::StoreContextScope tick_store_scope(&tick_ctx);
                // Tick callbacks are outer calls too. Point thread_spawn at
                // this context and use its call_mutex/checkpoint as one unit.
                ember::ext_thread::thread_init(&tick_ctx, table.base(), int64_t(slots.size()));
                // Precise GC: the GcHeap is thread-local, so this thread gets
                // its own heap + attaches ITS context (frame chain + typed
                // global roots). An unattached thread falls back to pinning
                // every env (a leak) and its gc_collect is not budget-metered.
                ember::ext_gc::gc_init();
                tick_ctx.gc_frame_head = nullptr;
                ember::ext_gc::gc_attach_context(&tick_ctx,
                    gc_global_roots.empty() ? nullptr : &gc_global_roots);
                // F151: the dynamic-routine snapshot is an object that exists
                // BEFORE the setjmp below and is only assigned after it, so a
                // trap longjmp never skips a live temporary's destructor (the
                // old range-for over host_routines() kept a by-value vector
                // temporary alive across the JIT call).
                std::vector<ember::ext_lifecycle::Routine> routines;
                while (!stop.load(std::memory_order_relaxed)) {
                    if (opts.tick_max > 0 && tick_count.load(std::memory_order_relaxed) >= (uint64_t)opts.tick_max) { stop.store(true); break; }
                    tick_ctx.call_mutex.lock();
                    tick_ctx.reset_for_call();   // under the lock (workers share tick_ctx)
                    tick_ctx.has_checkpoint = true;
                    if (EMBER_SETJMP(tick_ctx.checkpoint)) {
                        tick_ctx.call_mutex.unlock();
                        tick_ctx.has_checkpoint = false;
                        if (tick_ctx.last_trap_loc.known) {
                            std::fprintf(stderr, "\nember: tick %llu RUNTIME TRAP: %s%s\n",
                                         (unsigned long long)tick_count.load(),
                                         ember::format_trap_message(ember::effective_trap_detail(tick_ctx),
                                                                    ember::effective_trap(tick_ctx),
                                                                    ember::effective_trap_loc(tick_ctx)).c_str(),
                                         cli_trap_hint(ember::effective_trap(tick_ctx)));
                            cli_print_callers(ember::effective_trap_loc(tick_ctx));
                        } else
                        std::fprintf(stderr, "\nember: tick %llu RUNTIME TRAP: %s%s\n",
                                     (unsigned long long)tick_count.load(),
                                     ember::trap_detail_with_reason(ember::effective_trap_detail(tick_ctx),
                                                                    ember::effective_trap(tick_ctx)).c_str(),
                                     cli_trap_hint(ember::effective_trap(tick_ctx)));
                        tick_trapped.store(true); stop.store(true); break;
                    }
                    for (auto& af : ticks) {
                        void* f = table.get(af.slot);
                        if (f) {
                            // F147: each callback is an outer call with a
                            // fresh budget (it used to be set once per run).
                            tick_ctx.budget_remaining = g_cli_call_budget;
                            ember::ember_call_void(f, &tick_ctx);
                        }
                    }
                    routines = ember::ext_lifecycle::host_routines();
                    bool bad_routine = false;
                    for (size_t ri = 0; ri < routines.size(); ++ri) {
                        // K5: validated out of line (checked_routine_slot) so
                        // nothing non-trivial lives across the JIT call below.
                        const int rslot = checked_routine_slot(
                            pr.program, routines[ri].slot,
                            (unsigned long long)tick_count.load());
                        if (rslot < 0) { bad_routine = true; break; }
                        void* f = table.get(rslot);
                        if (!f) continue;
                        tick_ctx.budget_remaining = g_cli_call_budget;
                        ember::ember_call_i64(f, &tick_ctx, routines[ri].data);
                    }
                    tick_ctx.has_checkpoint = false;
                    const bool tick_pending = tick_ctx.pending_trap != ember::TrapReason::None;
                    if (tick_pending) {
                        std::fprintf(stderr, "\nember: tick %llu RUNTIME TRAP: %s%s\n",
                                     (unsigned long long)tick_count.load(),
                                     ember::trap_detail_with_reason(tick_ctx.pending_detail, tick_ctx.pending_trap).c_str(),
                                     cli_trap_hint(tick_ctx.pending_trap));
                    }
                    tick_ctx.call_mutex.unlock();
                    if (tick_pending) { tick_trapped.store(true); stop.store(true); break; }
                    if (bad_routine) { tick_trapped.store(true); stop.store(true); break; }
                    tick_count.fetch_add(1, std::memory_order_relaxed);
                    std::this_thread::sleep_for(std::chrono::milliseconds(opts.tick_interval_ms));
                }
                // Every exit (tick-count, 'q', trap, bad routine) breaks out
                // of the loop to here. RC54: workers spawned by tick
                // callbacks share tick_ctx (a local of this body) and the
                // run's code; join them before either goes away.
                tick_ctx.call_mutex.lock();
                tick_ctx.reset_for_call();
                cli_join_script_workers();
                tick_ctx.call_mutex.unlock();
                ember::ext_gc::gc_detach_context(&tick_ctx);
            }); });
            while (!stop.load(std::memory_order_relaxed)) {
                std::printf("\r ember tick: %llu ticks   [q to quit]   ",
                            (unsigned long long)tick_count.load());
                std::fflush(stdout);
                if (_kbhit()) { int c = _getch(); if (c == 'q' || c == 'Q') stop.store(true); }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            tick_thread.join();
            std::printf("\nember: stopped after %llu ticks%s\n",
                        (unsigned long long)tick_count.load(),
                        tick_trapped.load() ? " (a tick trapped — runtime error, see above)" : "");
            if (tick_trapped.load()) { exit_code = 70; run_status = RunStatus::Trapped; }
        }
    }

    do_cleanup();
    return {exit_code, run_status, entry_ret};
}

// ---- Family A: `ember test [dir]` — native test runner ----
// Runs every .ember file in <dir> (default tests/lang/), classifies each by
// expected outcome, compiles+runs (or sema-checks) each, compares actual vs
// expected, and prints a TAP-ish summary. Exits non-zero if any test failed.
//
// Classification (mirrors tests/run_lang_tests.sh):
//   1. `// expect: N` comment anywhere in the file  -> RUN, expect exit N
//   2. filename starts with `runtime_trap_`         -> RUN, expect exit 70
//   3. filename starts with `invalid_` or `sema_invalid_` -> SEMA-ONLY,
//      expect exit 2 (compile fail: parse or sema error)
//   4. filename starts with `parse_only_` -> PARSE-ONLY, expect exit 0
//   5. a file with `// expect-error:` / `// expect-error-count:` (any name not
//      matched above) -> SEMA-ONLY, expect a compile failure
//   6. everything else (sema_valid_*, valid_*, runtime_*, import_*, etc.)
//      -> SEMA-ONLY (full compile front end, GA-TOOL-12), expect exit 0 (sema OK; no execution)
//
// `// expect: N` takes priority over filename conventions — a sema_valid_*
// file with `// expect: 6` is RUN (expected 6), not sema-only.
//
// Only top-level .ember files are enumerated (non-recursive) — subdirs like
// lib/, lib2/, lib3/, sub/ are import targets, not test files.
//
// Oracle (F160): a Run test passes only if the child reports HOW it ended —
// a `// expect: N` test must have RUN to completion (a compile failure exits
// 2 and a trap exits 70, so the bare exit code used to let a test that stopped
// compiling satisfy `expect: 2`, and a `return 70;` satisfy runtime_trap_*),
// and a runtime_trap_* test must have TRAPPED. There is no compile-failure
// carve-out in the Run oracle (TC54), and no file name grants one: the one
// fixture that relied on it (valid_switch_fallthrough_sema_error, whose
// `// expect: 2` meant "sema exits 2") is now
// sema_invalid_switch_fallthrough_into_case.ember, classified SemaFail by its
// prefix with the diagnostic pinned, so the temporary `*_sema_error*` name
// rule is gone (FX39): such a file is classified like any other.
//
// Value compare: the child also reports the entry's FULL return value
// (normalized to its declared type). By default a test that ran still passes
// on the exit code (N mod 256 on POSIX, the full code on Windows) — the
// suite's documented `expect: N` convention — but a pass that holds only
// modulo 256 prints a `# note:` line, since `return 4864;` also satisfies
// `expect: 0`. Such a fixture FAILS on Windows (a return of 1006 with
// `expect: 238` exits 1006 there), so `expect: N` must be the full value.
// `ember test --strict-expect` makes the full value decisive (fails those).
//
// Negative fixtures may pin WHICH diagnostic fired, mirroring
// tests/run_lang_tests.sh (F161), for sema/parse-failure classifications:
//   // expect-error: <substring>   (repeatable; each must appear verbatim)
//   // expect-error-count: N       (the number of reported diagnostics)
// (`expect-error:` does not contain the token `expect:`, so it never makes a
// file a Run test.)
//
// A trapping Run test may pin WHICH trap ended it (TC21/F105), so a budget or
// depth trap cannot satisfy a bounds-check test:
//   // expect-trap: <substring>    (repeatable; each must appear in the run's
//                                  stderr, e.g. `bounds check`, the reason
//                                  printed in "ember: RUNTIME TRAP: ... (<reason>)")
// A file may ask for run options the runner otherwise never grants
// (TC41/TC85), one or more per line:
//   // flags: --gc-env             lambda envs on the tracing GC heap
//   // flags: --strict-globals     a non-foldable global initializer is an error
//   // flags: --debug              checked signed arithmetic (widens nothing; no --trust-test-flags needed)
//   // flags: --budget=N           per-call instruction budget (K/M/G); a file may LOWER the
//   // flags: --max-depth=N        run's limit, never raise it (not even with --trust-test-flags)
//   // flags: --ffi                grant PERM_FFI (read_line/file/path/dir/
//                                  process natives and call_raw /
//                                  make_executable). `--allow-io` is a
//                                  deprecated alias; `--allow-native-code`
//                                  grants PERM_NATIVE_CODE only.
// An unknown flag fails the test (it is never silently ignored).
// A flag that WIDENS permissions (--ffi / --allow-io / --allow-native-code) is honoured only when
// the operator opts in on the command line: `ember test --trust-test-flags`
// (RV16). File content never raises its own privileges: without the opt-in
// such a file is reported `not ok` (naming the flag) and is NOT run, so a
// directory of untrusted .ember files cannot reach call_raw through its own
// header. --gc-env changes only where lambda envs live (no new capability),
// so it stays automatic.
struct TestClassifier {
    enum class Kind { Run, ParseFail, SemaFail, SemaOk, ParseOk };
    Kind kind = Kind::ParseOk;
    int expected_exit = 0;   // for Run: the expected exit code
    int64_t expected_value = 0;            // for Run: the full `expect: N`
    bool expect_trap = false;              // runtime_trap_* (no expect:)
    std::vector<std::string> expect_errors;   // `// expect-error:` substrings
    int expect_error_count = -1;              // `// expect-error-count:` (-1 = none)
    std::vector<std::string> expect_traps;    // `// expect-trap:` substrings (Run)
    bool flag_gc_env = false;                 // `// flags: --gc-env`
    bool flag_strict_globals = false;         // `// flags: --strict-globals`
    bool flag_debug = false;                  // `// flags: --debug` (widens nothing: honoured without --trust-test-flags)
    bool release_only = false;                // `// release-only`: skipped by `ember test --debug` (tests release wrap)
    bool flag_ffi = false;                    // `// flags: --ffi`
    bool flag_allow_io = false;               // `// flags: --allow-io`
    bool flag_allow_native_code = false;      // `// flags: --allow-native-code`
    std::string flag_mem_limit;               // `// flags: --mem-limit=N` (raw SIZE text)
    std::string flag_budget, flag_max_depth;  // `// flags: --budget=N` / `--max-depth=N` (lower only)
    std::string flags_error;                  // an unknown `// flags:` token
    bool checks_diagnostics() const {
        if (kind == Kind::Run) return !expect_traps.empty();
        return (kind == Kind::SemaFail || kind == Kind::ParseFail) &&
               (!expect_errors.empty() || expect_error_count >= 0);
    }
};

// `// <key>` annotation at comment column `k` of `trimmed`: the rest of the
// line after the key, blank-trimmed (empty when absent or blank).
static bool test_annotation(const std::string& trimmed, size_t k, const char* key,
                            std::string& value) {
    const size_t n = std::strlen(key);
    if (k == std::string::npos || trimmed.compare(k, n, key) != 0) return false;
    std::string v = trimmed.substr(k + n);
    size_t b = v.find_first_not_of(" \t");
    v = b == std::string::npos ? std::string() : v.substr(b);
    size_t e = v.find_last_not_of(" \t\r\n");
    value = e == std::string::npos ? std::string() : v.substr(0, e + 1);
    return true;
}

static TestClassifier classify_test(const fs::path& filepath) {
    std::string name = filepath.filename().string();

    // Scan the whole file: the first `// expect: N` comment (anywhere) wins;
    // every `// expect-error:` / the first `// expect-error-count:` is kept.
    std::ifstream f(filepath);
    std::string line;
    bool have_expect = false;
    int64_t expect_n = 0;
    std::vector<std::string> expect_errors;
    int expect_error_count = -1;
    std::vector<std::string> expect_traps;
    bool flag_gc_env = false, flag_ffi = false, flag_allow_io = false, flag_allow_native_code = false, flag_strict_globals = false, flag_debug = false, release_only = false;
    std::string flag_mem_limit, flag_budget, flag_max_depth;
    std::string flags_error;
    while (std::getline(f, line)) {
        // Strip leading whitespace for matching.
        size_t first_non_ws = line.find_first_not_of(" \t");
        if (first_non_ws == std::string::npos) continue;
        std::string trimmed = line.substr(first_non_ws);
        if (trimmed.size() < 2 || trimmed[0] != '/' || trimmed[1] != '/') continue;
        // It's a comment line. `// expect-error...` annotations first
        // (same grammar as run_lang_tests.sh: `//`, optional blanks, the key).
        {
            size_t k = trimmed.find_first_not_of(" \t", 2);
            static const char kErr[] = "expect-error:";
            static const char kCnt[] = "expect-error-count:";
            if (k != std::string::npos && trimmed.compare(k, sizeof(kErr) - 1, kErr) == 0) {
                std::string sub = trimmed.substr(k + sizeof(kErr) - 1);
                size_t b = sub.find_first_not_of(" \t");
                sub = b == std::string::npos ? std::string() : sub.substr(b);
                size_t e = sub.find_last_not_of(" \t\r\n");
                sub = e == std::string::npos ? std::string() : sub.substr(0, e + 1);
                if (!sub.empty()) expect_errors.push_back(sub);
                continue;
            }
            if (k != std::string::npos && trimmed.compare(k, sizeof(kCnt) - 1, kCnt) == 0) {
                size_t d = trimmed.find_first_of("0123456789", k + sizeof(kCnt) - 1);
                if (d != std::string::npos && expect_error_count < 0) {
                    try { expect_error_count = std::stoi(trimmed.substr(d)); } catch (...) {}
                }
                continue;
            }
            std::string v;
            if (test_annotation(trimmed, k, "release-only", v) && v.empty()) {
                release_only = true;
                continue;
            }
            if (test_annotation(trimmed, k, "expect-trap:", v)) {
                if (!v.empty()) expect_traps.push_back(v);
                continue;
            }
            if (test_annotation(trimmed, k, "flags:", v)) {
                std::istringstream fs_(v);
                std::string tok;
                while (fs_ >> tok) {
                    if (tok == "--gc-env") flag_gc_env = true;
                    else if (tok == "--strict-globals") flag_strict_globals = true;
                    else if (tok == "--debug") flag_debug = true;
                    else if (tok == "--ffi") flag_ffi = true;
                    else if (tok == "--allow-io") flag_allow_io = true;
                    else if (tok == "--allow-native-code") flag_allow_native_code = true;
                    else if (tok.rfind("--mem-limit=", 0) == 0) {
                        if (tok.size() == 12) { if (flags_error.empty()) flags_error = tok; }
                        else flag_mem_limit = tok.substr(12);
                    }
                    else if (tok.rfind("--budget=", 0) == 0) {
                        if (tok.size() == 9) { if (flags_error.empty()) flags_error = tok; }
                        else flag_budget = tok.substr(9);
                    }
                    else if (tok.rfind("--max-depth=", 0) == 0) {
                        if (tok.size() == 12) { if (flags_error.empty()) flags_error = tok; }
                        else flag_max_depth = tok.substr(12);
                    }
                    else if (flags_error.empty()) flags_error = tok;
                }
                continue;
            }
        }
        if (have_expect) continue;
        // `expect:` — parse the integer after it.
        size_t pos = trimmed.find("expect:");
        if (pos == std::string::npos) continue;
        size_t num_start = trimmed.find_first_of("0123456789-", pos + 7);
        if (num_start == std::string::npos) continue;
        size_t num_end = num_start;
        if (trimmed[num_start] == '-') num_end++;
        while (num_end < trimmed.size() && (trimmed[num_end] >= '0' && trimmed[num_end] <= '9')) num_end++;
        try {
            expect_n = std::stoll(trimmed.substr(num_start, num_end - num_start));
            have_expect = true;
        } catch (...) { /* malformed — keep scanning */ }
    }

    if (have_expect) {
        const int64_t n = expect_n;
        TestClassifier tc; tc.kind = TestClassifier::Kind::Run;
        tc.expected_value = n;
        // ember_cli returns the i64 entry value AS the process exit code.
        // POSIX truncates exit codes to 8 bits (0-255), so a script whose
        // `// expect: N` is > 255 (e.g. import_diamond's 2003) exits N & 0xFF
        // (211) on macOS/Linux. Windows process exit codes are 32-bit, so
        // ember_cli run returns the FULL value (2003) there. The exit-code
        // fallback compare mirrors that; the primary compare uses the
        // child-reported full value (expected_value).
#ifdef _WIN32
        tc.expected_exit = int(n);
#else
        tc.expected_exit = int(n & 0xFF);
#endif
        tc.expect_traps = std::move(expect_traps);
        tc.flag_gc_env = flag_gc_env; tc.flag_ffi = flag_ffi;
        tc.flag_allow_io = flag_allow_io; tc.flag_allow_native_code = flag_allow_native_code;
        tc.flag_strict_globals = flag_strict_globals; tc.flag_debug = flag_debug;
        tc.release_only = release_only;
        tc.flag_mem_limit = flag_mem_limit; tc.flag_budget = flag_budget; tc.flag_max_depth = flag_max_depth;
        tc.flags_error = std::move(flags_error);
        return tc;
    }

    // No `// expect:` found — classify by filename (mirrors run_lang_tests.sh).
    TestClassifier tc;
    tc.flag_gc_env = flag_gc_env; tc.flag_ffi = flag_ffi;
    tc.flag_allow_io = flag_allow_io; tc.flag_allow_native_code = flag_allow_native_code;
    tc.flag_strict_globals = flag_strict_globals; tc.flag_debug = flag_debug;
    tc.release_only = release_only;
    tc.flag_mem_limit = flag_mem_limit; tc.flag_budget = flag_budget; tc.flag_max_depth = flag_max_depth;
    tc.flags_error = std::move(flags_error);
    if (name.rfind("runtime_trap_", 0) == 0) {
        tc.kind = TestClassifier::Kind::Run; tc.expected_exit = 70;
        tc.expect_trap = true;
        tc.expect_traps = std::move(expect_traps);
        return tc;
    }
    if (name.rfind("invalid_realtime_", 0) == 0) {
        tc.kind = TestClassifier::Kind::SemaFail; tc.expected_exit = 2;
    } else if (name.rfind("invalid_", 0) == 0) {
        tc.kind = TestClassifier::Kind::ParseFail; tc.expected_exit = 2;
    } else if (name.rfind("sema_invalid_", 0) == 0) {
        tc.kind = TestClassifier::Kind::SemaFail; tc.expected_exit = 2;
    } else if (name.rfind("sema_valid_", 0) == 0 || name == "valid_realtime.ember") {
        // sema_valid_* and the realtime contract positive probe must sema OK.
        tc.kind = TestClassifier::Kind::SemaOk; tc.expected_exit = 0;
    } else if (name.rfind("parse_only_", 0) == 0) {
        // Explicit opt-out: fixtures that call host natives no ember host
        // registers only have to parse (mirrors tests/run_lang_tests.sh).
        tc.kind = TestClassifier::Kind::ParseOk; tc.expected_exit = 0;
    } else if (!expect_errors.empty() || expect_error_count >= 0) {
        // `// expect-error:` / `// expect-error-count:` mark a negative test
        // whatever the file is called (full front end, expect a compile failure).
        tc.kind = TestClassifier::Kind::SemaFail; tc.expected_exit = 2;
    } else {
        // Everything else (valid_*, runtime_*, import_*, lifecycle_*, user
        // files, etc.): full front-end compile (parse + imports + sema), no
        // execution. This used to be parse-only, which reported a file with
        // an undefined name as "ok" (GA-TOOL-12 false green).
        tc.kind = TestClassifier::Kind::SemaOk; tc.expected_exit = 0;
    }
    if (tc.kind == TestClassifier::Kind::SemaFail || tc.kind == TestClassifier::Kind::ParseFail) {
        tc.expect_errors = std::move(expect_errors);
        tc.expect_error_count = expect_error_count;
    }
    return tc;
}

// The number of diagnostics a failed compile reported on stderr: the N of
// "sema errors (N):", else one per "ember: ... error" line (lex / parse /
// import errors stop at the first).
static int count_reported_diagnostics(const std::string& out) {
    static const char kSema[] = "ember: sema errors (";
    size_t p = out.find(kSema);
    if (p != std::string::npos) {
        try { return std::stoi(out.substr(p + sizeof(kSema) - 1)); } catch (...) { return -1; }
    }
    int n = 0;
    std::istringstream is(out);
    std::string l;
    while (std::getline(is, l))
        if (l.rfind("ember: ", 0) == 0 && l.find(" error") != std::string::npos) ++n;
    return n;
}

// F161: check a failed compile's diagnostics against the file's
// `// expect-error:` / `// expect-error-count:` annotations.
static bool expected_diagnostics_ok(const TestClassifier& tc, const std::string& out,
                                    std::string* why) {
    // TC21: `// expect-trap:` is matched only against the host's trap report
    // line(s) ("ember: RUNTIME TRAP: <detail> (<reason>)", with a location
    // prefix under --debug, GA-DIAG-04) and its "ember:   called from ..."
    // continuation lines, never against anything else on stderr, so script
    // output cannot satisfy it.
    if (!tc.expect_traps.empty()) {
        std::string trap_lines;
        std::istringstream is(out);
        std::string l;
        while (std::getline(is, l))
            if (l.find("RUNTIME TRAP:") != std::string::npos ||
                l.rfind("ember:   called from ", 0) == 0) trap_lines += l + "\n";
        for (const auto& sub : tc.expect_traps) {
            if (trap_lines.find(sub) == std::string::npos) {
                if (why) *why = trap_lines.empty() ? ", no trap was reported (expect-trap: " + sub + ")"
                                                   : ", the trap reported is not '" + sub + "'";
                return false;
            }
        }
    }
    for (const auto& sub : tc.expect_errors) {
        if (out.find(sub) == std::string::npos) {
            if (why) *why = ", missing expected diagnostic: " + sub;
            return false;
        }
    }
    if (tc.expect_error_count >= 0) {
        const int n = count_reported_diagnostics(out);
        if (n != tc.expect_error_count) {
            if (why) *why = ", expected exactly " + std::to_string(tc.expect_error_count) +
                            " diagnostic(s), got " + std::to_string(n);
            return false;
        }
    }
    return true;
}

// Run one file with stderr captured (and echoed back afterwards, so the
// output is unchanged), for tests whose diagnostics are checked. Captures into
// a named file under the temp directory — never a pipe, which could fill and
// block, and never tmpfile(), which on Windows CRTs writes to the drive root
// and commonly fails. Returns false in `captured_ok` when stderr could not be
// redirected (the caller then cannot judge the diagnostics).
#if defined(_WIN32)
#  define EMBER_CLI_DUP   _dup
#  define EMBER_CLI_DUP2  _dup2
#  define EMBER_CLI_CLOSE _close
#  define EMBER_CLI_FILENO _fileno
#else
#  define EMBER_CLI_DUP   dup
#  define EMBER_CLI_DUP2  dup2
#  define EMBER_CLI_CLOSE close
#  define EMBER_CLI_FILENO fileno
#endif
static RunResult run_capturing_stderr(const std::string& path, const RunOptions& opts,
                                      std::string& captured, bool& captured_ok) {
    static std::atomic<uint64_t> seq{0};
    captured.clear();
    captured_ok = false;
    std::error_code ec;
    fs::path cap = fs::temp_directory_path(ec);
    if (ec) cap = fs::path(".");
    cap /= "ember_test_stderr_" +
           std::to_string(uint64_t(std::chrono::steady_clock::now().time_since_epoch().count())) +
           "_" + std::to_string(seq.fetch_add(1)) + ".txt";
    std::fflush(stderr);
#if defined(_WIN32)
    FILE* tmp = std::fopen(cap.string().c_str(), "w+b");
#else
    // Owner-only and exclusive: the name sits in a shared temp directory, so
    // never follow a pre-planted file or symlink and never create it 0666.
    FILE* tmp = nullptr;
    {
        int fd = ::open(cap.string().c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd >= 0) {
            tmp = ::fdopen(fd, "w+b");
            if (!tmp) ::close(fd);
        }
    }
#endif
    int saved = -1;
    if (tmp) {
        saved = EMBER_CLI_DUP(EMBER_CLI_FILENO(stderr));
        if (saved >= 0 && EMBER_CLI_DUP2(EMBER_CLI_FILENO(tmp), EMBER_CLI_FILENO(stderr)) < 0) {
            EMBER_CLI_CLOSE(saved); saved = -1;
        }
    }
    RunResult r = run_ember_file(path, opts);
    std::fflush(stderr);
    if (saved >= 0) {
        EMBER_CLI_DUP2(saved, EMBER_CLI_FILENO(stderr));
        EMBER_CLI_CLOSE(saved);
        std::rewind(tmp);
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), tmp)) > 0) captured.append(buf, n);
        std::fwrite(captured.data(), 1, captured.size(), stderr);
        std::fflush(stderr);
        captured_ok = true;
    }
    if (tmp) std::fclose(tmp);
    fs::remove(cap, ec);
    return r;
}

// What a test child reports to the parent (POSIX fork path): how the run
// ended, the full entry value, and the leak / diagnostics verdicts.
struct TestChildRecord {
    uint8_t status = 0;      // RunStatus
    uint8_t leak = 0;        // LeakSanitizer reported leaks (F165)
    uint8_t diag_ok = 1;     // expect-error annotations satisfied (F161)
    uint8_t pad[5] = {0, 0, 0, 0, 0};
    int64_t entry_ret = 0;   // RunResult::entry_ret
};

static int run_annotated_tests_file(const std::string& path, bool force_debug) {
    std::string raw;
    {
        std::ifstream ifs(path);
        if (!ifs) { std::fprintf(stderr, "ember test: cannot open '%s'\n", path.c_str()); return 2; }
        std::ostringstream oss; oss << ifs.rdbuf(); raw = oss.str();
    }
    std::string base_dir = fs::path(path).parent_path().string();
    std::unordered_set<std::string> seen;
    ember::SourceMap smap;
    std::string src;
    try {
        std::error_code ec;
        seen.insert(fs::weakly_canonical(fs::path(path), ec).string());
        src = ember::resolve_imports(raw, base_dir, seen, &smap, path);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "ember test: import error: %s\n", e.what());
        return 2;
    }
    auto lr = ember::tokenize(src, path.c_str());
    if (!lr.ok) {
        std::fprintf(stderr, "ember test: lex error: %s\n", ember::format_diag(smap, lr.err_line, lr.err_col, lr.error).c_str());
        return 2;
    }
    auto pr = ember::parse(std::move(lr.toks));
    if (!pr.ok) {
        std::fprintf(stderr, "ember test: parse error: %s\n", ember::parse_diag_text(smap, pr).c_str());
        return 2;
    }
    std::vector<std::string> errs;
    auto tests = ember::test_discovery::discover_tests(pr.program, errs);
    if (!errs.empty()) {
        for (const auto& e : errs) std::fprintf(stderr, "ember test: %s\n", e.c_str());
        return 2;
    }
    std::vector<ember::test_discovery::TestOutcome> outcomes;
    outcomes.reserve(tests.size());
    int failed = 0;
    for (const auto& dt : tests) {
        RunOptions opts;
        opts.fn_name = dt.display_name;
        opts.debug = force_debug;
        std::string captured;
        bool captured_ok = false;
        RunResult r = run_capturing_stderr(path, opts, captured, captured_ok);
        const bool is_bool = dt.fn && dt.fn->ret && dt.fn->ret->is_bool();
        const bool ok = (r.status == RunStatus::Ran) && (is_bool ? (r.entry_ret != 0) : (r.entry_ret == 0));
        ember::test_discovery::TestOutcome o;
        o.name = dt.display_name;
        o.ok = ok;
        if (!ok) {
            ++failed;
            if (r.status == RunStatus::Trapped) o.detail = "trapped (exit 70)";
            else if (r.status == RunStatus::NotRun) o.detail = "compile error (exit 2)";
            else if (is_bool) o.detail = "returned false";
            else o.detail = "returned " + std::to_string(r.entry_ret);
        }
        outcomes.push_back(std::move(o));
    }
    const std::string tap = ember::test_discovery::format_tap(outcomes);
    std::fwrite(tap.data(), 1, tap.size(), stdout);
    return failed ? 1 : 0;
}

static int run_test_command(const std::string& dir, bool in_process = false,
                            bool strict_expect = false, bool trust_test_flags = false,
                            bool force_debug = false) {
    if (fs::exists(dir) && fs::is_regular_file(dir)) {
        return run_annotated_tests_file(dir, force_debug);
    }
    if (!fs::exists(dir) || !fs::is_directory(dir)) {
        std::fprintf(stderr, "ember test: no such directory: %s\n", dir.c_str());
        return 2;
    }

    // Enumerate top-level .ember files (non-recursive), sorted for stable output.
    std::vector<fs::path> files;
    for (auto& entry : fs::directory_iterator(dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".ember") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end(),
              [](const fs::path& a, const fs::path& b) {
                  return a.filename().string() < b.filename().string();
              });

    if (files.empty()) {
        std::fprintf(stderr, "ember test: no .ember files in %s\n", dir.c_str());
        return 2;
    }
    if (g_test_shard_n > 1) {
        std::vector<fs::path> mine;
        for (size_t i = 0; i < files.size(); ++i)
            if (i % g_test_shard_n == g_test_shard_k - 1) mine.push_back(files[i]);
        std::fprintf(stderr, "ember test: shard %u/%u runs %zu of %zu files\n", g_test_shard_k, g_test_shard_n, mine.size(), files.size());
        files.swap(mine);
        if (files.empty()) { std::fprintf(stderr, "ember test: this shard has no files\n"); return 2; }
    }

    int test_num = 0;
    int passed = 0;
    int failed = 0;

    const int64_t base_call_budget = g_cli_call_budget;
    const int32_t base_max_depth = g_cli_max_depth;
    for (const auto& filepath : files) {
        std::string name = filepath.filename().string();
        std::string path_str = filepath.string();
        // The PARENT classifies every file (never the child): classification
        // determines opts.sema_only / opts.parse_only, which travel into the
        // child's run_ember_file. Keeping classification in the parent means a
        // fresh child never touches the natives table until run_ember_file
        // re-registers it (register_standard_bindings at the top of the call).
        TestClassifier tc = classify_test(filepath);
        ++test_num;

        if (force_debug && tc.release_only) {
            std::printf("ok %d - %s # SKIP release-only\n", test_num, name.c_str());
            ++passed;
            continue;
        }

        RunOptions opts;
        opts.fn_name = "main";
        opts.jit_level = g_cli_jit_level;   // `ember test --jit-level N` / EMBER_JIT_LEVEL: the whole suite on the ThinIR backend at that level
        opts.backend = g_cli_backend;       // `ember test --backend interp|jit` / EMBER_BACKEND
        opts.sema_only = (tc.kind == TestClassifier::Kind::SemaOk || tc.kind == TestClassifier::Kind::SemaFail);
        opts.parse_only = (tc.kind == TestClassifier::Kind::ParseOk || tc.kind == TestClassifier::Kind::ParseFail);
        opts.gc_env = tc.flag_gc_env;      // `// flags: --gc-env` (TC41)
        opts.strict_globals = tc.flag_strict_globals;   // `// flags: --strict-globals`
        opts.debug = force_debug || tc.flag_debug;      // `ember test --debug` / `// flags: --debug`
        if (!tc.flags_error.empty()) {
            std::printf("not ok %d - %s (unknown `// flags:` option '%s')\n",
                        test_num, name.c_str(), tc.flags_error.c_str());
            ++failed;
            continue;
        }
        // RV16: `// flags: --ffi` grants PERM_FFI (I/O natives AND call_raw /
        // make_executable). A file must not grant itself that: honour it only
        // under the operator's `--trust-test-flags`, otherwise fail the test
        // without running it (never run it silently without the flag either).
        if ((tc.flag_ffi || tc.flag_allow_io || tc.flag_allow_native_code) && !trust_test_flags) {
            const char* flag_label = tc.flag_ffi ? "--ffi"
                                   : tc.flag_allow_io ? "--allow-io"
                                                      : "--allow-native-code";
            const char* perm_label = (tc.flag_ffi || tc.flag_allow_io) ? "PERM_FFI"
                                                                       : "PERM_NATIVE_CODE";
            std::printf("not ok %d - %s (`// flags: %s` grants %s; a test file cannot "
                        "grant itself permissions: rerun with `ember test --trust-test-flags` "
                        "if you trust this directory)\n",
                        test_num, name.c_str(), flag_label, perm_label);
            ++failed;
            continue;
        }
        opts.ffi_mode = tc.flag_ffi;       // `// flags: --ffi` (TC85), operator-trusted
        opts.allow_io_mode = tc.flag_allow_io;
        opts.allow_native_code = tc.flag_allow_native_code;
        // `ember test --mem-limit SIZE` applies to every file; a file may ask
        // for its own `// flags: --mem-limit=N`: a value at or below the default
        // is always honoured (it only tightens), a larger one or 0 (unlimited)
        // widens the sandbox and needs --trust-test-flags.
        // `// flags: --budget=N` / `--max-depth=N`: a file may LOWER the run's
        // limit (`ember test --budget`, else the default), never raise it, not
        // even under --trust-test-flags. The globals are put back per file.
        g_cli_call_budget = base_call_budget;
        g_cli_max_depth = base_max_depth;
        if (!tc.flag_budget.empty()) {
            uint64_t n = 0;
            if (!parse_mem_size(tc.flag_budget, &n)) {
                std::printf("not ok %d - %s (bad `// flags: --budget=%s`)\n", test_num, name.c_str(), tc.flag_budget.c_str());
                ++failed; continue;
            }
            if (n == 0 || n > uint64_t(base_call_budget)) {
                std::printf("not ok %d - %s (`// flags: --budget=%s` raises the budget above %lld; a test file can only lower it)\n",
                            test_num, name.c_str(), tc.flag_budget.c_str(), (long long)base_call_budget);
                ++failed; continue;
            }
            g_cli_call_budget = int64_t(n);
        }
        if (!tc.flag_max_depth.empty()) {
            uint64_t n = 0;
            if (!parse_mem_size(tc.flag_max_depth, &n) || n < 1) {
                std::printf("not ok %d - %s (bad `// flags: --max-depth=%s`)\n", test_num, name.c_str(), tc.flag_max_depth.c_str());
                ++failed; continue;
            }
            if (n > uint64_t(base_max_depth)) {
                std::printf("not ok %d - %s (`// flags: --max-depth=%s` raises the depth limit above %d; a test file can only lower it)\n",
                            test_num, name.c_str(), tc.flag_max_depth.c_str(), int(base_max_depth));
                ++failed; continue;
            }
            g_cli_max_depth = int32_t(n);
        }
        opts.mem_limit_set = g_cli_mem_limit_set;
        opts.mem_limit = g_cli_mem_limit;
        if (!tc.flag_mem_limit.empty()) {
            uint64_t ml = 0;
            if (!parse_mem_size(tc.flag_mem_limit, &ml)) {
                std::printf("not ok %d - %s (bad `// flags: --mem-limit=%s`)\n",
                            test_num, name.c_str(), tc.flag_mem_limit.c_str());
                ++failed;
                continue;
            }
            if ((ml == 0 || ml > ember::DEFAULT_STORE_BYTES_LIMIT) && !trust_test_flags) {
                std::printf("not ok %d - %s (`// flags: --mem-limit=%s` raises the store quota above "
                            "the default; a test file cannot widen its own limits: rerun with "
                            "`ember test --trust-test-flags` if you trust this directory)\n",
                            test_num, name.c_str(), tc.flag_mem_limit.c_str());
                ++failed;
                continue;
            }
            opts.mem_limit_set = true;
            opts.mem_limit = ml;
        }

        int expected = tc.expected_exit;
        int actual = -1;
        // How the run ended (F160). Unknown = the child died before reporting.
        bool status_known = false;
        RunStatus status = RunStatus::NotRun;
        bool leak_found = false;
        int64_t entry_value = 0;      // the full entry return (status == Ran)
        bool diag_ok = true;          // expect-error annotations (F161)
        std::string diag_why;
        // One file, in THIS process: with stderr captured when the test pins
        // its diagnostics (F161), plain otherwise.
        auto run_here = [&]() {
            RunResult result;
            if (tc.checks_diagnostics()) {
                std::string out;
                bool captured_ok = false;
                result = run_capturing_stderr(path_str, opts, out, captured_ok);
                if (captured_ok)
                    diag_ok = expected_diagnostics_ok(tc, out, &diag_why);
                else   // cannot judge: keep the 0/2 verdict, say so
                    std::printf("# note: %s: stderr could not be captured; expect-error "
                                "annotations not checked\n", name.c_str());
            } else {
                result = run_ember_file(path_str, opts);
            }
            return result;
        };

#if defined(_WIN32)
        // Windows has no fork(); coroutines use fibers here and the cross-test
        // state-leak SegFault is macOS/ucontext-specific, so in-process is safe.
        // The --in-process flag also selects this path on POSIX for debugging.
        {
            RunResult result = run_here();
            actual = result.exit_code;
            status = result.status; status_known = true;
            entry_value = result.entry_ret;
        }
#else
        if (in_process) {
            // Debug path (--in-process): the old single-process loop. Reproduces
            // the cross-test state leak on macOS (a coroutine test can SegFault
            // on a dangling pointer from an earlier test). Use only for triage.
            RunResult result = run_here();
            // A child's exit code is cut to 8 bits by the OS; do the same here
            // so both modes judge `// expect: N` (N > 255) alike.
            actual = result.exit_code & 0xFF;
            status = result.status; status_known = true;
            entry_value = result.entry_ret;
        } else {
            // The child reports its RunStatus over a pipe (the exit code alone
            // cannot distinguish "returned 2" from "failed to compile").
            int status_pipe[2] = {-1, -1};
            if (pipe(status_pipe) != 0) {
                std::printf("not ok %d - %s (pipe failed: %s)\n",
                            test_num, name.c_str(), std::strerror(errno));
                ++failed;
                continue;
            }
            // Isolate each file in a CHILD PROCESS so the parent NEVER executes
            // a test — every child inherits the parent's pristine state. This
            // fixes a SegFault where a coroutine test was the victim of a
            // dangling pointer leaked by an earlier in-process test: the ~185-
            // file run_ember_file loop leaked state across tests even though
            // do_cleanup resets the extension stores each call. A fresh child
            // starts from clean parent state; run_ember_file re-registers the
            // natives table per call; and the child _exit()s (NOT exit()) so
            // atexit handlers / static destructors can't re-trigger the leak.
            std::fflush(stdout);  // flush prior TAP lines so the child doesn't
                                  // inherit + re-flush them on its own _exit.
            pid_t pid = fork();
            if (pid < 0) {
                std::printf("not ok %d - %s (fork failed: %s)\n",
                            test_num, name.c_str(), std::strerror(errno));
                close(status_pipe[0]); close(status_pipe[1]);
                ++failed;
                continue;
            }
            if (pid == 0) {
                // Child: run exactly ONE file, then _exit. _exit (not exit)
                // skips atexit handlers and static destructors, so a child that
                // hit bad state can't re-corrupt during teardown. The child
                // inherits the parent's pristine memory (natives table empty,
                // extension stores reset) — run_ember_file registers everything
                // fresh and do_cleanup() resets it before we get here.
                close(status_pipe[0]);
                RunResult result = run_here();
                if (!diag_ok)   // the parent only learns the verdict
                    std::fprintf(stderr, "ember test: %s: %s\n", name.c_str(),
                                 diag_why.size() > 2 ? diag_why.c_str() + 2 : diag_why.c_str());
                std::fflush(stdout);  // surface any child stdout before _exit
                                       // (which does NOT flush stdio buffers).
                TestChildRecord rec;
                rec.status = uint8_t(result.status);
                rec.diag_ok = diag_ok ? 1 : 0;
                rec.entry_ret = result.entry_ret;
#if defined(EMBER_CLI_LSAN_CHECK)
                // F165: _exit skips LSan's atexit leak check, so run it
                // explicitly (a no-op returning 0 unless detect_leaks=1).
                if (__lsan_do_recoverable_leak_check() != 0) rec.leak = 1;
#endif
                ssize_t wr = write(status_pipe[1], &rec, sizeof(rec));
                (void)wr;
                close(status_pipe[1]);
                _exit(result.exit_code);
            }
            close(status_pipe[1]);
            // Parent: reap the child and decode its termination status.
            int wstatus = 0;
            bool wait_ok = true;
            while (waitpid(pid, &wstatus, 0) < 0) {
                if (errno != EINTR) { wait_ok = false; break; }
            }
            TestChildRecord rec;
            ssize_t got = 0;
            while (got < ssize_t(sizeof(rec))) {
                ssize_t n = read(status_pipe[0], reinterpret_cast<char*>(&rec) + got,
                                 sizeof(rec) - size_t(got));
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) break;
                got += n;
            }
            close(status_pipe[0]);
            if (got == ssize_t(sizeof(rec))) {
                status_known = true;
                status = RunStatus(rec.status);
                leak_found = rec.leak != 0;
                diag_ok = rec.diag_ok != 0;
                if (!diag_ok) diag_why = tc.kind == TestClassifier::Kind::Run ? ", expected trap not reported (see stderr)" : ", expected diagnostics not reported (see stderr)";
                entry_value = rec.entry_ret;
            }
            if (!wait_ok) {
                std::printf("not ok %d - %s (waitpid failed: %s)\n",
                            test_num, name.c_str(), std::strerror(errno));
                ++failed;
                continue;
            }
            if (WIFEXITED(wstatus)) {
                actual = WEXITSTATUS(wstatus);
            } else if (WIFSIGNALED(wstatus)) {
                // Crash (e.g. SIGSEGV=11 -> 139): encode as 128+signo, the
                // conventional shell encoding, so it never matches a real
                // expected exit and surfaces clearly in the TAP `got` field.
                actual = 128 + WTERMSIG(wstatus);
                status_known = false;   // died: whatever it reported is moot
            } else {
                actual = -1;  // unknown termination — fails the compare below
                status_known = false;
            }
        }
#endif

        // Run tests must also have ENDED the expected way (F160); sema/parse
        // classifications keep comparing the 0/2 code.
        bool ok = (actual == expected);
        std::string why;
        long long shown_expected = expected, shown_actual = actual;
        if (tc.kind == TestClassifier::Kind::Run) {
            if (!status_known) {
                ok = false; why = ", child did not report a status";
            } else if (tc.expect_trap) {
                if (status != RunStatus::Trapped) { ok = false; why = ", did not trap"; }
            } else if (status != RunStatus::Ran) {
                ok = false;
                why = status == RunStatus::Trapped ? ", trapped" : ", did not compile/run";
            } else if (entry_value != tc.expected_value) {
                // It ran, but the FULL entry value is not N: only the 8-bit
                // exit code matches (or nothing does). Fatal under
                // --strict-expect; otherwise a visible note.
                if (strict_expect) {
                    ok = false;
                    shown_expected = tc.expected_value;
                    shown_actual = entry_value;
                    why = " (full entry return value, --strict-expect)";
                } else if (ok) {
                    std::printf("# note: %s passes only modulo 256 (entry returned %lld, "
                                "expect: %lld)\n", name.c_str(), (long long)entry_value,
                                (long long)tc.expected_value);
                }
            }
        }
        if (ok && tc.checks_diagnostics() && (!status_known || !diag_ok)) {
            ok = false;
            why = !status_known ? ", child did not report a status" : diag_why;
        }
        if (leak_found) { ok = false; why = ", LeakSanitizer reported leaks"; }
        if (ok) {
            std::printf("ok %d - %s\n", test_num, name.c_str());
            ++passed;
        } else {
            std::printf("not ok %d - %s (expected %lld got %lld%s)\n", test_num, name.c_str(),
                        shown_expected, shown_actual, why.c_str());
            ++failed;
        }
    }

    std::printf("\n# %d/%d passed, %d failed\n", passed, test_num, failed);
    return failed > 0 ? 1 : 0;
}

// ---- Family C: shared compile-to-state helper ----
// compile_script is the compile portion of run_ember_file (read -> imports ->
// lex -> parse -> sema -> codegen -> finalize), returning the compiled state
// (fns, dispatch table, slots, globals, program) WITHOUT calling any function
// and WITHOUT cleanup. The caller owns the returned state and must keep it
// alive for as long as any JIT'd entry is callable. Used by `ember pipe`
// (several modules alive simultaneously) and `ember live` (recompiled on file
// change). Mirrors run_ember_file's proven flow exactly; the difference is the
// state is RETURNED, not consumed + cleaned up in place.
//
// The returned CompiledScript keeps the ModuleRegistry + linked .em modules
// alive (their base/dispatch addresses are baked into the JIT'd code as imm64
// relocs and dereferenced at call time), so a pipe/live module that uses live
// `link "x.em" as x;` directives keeps working after compile returns.
struct CompiledScript {
    std::vector<ember::CompiledFn> fns;
    std::unique_ptr<ember::DispatchTable> table;
    std::unordered_map<std::string, int> slots;
    // Qualified fn name (`f` / `Ns::f`) -> entry ptr, and the declared
    // signature the host must check before calling it through a thunk (K5).
    std::unordered_map<std::string, void*> entries;
    std::unordered_map<std::string, ember::EmSignature> entry_sigs;
    ember::GlobalsBlock gb;
    std::vector<uint8_t> gb_store;
    std::unique_ptr<ember::ListStore> list_store;   // growable lists; after gb_store, so it goes first
    ember::Program prog;
    ember::StructLayoutTable struct_layouts;
    std::unique_ptr<ember::ModuleRegistry> registry;     // kept alive (base baked into fns)
    std::vector<ember::LoadedModule> linked_ems;          // kept alive (dispatch baked into fns)
    // F145: the registered-fn allowlist whose data() is baked into every
    // call-target guard as an imm64. It must live exactly as long as the code
    // (it used to be a compile_script local, freed on return, so every
    // indirect call in `ember pipe` / `ember live` read freed heap). Its heap
    // buffer is stable across moves; never resize it after compiling.
    std::vector<uint8_t> fn_allowlist;
    bool ok = false;

    CompiledScript() = default;
    ~CompiledScript() { for (auto& fn : fns) if (fn.exec) ember::free_executable(fn.exec); }
    CompiledScript(const CompiledScript&) = delete;
    CompiledScript& operator=(const CompiledScript&) = delete;
    CompiledScript(CompiledScript&&) noexcept = default;
    CompiledScript& operator=(CompiledScript&&) noexcept = default;
};

static std::unique_ptr<CompiledScript> compile_script(
        const std::string& file_path,
        const std::unordered_map<std::string, ember::NativeSig>& natives,
        const ember::OpOverloadTable& overloads,
        std::string& err) {
    using namespace ember;
    auto cs = std::make_unique<CompiledScript>();

    if (!fs::exists(file_path)) { err = "no such file: " + file_path; return nullptr; }
    std::string raw = read_file(file_path.c_str());
    if (raw.empty() && fs::file_size(file_path) > 0) { err = "cannot read " + file_path; return nullptr; }
    if (raw.empty()) { err = "empty file: " + file_path; return nullptr; }
    std::string base_dir = fs::path(file_path).parent_path().string();
    std::unordered_set<std::string> seen;
    SourceMap smap;
    std::string src;
    try {
        seen.insert(fs::weakly_canonical(fs::path(file_path)).string());
        src = resolve_imports(raw, base_dir, seen, &smap, file_path);
    } catch (const std::exception& e) {
        err = "import error: ";
        if (smap.err_line) err += smap.err_file + ":" + std::to_string(smap.err_line) + ": ";
        err += e.what();
        return nullptr;
    }

    auto lr = tokenize(src, file_path.c_str());
    if (!lr.ok) { err = "lex error: " + format_diag(smap, lr.err_line, lr.err_col, lr.error); return nullptr; }
    auto pr = parse(std::move(lr.toks));
    if (!pr.ok) { err = "parse error: " + parse_diag_text(smap, pr); return nullptr; }
    if (pr.program.funcs.empty()) { err = "no functions in " + file_path; return nullptr; }
    cs->prog = std::move(pr.program);

    std::unordered_map<std::string, int> slots = assign_script_slots(cs->prog);
    cs->slots = slots;

    cs->struct_layouts = build_struct_layouts(cs->prog);
    cs->prog.string_xor_key = 0xA5;

    cs->registry = std::make_unique<ModuleRegistry>(64);
    ModuleExportTable module_exports;
    // The linked_ems vector must not reallocate once a module is linked (the
    // registry + baked code hold its dispatch/global buffers).
    cs->linked_ems.reserve(cs->prog.links.size());
    for (const auto& ld : cs->prog.links) {
        if (ld.is_file) {
            // F90/F117/D1(d): script-chosen path -- confine it, refuse
            // unsigned .em links without --allow-unsigned-em, and keep raw
            // native .em behind --allow-raw-em (see run_ember_file).
            std::string path, perr;
            if (!resolve_script_link_path(ld.target, base_dir, path, &perr)) {
                err = "link '" + ld.target + "' rejected: " + perr; return nullptr;
            }
            if (!g_em_policy.allow_unsigned) {
                err = "link '" + ld.target + "' rejected: unsigned .em script links are disabled by default "
                      "(pass --allow-unsigned-em to allow unsigned v5/v6 IR, or --allow-raw-em for raw native code)";
                return nullptr;
            }
            cs->linked_ems.emplace_back();
            std::string lerr;
            EmLoadPolicy em_policy = cli_em_policy(0u, g_em_policy.allow_raw, g_cli_debug);
            if (!link_em_file(*cs->registry, path.c_str(), ld.alias, cs->linked_ems.back(), &lerr, &natives, nullptr, &em_policy)) {
                err = "link '" + ld.target + "' failed: " + lerr; return nullptr;
            }
            uint32_t id = cs->registry->find_by_name(ld.alias);
            add_exports(module_exports, ld.alias, build_em_exports(cs->linked_ems.back(), id));
        } else {
            std::string path, perr;
            int rr = resolve_bare_link(*cs->registry, ld.target, path, &perr);
            if (rr < 0) { err = "link '" + ld.target + "' rejected: " + perr; return nullptr; }
            if (rr == 1) {
                ember::ModuleSearchPath::Guard g(g_module_paths, ld.target);
                if (!g.ok()) { err = "link '" + ld.target + "' rejected: circular link"; return nullptr; }
                cs->linked_ems.emplace_back();
                std::string lerr;
                EmLoadPolicy em_policy = cli_em_policy(0u, g_em_policy.allow_raw, g_cli_debug);
                if (!link_em_file(*cs->registry, path.c_str(), ld.alias, cs->linked_ems.back(), &lerr, &natives, nullptr, &em_policy)) {
                    err = "link '" + ld.target + "' failed: " + lerr; return nullptr;
                }
                uint32_t id = cs->registry->find_by_name(ld.alias);
                add_exports(module_exports, ld.alias, build_em_exports(cs->linked_ems.back(), id));
            }
        }
    }

    SemaResult sr;
    try {
        SemaLimits live_limits;
        live_limits.checked_arith = g_cli_debug;
        sr = sema(cs->prog, natives, slots, 0, &overloads, &cs->struct_layouts, &module_exports, &live_limits);
    } catch (const safety::DepthLimitExceeded& e) {
        err = std::string("fatal: ") + e.what();
        return nullptr;
    }
    if (!sr.ok) {
        err = "sema errors: ";
        for (auto& e : sr.errors) err += format_diag(smap, e.line, e.col, e.msg) + "; ";
        return nullptr;
    }

    HostGlobalsLayout tgl;
    {
        std::string lerr;
        if (!compute_host_globals_layout(cs->prog, cs->struct_layouts, tgl, &lerr)) {
            err = "globals layout error: " + lerr; return nullptr;
        }
    }
    cs->gb_store.assign(size_t(tgl.total_size), 0);
    cs->gb.base = int64_t(cs->gb_store.data());
    {
        std::string rerr;
        if (!register_host_globals(cs->prog, tgl, cs->gb, &rerr)) {
            err = "globals layout error: " + rerr; return nullptr;
        }
    }
    {
        auto lp = ember::list_places(cs->prog, cs->gb.offsets, cs->struct_layouts);
        if (!lp.empty())
            cs->list_store = std::make_unique<ember::ListStore>(
                cs->gb_store.data(), cs->gb_store.size(), std::move(lp), nullptr,
                std::getenv("EMBER_LIST_GUARD") ? &ember::list_guard_allocator() : nullptr);
    }
    g_globals_for_codegen = nullptr;
    auto string_alloc_thunk = [](const char* bytes, int64_t len) -> int64_t {
        return ember::ext_string::alloc(std::string(bytes, size_t(len > 0 ? len : 0)));
    };
    GlobalInitCtx gic{cs->gb_store, cs->gb.index, cs->gb.types};
    gic.string_alloc_fn = string_alloc_thunk;
    gic.offsets = &cs->gb.offsets;
    gic.sizes = &cs->gb.sizes;
    gic.backing_offsets = &tgl.backing_offsets;
    gic.structs = &cs->struct_layouts;
    eval_global_initializers(cs->prog, gic);

    cs->table = std::make_unique<DispatchTable>(cs->prog.funcs.size());
    CodeGenCtx ctx;
    ctx.checked_arith = g_cli_debug;   // --debug (pipe / live)
    // GA-DIAG-04: --debug also names file:line:col of a trap (as `ember run`).
    ctx.debug_trap_locs = g_cli_debug;
    if (g_cli_debug) ctx.debug_source_map = std::make_shared<SourceMap>(smap);
    ctx.globals_base = cs->gb.base;
    ctx.globals_index = &cs->gb.index;
    ctx.globals_types = &cs->gb.types;
    ctx.globals_offsets = &cs->gb.offsets;
    ctx.dispatch_base = int64_t(cs->table->base());
    ctx.natives = &natives;
    ctx.script_slots = &cs->slots;
    ctx.structs = &cs->struct_layouts;
    ctx.registry_base = int64_t(cs->registry->base());
    // safe-execution (match run_ember_file: context reg + budgets + trap stub)
    ctx.trap_stub = reinterpret_cast<void*>(&ember_cli_trap);
    ctx.use_context_reg = true;
    ctx.emit_budget_checks = true;
    ctx.max_call_depth = cli_stack_depth_limit();
    ctx.emit_depth_checks = true;
    cs->fn_allowlist = build_fn_allowlist(cs->slots, int(cs->slots.size()));
    ctx.fn_allowlist_base = int64_t(cs->fn_allowlist.data());
    ctx.fn_slot_count = int64_t(cs->slots.size());

    cs->fns.reserve(cs->prog.funcs.size());
    try {
        for (auto& fn : cs->prog.funcs) {
            CompiledFn cf = compile_func(fn, ctx);
            if (!finalize(cf)) { err = compile_fail_reason(fn, ctx, cf) + " for " + fn.name; return nullptr; }
            cs->table->set(fn.slot, cf.entry);
            // Keyed by the QUALIFIED name (a bare-name key let `Ns::f`
            // silently replace a top-level `f`). Compiler-generated bodies are
            // never host entries (K5): a lambda body's hidden first parameter
            // is its env pointer (a pipe stage `m::__lambda_0` turned the
            // previous stage's value into one), and a coroutine body is only
            // entered through coroutine_start. The pipe check sees only the
            // EmSignature, so they are left out of the entry maps entirely.
            if (!fn.is_lambda && !fn.is_coroutine) {
                const std::string qn = fn.ns.empty() ? fn.name : fn.ns + "::" + fn.name;
                cs->entries[qn] = cf.entry;
                EmSignature sig;
                sig.ret = fn.ret ? *fn.ret : Type{};
                for (const auto& p : fn.params) sig.params.push_back(p.ty ? *p.ty : Type{});
                cs->entry_sigs[qn] = std::move(sig);
            }
            cs->fns.push_back(std::move(cf));
        }
    } catch (const safety::DepthLimitExceeded& e) {
        err = std::string("fatal: ") + e.what();
        return nullptr;
    }
    cs->ok = true;
    return cs;
}

// ---- Family C: `ember pipe` — dataflow pipeline runner ----
// (docs/ROADMAP.md Family C). Loads several modules (.ember compiled from
// source or .em loaded via the bundler), wires their named functions into a
// linear chain of single-arg i64->i64 stages, runs a stream of i64 values
// through it, and reports the transformed result (each value's final output +
// the sum). The exit code is the sum (mod 2^31) so a test harness can verify
// the pipeline by exit code. Exercises the bundler (load_em_file for .em
// modules) + module linking (the host wires module outputs to module inputs)
// + the compile path. The host orchestrates the chain (call stage[0](value) ->
// stage[1](result) -> ...) — no script-to-script cross-module calls needed for
// v1's linear chain, so each module is compiled standalone against its own
// dispatch table + registry.
//
// Config format (a simple text file, one directive per line, `#` comments):
//   module <alias> <path>      path is .ember (compiled) or .em (loaded)
//   stage  <alias>::<function> one stage per line, in chain order
//   input  <start> <count>     stream: start..start+count-1 (default: 1 5)
// Module paths are resolved relative to the config file's directory.
static int run_pipe_command(const std::string& config_path) {
    using namespace ember;
    if (!fs::exists(config_path)) {
        std::fprintf(stderr, "ember pipe: no such config: %s\n", config_path.c_str());
        return 2;
    }
    std::ifstream cf(config_path);
    if (!cf) { std::fprintf(stderr, "ember pipe: cannot read %s\n", config_path.c_str()); return 2; }
    std::string config_dir = fs::path(config_path).parent_path().string();

    struct StageDecl { std::string alias; std::string fn; };
    struct ModuleDecl { std::string alias; std::string path; };
    std::vector<ModuleDecl> modules;
    std::vector<StageDecl> stages;
    long long input_start = 1; long long input_count = 5;

    std::string line;
    while (std::getline(cf, line)) {
        auto hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos) continue;
        line = line.substr(first);
        std::istringstream iss(line);
        std::string kw; iss >> kw;
        if (kw == "module") {
            ModuleDecl m; iss >> m.alias >> m.path;
            if (m.alias.empty() || m.path.empty()) {
                std::fprintf(stderr, "ember pipe: bad module line (need <alias> <path>)\n"); return 2;
            }
            modules.push_back(m);
        } else if (kw == "stage") {
            std::string ref; iss >> ref;
            auto sep = ref.find("::");
            if (sep == std::string::npos) {
                std::fprintf(stderr, "ember pipe: bad stage '%s' (expected alias::fn)\n", ref.c_str()); return 2;
            }
            StageDecl s; s.alias = ref.substr(0, sep); s.fn = ref.substr(sep + 2);
            if (s.alias.empty() || s.fn.empty()) {
                std::fprintf(stderr, "ember pipe: bad stage '%s'\n", ref.c_str()); return 2;
            }
            stages.push_back(s);
        } else if (kw == "input") {
            iss >> input_start >> input_count;
            if (input_count < 0) input_count = 0;
        } else if (!kw.empty()) {
            std::fprintf(stderr, "ember pipe: unknown directive '%s'\n", kw.c_str()); return 2;
        }
    }

    if (modules.empty()) { std::fprintf(stderr, "ember pipe: no modules declared\n"); return 2; }
    if (stages.empty()) { std::fprintf(stderr, "ember pipe: no stages declared\n"); return 2; }

    // resolve module paths relative to the config file's directory (keep relative form for diagnostics; compile_script canonicalizes only for import dedup)
    for (auto& m : modules) {
        if (!m.path.empty() && !(m.path[0]=='/'||m.path[0]=='\\') && (m.path.size()<2||m.path[1]!=':')) {
            m.path = (fs::path(config_dir) / m.path).lexically_normal().string();
        }
    }

    // register standard bindings once (shared across all modules — the native
    // fn_ptrs are stable process-global C functions; rebuilding the map is
    // idempotent. Each module bakes the same fn_ptrs into its JIT code).
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    register_standard_bindings(natives, &overloads);

    // compile/load each module. .ember -> compile_script; .em -> load_em_file
    // (exercises the bundler). Both populate the entries map (name -> entry).
    std::vector<std::unique_ptr<CompiledScript>> mods;
    std::unordered_map<std::string, CompiledScript*> mod_by_alias;
    std::vector<LoadedModule> em_mods;  // keep .em modules alive (own their pages)
    em_mods.reserve(modules.size());     // no reallocation: dispatch buffer addrs stay stable
    mods.reserve(modules.size());
    for (auto& m : modules) {
        auto cs = std::make_unique<CompiledScript>();
        std::string ext = fs::path(m.path).extension().string();
        if (ext == ".em") {
            em_mods.emplace_back();
            std::string lerr;
            // Unsigned IR needs --allow-unsigned-em, raw code --allow-raw-em.
            EmLoadPolicy em_policy = cli_em_policy(0u, g_em_policy.allow_raw && !g_em_policy.deny_raw_operator, g_cli_debug);
            if (!load_em_file(m.path.c_str(), em_mods.back(), &lerr, nullptr, &natives, nullptr, &em_policy)) {
                if (!report_em_refusal(m.path, lerr))
                    std::fprintf(stderr, "ember pipe: module '%s' (.em load) failed: %s\n", m.alias.c_str(), lerr.c_str());
                return 2;
            }
            LoadedModule& lm = em_mods.back();
            // The stage pointer and the checked signature come from the SAME
            // name_table row: the first row for a name. entry_by_name always
            // resolves that first row, so it is the row that inserts (a later
            // duplicate is skipped by the count, or gets nullptr when the
            // first row is not a host entry). entry_by_name hands out no
            // coroutine body (RC59: entered only through coroutine_start; the
            // .ember path leaves them out of `entries` too) and no raw logical
            // slot of a keyed V6 module, so those names are simply not stages.
            for (const auto& kv : lm.name_table) {
                // CX-26: is_host_entry_refused = coroutine OR lambda body
                // (entry_by_name below also returns nullptr for both).
                if (cs->entries.count(kv.first) || lm.is_host_entry_refused(kv.second)) continue;
                void* p = lm.entry_by_name(kv.first.c_str());
                if (!p) continue;
                cs->entries[kv.first] = p;
                // K5: the recorded per-slot signature (v2+). A name with
                // no recorded signature (v1) gets no entry_sigs row and
                // is refused at stage resolution below.
                if (kv.second < lm.signatures_by_slot.size())
                    cs->entry_sigs[kv.first] = lm.signatures_by_slot[kv.second];
            }
        } else {
            std::string cerr;
            auto compiled = compile_script(m.path, natives, overloads, cerr);
            if (!compiled) {
                std::fprintf(stderr, "ember pipe: module '%s' failed: %s\n", m.alias.c_str(), cerr.c_str());
                return 2;
            }
            cs = std::move(compiled);
        }
        mod_by_alias[m.alias] = cs.get();
        mods.push_back(std::move(cs));
    }

    // resolve stages -> entry pointers
    struct StageEntry { std::string alias, fn; void* entry; };
    std::vector<StageEntry> chain;
    for (auto& s : stages) {
        auto it = mod_by_alias.find(s.alias);
        if (it == mod_by_alias.end()) {
            std::fprintf(stderr, "ember pipe: stage '%s::%s' references unknown module '%s'\n",
                         s.alias.c_str(), s.fn.c_str(), s.alias.c_str()); return 2;
        }
        auto eit = it->second->entries.find(s.fn);
        if (eit == it->second->entries.end()) {
            std::fprintf(stderr, "ember pipe: stage function '%s::%s' not found\n", s.alias.c_str(), s.fn.c_str());
            return 2;
        }
        // K5 (F0/F42): a stage is called as fn(i64) -> i64 through
        // ember_call_i64, which leaves context_t* in the next argument
        // register — a two-parameter or slice stage would receive host
        // pointers (and chaining stages turned that into arbitrary
        // read/write). Check the declared signature before ANY value flows.
        auto sit2 = it->second->entry_sigs.find(s.fn);
        std::string why;
        if (sit2 == it->second->entry_sigs.end()) {
            std::fprintf(stderr, "ember pipe: stage '%s::%s' has no recorded signature; refusing to call it\n",
                         s.alias.c_str(), s.fn.c_str());
            return 2;
        }
        if (!host_signature_ok(sit2->second.params, sit2->second.ret, HostThunk::PipeStage, &why)) {
            std::fprintf(stderr, "ember pipe: stage '%s::%s' cannot be a pipe stage: %s\n",
                         s.alias.c_str(), s.fn.c_str(), why.c_str());
            return 2;
        }
        StageEntry se; se.alias = s.alias; se.fn = s.fn; se.entry = eit->second;
        chain.push_back(se);
    }

    std::printf("ember pipe: %zu stage(s), %lld value(s)\n", chain.size(), input_count);
    for (auto& se : chain)
        std::printf("  stage %s::%s\n", se.alias.c_str(), se.fn.c_str());

    // run the stream through the chain. One context_t for the whole run;
    // every stage call is an outer call: call_depth/catch state are reset and
    // the budget refilled before it (F147: the budget used to be set once for
    // the whole stream). Traps in .ember stages are recoverable via the
    // checkpoint (matches run_ember_file's safe-execution model); a guard trap
    // inside a raw .em stage executes udf/ud2 and kills the process (no trap
    // stub is baked into emitted modules — see the emit-em note).
    context_t ectx;
    ectx.budget_remaining = g_cli_call_budget;
    ectx.max_call_depth = cli_stack_depth_limit();
    CliGcMeterScope gc_meter(&ectx);   // RV-runtime-10: meter stage collections
    int64_t sum = 0;
    bool trapped = false;
    for (long long i = 0; i < input_count; ++i) {
        int64_t value = int64_t(input_start + i);
        int64_t out = value;
        ectx.has_checkpoint = true;
        if (EMBER_SETJMP(ectx.checkpoint)) {
            std::fprintf(stderr, "ember pipe: RUNTIME TRAP at value %lld: %s%s\n",
                         (long long)value, cli_trap_text(ectx).c_str(), cli_trap_hint(effective_trap(ectx)));
            cli_print_callers(effective_trap_loc(ectx));
            trapped = true; break;
        }
        for (auto& se : chain) {
            prepare_outer_call(ectx);
            out = ember_call_i64(se.entry, &ectx, out);
            if (ectx.pending_trap != TrapReason::None) {
                std::fprintf(stderr, "ember pipe: RUNTIME TRAP at value %lld: %s%s\n",
                             (long long)value, cli_trap_text(ectx).c_str(), cli_trap_hint(ectx.pending_trap));
                cli_print_callers(effective_trap_loc(ectx));
                trapped = true; break;
            }
        }
        ectx.has_checkpoint = false;
        if (trapped) break;
        std::printf("[%lld] -> %lld\n", (long long)value, (long long)out);
        sum += out;
    }
    ectx.has_checkpoint = false;
    if (trapped) return 70;
    std::printf("pipe result sum: %lld\n", (long long)sum);
    return int(uint64_t(sum) & 0x7fffffff);
}

// ---- Family C: `ember live` — live-coding/reload runner ----
// (docs/ROADMAP.md Family C). Compiles <file.ember>, runs @on_tick in a loop
// (printing each tick's return value so the output evolves), polls the file's
// mtime/content every poll_ms, and on change recompiles + swaps the module so the tick
// output reflects the new code. Uses the hot-reload API (HotReloadDomain +
// ExecutionGuard around each tick call — the documented recipe) for safe page
// retirement; the full recompile + swap is a v1 simplification (per-function
// reload_function would require source-span tracking, deferred). --tick-count N
// auto-stops (for tests/non-interactive); otherwise runs until 'q'.
//
// @entry (if present) is called once at load; if it returns <= 0 the module
// unloads and live exits (matches the --tick stay-loaded contract). If there
// is no @entry, live starts ticking immediately (a live-coding file can be
// just @on_tick).
struct LiveModule {
    std::unique_ptr<CompiledScript> script;   // the compiled state (fns, table, globals, prog)
    ember::HotReloadDomain domain;                    // ExecutionGuard around each tick call (hot-reload API)
    std::vector<ember::AnnotatedFn> ticks;            // @on_tick functions (resolved against script->slots)
    int tick_slot = -1;                        // the (first) @on_tick slot for fast per-tick call
};

static std::unique_ptr<LiveModule> make_live_module(
        const std::string& file_path,
        const std::unordered_map<std::string, ember::NativeSig>& natives,
        const ember::OpOverloadTable& overloads,
        std::string& err) {
    using namespace ember;
    auto compiled = compile_script(file_path, natives, overloads, err);
    if (!compiled) return nullptr;
    auto lm = std::make_unique<LiveModule>();
    lm->script = std::move(compiled);
    auto ticks = get_annotated_functions(lm->script->prog, "@on_tick");
    if (ticks.empty()) { err = "no @on_tick functions (nothing to live-code)"; return nullptr; }
    // K5: @on_tick and @entry are called through ember_call_void. Validate
    // every one on the initial load AND on each reload (a reload can change a
    // signature) before any call.
    for (const char* ann : {"@on_tick", "@entry"}) {
        for (const auto& af : get_annotated_functions(lm->script->prog, ann)) {
            std::string why;
            if (!host_signature_ok(af, HostThunk::Void, &why)) {
                err = std::string(ann) + " function '" + af.name + "' cannot be called by the host: " + why;
                return nullptr;
            }
        }
    }
    lm->ticks = std::move(ticks);
    lm->tick_slot = lm->ticks.front().slot;
    return lm;
}

static int run_live_command(const std::string& file_path,
                            int tick_interval_ms, int tick_max, int poll_ms) {
    using namespace ember;
    if (!fs::exists(file_path)) {
        std::fprintf(stderr, "ember live: no such file: %s\n", file_path.c_str());
        return 2;
    }
    std::unordered_map<std::string, NativeSig> natives;
    OpOverloadTable overloads;
    register_standard_bindings(natives, &overloads);

    std::string err;
    auto lm = make_live_module(file_path, natives, overloads, err);
    if (!lm) {
        std::fprintf(stderr, "ember live: compile failed: %s\n", err.c_str());
        return 2;
    }

    // GA-SAFE-12: carry one StoreQuota for the entire `ember live` session
    // (initial @entry, every tick, and reloaded @entry) so cross-tick leaks
    // are bounded and honour --mem-limit.
    auto session_quota = std::make_shared<StoreQuota>();
    if (g_cli_mem_limit_set) session_quota->set_mem_limit(g_cli_mem_limit);

    // @entry: call once if present. If it returns <= 0, the module unloads
    // (no live tick). If no @entry, start ticking immediately.
    auto entry_fns = get_annotated_functions(lm->script->prog, "@entry");
    if (!entry_fns.empty()) {
        void* entry = lm->script->table->get(entry_fns.front().slot);
        if (entry) {
            context_t ectx; ectx.budget_remaining = g_cli_call_budget; ectx.max_call_depth = cli_stack_depth_limit();
            ectx.store_quota = session_quota;
            StoreContextScope store_scope(&ectx);
            CliGcMeterScope gc_meter(&ectx);   // RV-runtime-10
            ectx.has_checkpoint = true;
            int64_t entry_ret = 0;
            if (EMBER_SETJMP(ectx.checkpoint)) {
                std::fprintf(stderr, "ember live: @entry trap: %s%s\n",
                             cli_trap_text(ectx).c_str(), cli_trap_hint(effective_trap(ectx)));
                cli_print_callers(effective_trap_loc(ectx));
                return 70;
            }
            entry_ret = ember_call_void(entry, &ectx);
            ectx.has_checkpoint = false;
            if (ectx.pending_trap != TrapReason::None) {
                std::fprintf(stderr, "ember live: @entry trap: %s%s\n",
                             cli_trap_text(ectx).c_str(), cli_trap_hint(ectx.pending_trap));
                cli_print_callers(effective_trap_loc(ectx));
                return 70;
            }
            if (entry_ret <= 0) {
                std::printf("ember live: @entry returned %lld (<= 0), module unloaded\n",
                            (long long)entry_ret);
                return 0;
            }
        }
    }

    std::printf("ember live: %s — %zu @on_tick fn(s), %dms tick, %dms poll. ",
                file_path.c_str(), lm->ticks.size(), tick_interval_ms, poll_ms);
    if (tick_max > 0) std::printf("--tick-count %d\n", tick_max);
    else std::printf("press 'q' to quit\n");

    // Change detection: compare the file CONTENT, not just the mtime. Windows
    // NTFS caches/delays last-write-time updates, so an mtime-only check misses
    // rapid edits (verified: a 60ms-gap overwrite can leave mtime unchanged).
    // Reading the (small) file each poll and string-comparing is robust and
    // cheap. `last_source` is the source the current module was compiled from.
    std::string last_source = read_file(file_path.c_str());
    uint64_t tick_count = 0;
    int exit_code = 0;
    bool stopped = false;
    auto last_poll = std::chrono::steady_clock::now();

    while (!stopped) {
        if (tick_max > 0 && tick_count >= uint64_t(tick_max)) break;
        // ---- run one tick under an ExecutionGuard (hot-reload API recipe) ----
        int64_t tick_ret = 0;
        bool tick_trapped = false;
        {
            auto guard = lm->domain.guard();
            context_t ectx; ectx.budget_remaining = g_cli_call_budget; ectx.max_call_depth = cli_stack_depth_limit();
            ectx.store_quota = session_quota;
            StoreContextScope store_scope(&ectx);
            CliGcMeterScope gc_meter(&ectx);   // RV-runtime-10
            ectx.call_depth = 0;
            ectx.has_checkpoint = true;
            if (EMBER_SETJMP(ectx.checkpoint)) {
                std::fprintf(stderr, "ember live: tick %llu trap: %s%s\n",
                             (unsigned long long)tick_count, cli_trap_text(ectx).c_str(),
                             cli_trap_hint(effective_trap(ectx)));
                cli_print_callers(effective_trap_loc(ectx));
                tick_trapped = true; exit_code = 70;
            } else {
                void* f = lm->script->table->get(lm->tick_slot);
                if (f) tick_ret = ember_call_void(f, &ectx);
                if (ectx.pending_trap != TrapReason::None) {
                    std::fprintf(stderr, "ember live: tick %llu trap: %s%s\n",
                                 (unsigned long long)tick_count, cli_trap_text(ectx).c_str(),
                                 cli_trap_hint(ectx.pending_trap));
                    cli_print_callers(effective_trap_loc(ectx));
                    tick_trapped = true; exit_code = 70;
                }
            }
            ectx.has_checkpoint = false;
        }
        ++tick_count;
        std::printf("tick %llu: %lld\n", (unsigned long long)tick_count, (long long)tick_ret);
        std::fflush(stdout);
        if (tick_trapped) break;

        // ---- poll the file content every poll_ms; reload on change ----
        // (mtime is unreliable on Windows for short intervals — see the note
        // above last_source. Content comparison is the real detector. The poll
        // is throttled to poll_ms so a fast tick loop doesn't re-read the file
        // every tick.)
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_poll).count() >= poll_ms) {
            last_poll = now;
            std::string cur_source = read_file(file_path.c_str());
            if (cur_source != last_source) {
                last_source = cur_source;
                std::printf("ember live: file changed, recompiling...\n");
                std::string rerr;
                auto new_lm = make_live_module(file_path, natives, overloads, rerr);
                if (new_lm) {
                    // re-run @entry of the new module if present (a reload is a fresh
                    // load: @entry re-fires so globals/state reseed). If it returns
                    // <= 0, keep the old module (the new one chose to unload).
                    auto new_entry = get_annotated_functions(new_lm->script->prog, "@entry");
                    bool keep_new = true;
                    if (!new_entry.empty()) {
                        void* e = new_lm->script->table->get(new_entry.front().slot);
                        if (e) {
                            context_t ectx; ectx.budget_remaining = g_cli_call_budget; ectx.max_call_depth = cli_stack_depth_limit();
                            ectx.store_quota = session_quota;
                            StoreContextScope store_scope(&ectx);
                            CliGcMeterScope gc_meter(&ectx);   // RV-runtime-10
                            ectx.has_checkpoint = true;
                            int64_t er = 0;
                            if (EMBER_SETJMP(ectx.checkpoint)) {
                                std::fprintf(stderr, "ember live: reloaded @entry trap: %s%s\n",
                                             cli_trap_text(ectx).c_str(), cli_trap_hint(effective_trap(ectx)));
                                cli_print_callers(effective_trap_loc(ectx));
                                keep_new = false;
                            } else {
                                er = ember_call_void(e, &ectx);
                                if (ectx.pending_trap != TrapReason::None) {
                                    std::fprintf(stderr, "ember live: reloaded @entry trap: %s%s\n",
                                                 cli_trap_text(ectx).c_str(), cli_trap_hint(ectx.pending_trap));
                                    cli_print_callers(effective_trap_loc(ectx));
                                    keep_new = false;
                                }
                            }
                            ectx.has_checkpoint = false;
                            if (keep_new && er <= 0) keep_new = false;
                        }
                    }
                    if (keep_new) {
                        lm = std::move(new_lm);  // old module destroyed (frees its pages; no active guard)
                        std::printf("ember live: reloaded (epoch %llu)\n",
                                    (unsigned long long)lm->domain.epoch());
                    } else {
                        std::printf("ember live: reloaded module @entry returned <= 0; keeping old module\n");
                    }
                } else {
                    std::fprintf(stderr, "ember live: recompile failed (%s); keeping old module\n", rerr.c_str());
                }
            }
        }

        // ---- keybind (non-interactive: --tick-count auto-stops above) ----
        if (tick_max <= 0 && _kbhit()) { int c = _getch(); if (c == 'q' || c == 'Q') stopped = true; }
        std::this_thread::sleep_for(std::chrono::milliseconds(tick_interval_ms > 0 ? tick_interval_ms : 16));
    }
    std::printf("ember live: stopped after %llu ticks\n", (unsigned long long)tick_count);
    return exit_code;
}

static int cli_main(int argc, char** argv);

// RC54: the whole CLI (compile, every host -> script call, `ember test`'s
// forked children) runs on one big-stack thread, so the 512-call depth limit
// is backed by real stack at the worst-case frame size and every thread-
// affine runtime piece (GC heap, coroutine owner, fibers) sees one thread.
// ---- emit-wasm: compile a script ahead of time to one WebAssembly module (docs/planning/plan_WASM_BACKEND.md section 3) ----
//   ember_cli emit-wasm <script.ember> <out.wasm> [--profile script|audio] [--passes default|none|LIST]
//                       [--export NAME]... [--print-sites] [--print-imports] [--max-call-depth N]
// Exit codes: 0 written, 2 usage, 3 compile error or refusal (every reason is printed; no file is written).
static int cli_emit_wasm(int argc, char** argv) {
    std::string in_path, out_path;
    ember::WasmBuildInput bi;
    bool print_sites = false, print_imports = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto need = [&](const char* what) -> const char* {
            if (++i >= argc) { std::fprintf(stderr, "ember: emit-wasm: %s needs a value\n", what); return nullptr; }
            return argv[i];
        };
        if (a == "--profile") {
            const char* v = need("--profile"); if (!v) return 2;
            if (std::string(v) == "script") bi.profile = ember::WasmEmitOptions::Profile::Script;
            else if (std::string(v) == "audio") bi.profile = ember::WasmEmitOptions::Profile::Audio;
            else { std::fprintf(stderr, "ember: emit-wasm: --profile is script or audio\n"); return 2; }
        } else if (a == "--passes") { const char* v = need("--passes"); if (!v) return 2; bi.passes = v; }
        else if (a == "--export") { const char* v = need("--export"); if (!v) return 2; bi.exports.push_back(v); }
        else if (a == "--max-call-depth") { const char* v = need("--max-call-depth"); if (!v) return 2; bi.max_call_depth = std::atoi(v); }
        else if (a == "--print-sites") print_sites = true;
        else if (a == "--print-imports") print_imports = true;
        else if (a == "--no-depth-elision") bi.depth_elision = false;
        else if (!a.empty() && a[0] != '-' && in_path.empty()) in_path = a;
        else if (!a.empty() && a[0] != '-' && out_path.empty()) out_path = a;
        else { std::fprintf(stderr, "ember: emit-wasm: unknown argument '%s'\n", a.c_str()); return 2; }
    }
    if (in_path.empty() || out_path.empty()) {
        std::fprintf(stderr, "usage: ember_cli emit-wasm <script.ember> <out.wasm> [--profile script|audio] [--passes default|none|LIST]\n"
                             "                           [--export NAME]... [--print-sites] [--print-imports]\n");
        return 2;
    }
    {
        std::ifstream f(in_path, std::ios::binary);
        if (!f) { std::fprintf(stderr, "ember: emit-wasm: cannot read %s\n", in_path.c_str()); return 3; }
        std::stringstream ss; ss << f.rdbuf();
        bi.source = ss.str();
        bi.path = in_path;
    }
    ember::WasmBuildOutput bo;
    ember::build_wasm_module(bi, bo);
    if (!bo.error.empty()) { std::fprintf(stderr, "ember: emit-wasm: %s\n", bo.error.c_str()); return 3; }
    if (!bo.emit.ok()) {
        std::fprintf(stderr, "ember: emit-wasm: refused, %zu reason(s):\n", bo.emit.refusals.size());
        for (const auto& r : bo.emit.refusals) std::fprintf(stderr, "  %s\n", r.c_str());
        return 3;
    }
    std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
    if (!out) { std::fprintf(stderr, "ember: emit-wasm: cannot write %s\n", out_path.c_str()); return 3; }
    out.write(reinterpret_cast<const char*>(bo.emit.bytes.data()), std::streamsize(bo.emit.bytes.size()));
    out.close();
    if (!out) { std::fprintf(stderr, "ember: emit-wasm: write failed for %s\n", out_path.c_str()); return 3; }
    std::fprintf(stderr, "ember: emit-wasm: wrote %s (%zu bytes, %zu functions, %u memory page(s), %zu import(s))\n", out_path.c_str(),
                 bo.emit.bytes.size(), bo.entry_names.size(), bo.emit.memory_pages, bo.emit.imports.size());
    if (print_imports) for (const auto& n : bo.emit.imports) std::printf("import %s\n", n.c_str());
    if (print_sites)
        for (size_t i = 0; i < bo.emit.sites.size(); ++i) {
            const auto& st = bo.emit.sites[i];
            std::printf("site %zu reason=%u fn=%s line=%u col=%u detail=%s\n", i + 1, unsigned(st.reason), st.fn.c_str(), st.line, st.col, st.detail.c_str());
        }
    return 0;
}

static int cli_main(int argc, char** argv);

int main(int argc, char** argv) {
    int rc = 2;
    cli_run_on_big_stack([&]() { rc = cli_main(argc, argv); });
    return rc;
}

static int cli_main(int argc, char** argv) {
    using namespace ember;

    // F101: the RSS failsafe bounds GROWTH since a baseline taken at the
    // first check. Pin the baseline at process start (re-setting the current
    // limit re-baselines), so the bound is "growth since ember_cli started"
    // and not "since whichever check happened to run first" (a lone
    // pre-flight check, e.g. --load-em's, would otherwise only record it).
    safety::set_memory_limit_kb(safety::memory_limit_kb());

    // The bundler owns its argument grammar. Dispatch before the general CLI
    // parser so its positional output and --stub/--permissions options are not
    // reimplemented here. argv[0] becomes "bundle", matching a normal main().
    if (argc > 1 && std::string(argv[1]) == "bundle")
        return ember_bundle::command(argc - 1, argv + 1);
    if (argc > 1 && std::string(argv[1]) == "emit-wasm")
        return cli_emit_wasm(argc - 1, argv + 1);

    // ---- arg parse ----
    std::string action;
    std::string file;
    std::string fn_name = "main";
    bool fn_explicit = false;    // --fn was given (vs the "main" default)
    bool dump = false;
    std::string emit_em_path;   // v0.5: --emit-em <out> pre-compiles to a .em bundle
    std::string load_em_path;
    std::string passes_spec;     // Stage C: --passes <spec> run IR optimization passes
    std::string jit_level;       // --jit-level <0|1|2|WORDS>: the ThinIR backend at that code generation level (EMBER_JIT_LEVEL is the default)
    std::string backend;         // --backend <jit|interp> (EMBER_BACKEND overrides default; EMBER_NO_JIT defaults to interp)
    std::string profile;         // Red 8: --profile <name> (alias --pass-profile)
    uint64_t pass_seed = 0;      // Red 8: --pass-seed <u64> fixed root seed
    bool seed_set = false;       // Red 8: --pass-seed was given (requires --profile, F140)
    bool tick_mode = false;     // v0.6: --tick runs @on_tick fns on a thread until a keybind
    int tick_interval_ms = 16;  // v0.6: --tick-interval (default ~60fps)
    int tick_max = 0;           // v0.6: --tick-count N auto-stop after N ticks (0 = until keybind; for tests/non-interactive)
    bool bench_mode = false;    // Family A: `ember bench` — microbenchmark the entry fn
    int bench_iters = 20;       // --iters N (measured iterations)
    int bench_warmup = 5;       // --warmup N (untimed warmup iterations)
    bool ffi_mode = false;      // --ffi: grant PERM_FFI to sema so I/O natives (print/file/path) are callable
    bool allow_io_mode = false; // --allow-io: deprecated alias of --ffi (warns on call_raw/make_executable)
    bool allow_native_code = false; // --allow-native-code: grant PERM_NATIVE_CODE only
    bool gc_env = false;        // --gc-env: allocate lambda envs on the tracing GC heap (#20)
    bool natives_md = false;
    bool natives_json = false;
    bool natives_internal = false;
    bool strict_globals = false; // --strict-globals: a non-foldable global initializer is an error
    bool debug = false;          // --debug: checked (trapping) signed arithmetic
    bool opt_level_set = false;  // -O0 / -O1 / -O2 speed-only preset
    bool passes_explicit = false;
    std::string opt_passes_csv;
    std::string test_dir;        // Family A: `ember test [dir]` (default tests/lang)
    bool in_process = false;     // Family A: `ember test --in-process` (debug: no fork-per-file)
    bool strict_expect = false;  // `ember test --strict-expect`: judge the full entry value (F160)
    bool trust_test_flags = false;  // `ember test --trust-test-flags`: honour `// flags: --ffi` (RV16)
    int poll_ms = 500;           // Family C: `ember live` file-content poll interval (default 500ms)
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--fn") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --fn needs a name\n"); return 2; }
            fn_name = argv[i];
            fn_explicit = true;
        } else if (a == "--dump") {
            dump = true;
        } else if (a == "--budget" || a.rfind("--budget=", 0) == 0 ||
                   a == "--max-depth" || a.rfind("--max-depth=", 0) == 0) {
            const bool is_budget = a.rfind("--budget", 0) == 0;
            const char* nm = is_budget ? "--budget" : "--max-depth";
            std::string v;
            if (a == nm) {
                if (++i >= argc) { std::fprintf(stderr, "ember: %s needs a number (K/M/G suffixes allowed)\n", nm); return 2; }
                v = argv[i];
            } else v = a.substr(std::strlen(nm) + 1);
            uint64_t n = 0;
            if (!parse_mem_size(v, &n)) { std::fprintf(stderr, "ember: %s: bad number '%s'\n", nm, v.c_str()); return 2; }
            if (is_budget) g_cli_call_budget = (n == 0 || n > uint64_t(INT64_MAX)) ? INT64_MAX : int64_t(n);
            else if (n < 1 || n > uint64_t(kCliMaxCallDepth)) {
                std::fprintf(stderr, "ember: --max-depth must be in 1..%d\n", int(kCliMaxCallDepth)); return 2;
            } else g_cli_max_depth = int32_t(n);
        } else if (a == "--mem-limit" || a.rfind("--mem-limit=", 0) == 0) {
            // GA-SAFE-03: per-context extension-store byte quota (SIZE: bytes
            // with K/M/G suffixes; 0 = unlimited).
            std::string v;
            if (a == "--mem-limit") {
                if (++i >= argc) { std::fprintf(stderr, "ember: --mem-limit needs a SIZE (bytes, K/M/G suffixes; 0 = unlimited)\n"); return 2; }
                v = argv[i];
            } else v = a.substr(12);
            uint64_t ml = 0;
            if (!parse_mem_size(v, &ml)) {
                std::fprintf(stderr, "ember: --mem-limit: bad SIZE '%s' (bytes, K/M/G suffixes; 0 = unlimited)\n", v.c_str());
                return 2;
            }
            g_cli_mem_limit_set = true;
            g_cli_mem_limit = ml;
        } else if (a == "--jit-level") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --jit-level needs a level\n"); return 2; }
            jit_level = argv[i];
        } else if (a == "--backend" || a.rfind("--backend=", 0) == 0) {
            if (a == "--backend") {
                if (++i >= argc) { std::fprintf(stderr, "ember: --backend needs jit or interp\n"); return 2; }
                backend = argv[i];
            } else backend = a.substr(10);
        } else if (a == "--passes") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --passes needs a spec (e.g. constprop,cse,dce)\n"); return 2; }
            passes_spec = argv[i];
            passes_explicit = true;
        } else if (a == "-O0" || a == "-O1" || a == "-O2") {
            ember::OptLevel ol = ember::OptLevel::O0;
            ember::parse_opt_level(a.c_str(), ol);
            opt_passes_csv = ember::opt_level_spec(ol).passes_csv;
            opt_level_set = true;
        } else if (a == "--profile" || a == "--pass-profile") {
            // Red 8: ordinary pipeline profile (light/balanced/heavy).
            // --pass-profile is a documented alias. Missing value -> exit 2;
            // an unknown value is rejected later (run_ember_file resolves it
            // against the built-in registry).
            if (++i >= argc) {
                std::fprintf(stderr, "ember: %s needs a profile name (light, balanced, or heavy)\n",
                             a.c_str());
                return 2;
            }
            profile = argv[i];
        } else if (a == "--pass-seed") {
            // Red 8: fixed 64-bit root seed for the profile's configured obf
            // factories. Decimal or 0x-prefixed hex; 0 and UINT64_MAX accepted;
            // malformed/overflow/sign rejected with a structured diagnostic.
            if (++i >= argc) {
                std::fprintf(stderr, "ember: --pass-seed needs a value (decimal or 0x-hex u64)\n");
                return 2;
            }
            std::string seed_err;
            if (!parse_pass_seed(argv[i], &pass_seed, &seed_err)) {
                std::fprintf(stderr, "ember: --pass-seed: %s\n", seed_err.c_str());
                return 2;
            }
            seed_set = true;
        } else if (a == "--emit-em") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --emit-em needs a path\n"); return 2; }
            emit_em_path = argv[i];
        } else if (a == "--strict-globals") {
            // GA-SAFE-02: a non-const global initializer that cannot be folded
            // at load (a call, another mutable global) is a sema error instead
            // of a warning (it starts at zero/null either way).
            strict_globals = true;
        } else if (a == "--debug") {
            // Debug build: signed + - * neg ++ -- += -= *= trap IntegerOverflow.
            debug = true;
        } else if (a == "--gc-env") {
            // #20: allocate lambda closure envs on the tracing GC heap
            // (ext_gc) instead of as stack-frame temps, so lambdas can outlive
            // their creating frame. Off by default (the lang suite + opt gate
            // use the stack-env path). The gc natives are always registered;
            // this flag only flips the codegen backend.
            gc_env = true;
        } else if (a == "--load-em") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --load-em needs a path\n"); return 2; }
            load_em_path = argv[i];
        } else if (a == "--tick") {
            tick_mode = true;
        } else if (a == "--tick-interval") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --tick-interval needs ms\n"); return 2; }
            tick_interval_ms = std::atoi(argv[i]);
            if (tick_interval_ms <= 0) tick_interval_ms = 16;
        } else if (a == "--tick-count") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --tick-count needs N\n"); return 2; }
            tick_max = std::atoi(argv[i]);
        } else if (a == "--poll-ms") {
            // Family C: `ember live` file-content poll interval. Smaller = more
            // responsive reload (tests use a small value); default 500ms. The poll
            // compares file content (mtime is unreliable on Windows for short gaps).
            if (++i >= argc) { std::fprintf(stderr, "ember: --poll-ms needs MS\n"); return 2; }
            poll_ms = std::atoi(argv[i]); if (poll_ms < 0) poll_ms = 500;
        } else if (a == "--iters") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --iters needs N\n"); return 2; }
            bench_iters = std::atoi(argv[i]); if (bench_iters < 1) bench_iters = 20;
        } else if (a == "--warmup") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --warmup needs N\n"); return 2; }
            bench_warmup = std::atoi(argv[i]); if (bench_warmup < 0) bench_warmup = 0;
        } else if (a == "--ffi") {
            // Grant PERM_FFI to sema so the gated ext_io natives (read_line/
            // file_read_bytes/path_*/dir_*/exec/spawn) and ext_call_raw
            // registered in register_standard_bindings are callable.
            // (print/println/print_i64/print_f64 use console_free = true.)
            // Without a grant flag, sema is called with 0 and privileged call
            // sites are rejected at compile time (security by default).
            ffi_mode = true;
        } else if (a == "--allow-io") {
            // Deprecated alias of --ffi: still grants PERM_FFI for now, but
            // warns on stderr if the script calls call_raw / make_executable.
            allow_io_mode = true;
        } else if (a == "--allow-native-code") {
            // Grant only PERM_NATIVE_CODE (call_raw / make_executable) without
            // granting file, folder, process, or stdin permissions.
            allow_native_code = true;
        } else if (a == "--allow-unsigned-em") {
            // D1(d): load unsigned v5/v6 IR modules. Off by default: the
            // loader's check of the IR is no proof of memory safety.
            g_em_policy.allow_unsigned = true;
        } else if (a == "--allow-raw-em") {
            // F90/F117: load RAW native code (v1-v4, v5 is_ir=0). Implies --allow-unsigned-em because raw
            // native code is strictly more privileged than unsigned IR.
            g_em_policy.allow_raw = true;
            g_em_policy.allow_unsigned = true;
        } else if (a == "--module-path") {
            // Search dir for bare-name `link "foo";` (<dir>/foo.em); repeatable.
            if (++i >= argc) { std::fprintf(stderr, "ember: --module-path needs a directory\n"); return 2; }
            g_module_paths.add_module_path(argv[i]);
        } else if (a == "--link-any-path") {
            // Let a script's `link` path leave the script's directory tree.
            g_em_policy.link_any_path = true;
        } else if (a == "--deny-raw-em") {
            // Raw native code stays out of --load-em and pipe .em modules,
            // also under --allow-raw-em.
            g_em_policy.deny_raw_operator = true;
        } else if (a == "--strict-expect") {
            // `ember test`: a Run test passes only if the entry's FULL return
            // value equals `expect: N` (default: the exit code, N mod 256 on
            // POSIX, with a `# note:` for a modulo-only match).
            strict_expect = true;
        } else if (a == "--trust-test-flags") {
            // `ember test`: the operator trusts the directory, so a file's
            // permission-widening `// flags: --ffi` header is honoured
            // (RV16). Without it such a file fails and is not run.
            trust_test_flags = true;
        } else if (a == "--shard" && i + 1 < argc) {
            if (!parse_test_shard(argv[++i])) { std::fprintf(stderr, "ember: --shard wants K/N with 1 <= K <= N\n"); return 2; }
        } else if (a == "--in-process") {
            // `ember test` debug: run every file in ONE process instead of
            // forking a child per file. The default (no flag) forks so each
            // test inherits pristine parent state — fixes a cross-test SegFault
            // on macOS where a coroutine test hit a dangling pointer leaked by
            // an earlier test. Windows has no fork() so it is always in-process.
            in_process = true;
        } else if (a == "--diag-format") {
            if (++i >= argc) { std::fprintf(stderr, "ember: --diag-format needs human, json, or tsv\n"); return 2; }
            if (!ember::diag::parse_format(argv[i], g_cli_diag_format)) {
                std::fprintf(stderr, "ember: unknown --diag-format '%s' (expected human, json, or tsv)\n", argv[i]);
                return 2;
            }
        } else if (a == "--md") {
            natives_md = true;
        } else if (a == "--json") {
            natives_json = true;
        } else if (a == "--include-internal") {
            natives_internal = true;
        } else if (a == "-h" || a == "--help") {
            usage(stdout); return 0;
        } else if (a.size() > 0 && a[0] == '-') {
            std::fprintf(stderr, "ember: unknown option '%s'\n", a.c_str()); return 2;
        } else if (action.empty()) {
            action = a;                 // first positional = action ("run"/"emit-em"/"bench"/"test")
        } else if (action == "test" && test_dir.empty()) {
            test_dir = a;               // `ember test <dir>` — optional directory positional
        } else if (action == "pipe" && file.empty()) {
            file = a;                   // `ember pipe <config>` — config path positional
        } else if (action == "live" && file.empty()) {
            file = a;                   // `ember live <file.ember>` — script path positional
        } else if (file.empty()) {
            file = a;                    // second positional = input path
        } else if (action == "emit-em" && emit_em_path.empty()) {
            emit_em_path = a;            // third positional = required output path
        } else {
            std::fprintf(stderr, "ember: unexpected argument '%s'\n", a.c_str()); return 2;
        }
    }
    if (opt_level_set) {
        if (passes_explicit || !profile.empty()) {
            std::fprintf(stderr, "ember: -O0/-O1/-O2 cannot be combined with --passes or --profile\n");
            return 2;
        }
        passes_spec = opt_passes_csv;
    }
    // F140: the seed only configures a --profile's obfuscation factories; with
    // bare --passes it was accepted and silently ignored (every seed produced
    // byte-identical output). Reject the combination instead.
    if (seed_set && profile.empty()) {
        std::fprintf(stderr, "ember: --pass-seed requires --profile (the seed configures the "
                             "profile's obfuscation factories; bare --passes uses fixed defaults)\n");
        return 2;
    }
    g_cli_jit_level = jit_level;
    if (g_cli_jit_level.empty())
        if (const char* env = std::getenv("EMBER_JIT_LEVEL")) g_cli_jit_level = env;
    g_cli_backend = backend;
    if (g_cli_backend.empty()) {
        if (const char* env = std::getenv("EMBER_BACKEND")) g_cli_backend = env;
    }
    if (g_cli_backend.empty()) {
#if defined(EMBER_NO_JIT) || defined(EMBER_WASM_INTERP)
        g_cli_backend = "interp";
#else
        g_cli_backend = "jit";
#endif
    }
    if (g_cli_backend != "jit" && g_cli_backend != "interp") {
        std::fprintf(stderr, "ember: --backend must be 'jit' or 'interp' (got '%s')\n", g_cli_backend.c_str());
        return 2;
    }
#if defined(EMBER_NO_JIT) || defined(EMBER_WASM_INTERP)
    if (g_cli_backend == "jit") {
        std::fprintf(stderr, "ember: --backend jit is unavailable in this EMBER_NO_JIT build (use --backend interp)\n");
        return 2;
    }
#endif
    if (action == "test") {
        // EMBER_TEST_SHARD=K/N is the same as --shard K/N (CI sets it for the ctest ember_test_cli, whose command line is fixed in CMakeLists.txt).
        if (g_test_shard_n == 1) {
            if (const char* env = std::getenv("EMBER_TEST_SHARD")) {
                if (*env && !parse_test_shard(env)) { std::fprintf(stderr, "ember: EMBER_TEST_SHARD wants K/N with 1 <= K <= N\n"); return 2; }
            }
        }
        return run_test_command(test_dir.empty() ? "tests/lang" : test_dir, in_process,
                                strict_expect, trust_test_flags, debug);
    }
    if (action == "pipe") {
        // `ember pipe <config>` — dataflow pipeline runner (Family C).
        if (file.empty()) { std::fprintf(stderr, "ember: pipe needs <config>\n"); usage(stderr); return 2; }
        g_cli_debug = debug;
        return run_pipe_command(file);
    }
    if (action == "live") {
        // `ember live <file.ember>` — live-coding/reload runner (Family C).
        // --tick is implied; --tick-count/--tick-interval/--poll-ms apply.
        if (file.empty()) { std::fprintf(stderr, "ember: live needs <file.ember>\n"); usage(stderr); return 2; }
        g_cli_debug = debug;
        return run_live_command(file, tick_interval_ms, tick_max, poll_ms);
    }
    if (action == "natives") {
        if (natives_md && natives_json) {
            std::fprintf(stderr, "ember: natives accepts at most one of --md or --json\n");
            return 2;
        }
        std::unordered_map<std::string, ember::NativeSig> natives;
        register_standard_bindings(natives);
        const std::string out = natives_json
            ? ember::native_docs::render_json(natives, nullptr, natives_internal)
            : ember::native_docs::render_markdown(natives, nullptr, natives_internal);
        std::fwrite(out.data(), 1, out.size(), stdout);
        return 0;
    }
    if (natives_md || natives_json || natives_internal) {
        std::fprintf(stderr, "ember: --md, --json, and --include-internal are only valid with `ember natives`\n");
        return 2;
    }
    if (action != "run" && action != "emit-em" && action != "bench") { usage(stderr); return 2; }
    if (action == "bench") { bench_mode = true; tick_mode = false; }
    if (file.empty() && load_em_path.empty()) { std::fprintf(stderr, "ember: missing <input.ember>\n"); usage(stderr); return 2; }
    if (action == "emit-em" && emit_em_path.empty()) {
        std::fprintf(stderr, "ember: emit-em needs <output.em>\n"); usage(stderr); return 2;
    }
    if (!load_em_path.empty()) {
        std::unordered_map<std::string, NativeSig> load_natives;
        register_standard_bindings(load_natives);
        uint32_t load_perms = ((ffi_mode || allow_io_mode) ? PERM_FFI : 0u) |
                              (allow_native_code ? PERM_NATIVE_CODE : 0u);
        EmLoadPolicy em_policy = cli_em_policy(load_perms, g_em_policy.allow_raw && !g_em_policy.deny_raw_operator, debug);
        if (g_cli_backend == "interp") {
            LoadedPortableModule loaded; std::string lerr;
            if (!load_em_file_portable(load_em_path.c_str(), loaded, &lerr, nullptr, &load_natives, nullptr, &em_policy)) {
                if (!report_em_refusal(load_em_path, lerr))
                    std::fprintf(stderr, "ember: load failed: %s\n", lerr.c_str());
                return 2;
            }
            bool named = false; uint32_t named_slot = EM_NO_ENTRY;
            for (const auto& item : loaded.name_table)
                if (item.first == fn_name) { named = true; named_slot = item.second; break; }
            const ThinFunction* entry_fn = nullptr;
            uint32_t selected_slot = EM_NO_ENTRY;
            std::string entry_label = fn_name;
            if (named) {
                if (loaded.is_coroutine_body(named_slot)) {
                    std::fprintf(stderr, "ember: loaded entry '%s' cannot be called by the host: it is a coroutine "
                                 "body (it yields; start it with coroutine_start)\n", fn_name.c_str());
                    return 2;
                }
                if (loaded.is_lambda_body(named_slot)) {
                    std::fprintf(stderr, "ember: loaded entry '%s' cannot be called by the host: it is a lambda "
                                 "body (not a host entry; it reads its first argument as a capture environment)\n",
                                 fn_name.c_str());
                    return 2;
                }
                entry_fn = loaded.entry_fn_by_name(fn_name.c_str());
                selected_slot = named_slot;
                if (!entry_fn) { std::fprintf(stderr, "ember: loaded entry '%s' not found\n", fn_name.c_str()); return 2; }
            } else if (fn_explicit) {
                std::fprintf(stderr, "ember: loaded entry '%s' not found\n", fn_name.c_str()); return 2;
            } else {
                selected_slot = loaded.entry_slot;
                entry_label = "<recorded entry slot " + std::to_string(selected_slot) + ">";
                if (selected_slot != EM_NO_ENTRY && loaded.is_coroutine_body(selected_slot)) {
                    std::fprintf(stderr, "ember: loaded entry '%s' cannot be called by the host: it is a coroutine "
                                 "body (it yields; start it with coroutine_start)\n", entry_label.c_str());
                    return 2;
                }
                if (selected_slot != EM_NO_ENTRY && loaded.is_lambda_body(selected_slot)) {
                    std::fprintf(stderr, "ember: loaded entry '%s' cannot be called by the host: it is a lambda "
                                 "body (not a host entry; it reads its first argument as a capture environment)\n",
                                 entry_label.c_str());
                    return 2;
                }
                entry_fn = loaded.entry_fn();
                if (!entry_fn) {
                    std::fprintf(stderr, "ember: loaded entry '%s' not found (and no usable recorded entry slot)\n",
                                 fn_name.c_str());
                    return 2;
                }
            }
            if (selected_slot >= loaded.signatures_by_slot.size()) {
                std::fprintf(stderr, "ember: loaded entry '%s' has no recorded signature; refusing to call it\n",
                             entry_label.c_str());
                return 2;
            }
            const EmSignature& sig = loaded.signatures_by_slot[selected_slot];
            std::string why;
            if (!host_signature_ok(sig.params, sig.ret, HostThunk::Void, &why)) {
                std::fprintf(stderr, "ember: loaded entry '%s' cannot be called by the host: %s\n",
                             entry_label.c_str(), why.c_str());
                return 2;
            }
            const bool is_void = sig.ret.is_void();
            CodeGenCtx ictx;
            loaded.fill_interp_ctx(ictx, &load_natives);
            ember::context_t ectx;
            ectx.budget_remaining = g_cli_call_budget;
            ectx.max_call_depth = cli_stack_depth_limit();
            CliGcMeterScope gc_meter(&ectx);
            safety::check_memory_limit();
            bool trapped = false;
            int64_t result = interpret_thin_i64_safe(*entry_fn, loaded.dispatch, ictx, &ectx,
                                                     nullptr, 0, &trapped);
            const bool pending_after = ectx.pending_trap != ember::TrapReason::None;
            if (trapped || pending_after) {
                const ember::TrapReason r = ember::effective_trap(ectx);
                const ember::TrapLocation loc = ember::effective_trap_loc(ectx);
                std::fprintf(stderr, "ember: loaded .em trapped: %s%s\n",
                             cli_loc_detail(ember::effective_trap_detail(ectx), r, loc).c_str(),
                             cli_trap_hint(r));
                cli_print_callers(loc);
                return 70;
            }
            return is_void ? 0 : int(result);
        }
        LoadedModule loaded; std::string lerr;
        // Operator-chosen artifact: raw native .em stays the back-compat
        // opt-in (emit-em may write raw code, RC68) unless --deny-raw-em (F117).
        if(!load_em_file(load_em_path.c_str(),loaded,&lerr,nullptr,&load_natives,nullptr,&em_policy)){if(!report_em_refusal(load_em_path,lerr))std::fprintf(stderr,"ember: load failed: %s\n",lerr.c_str());return 2;}
        // Entry selection (K5 / RC59). The pointer that is CALLED and the slot
        // whose recorded signature is CHECKED come from one decision:
        //  - fn_name is in the export table: that row decides both (the first
        //    row, as entry_by_name). A coroutine body (or any row the loader
        //    will not hand out as a host entry) is refused - never replaced
        //    by the recorded entry slot. (The fallback used to call entry()
        //    while still checking the NAMED row: a yielding `main` plus a
        //    header entry_slot naming `fn foo() -> P` ran foo unchecked.)
        //  - an explicit --fn that is not exported is an error (K5-09: it
        //    used to fall back silently, so `--fn typo` ran something else);
        //  - only the default "main", when the module does not export it,
        //    falls back to the recorded entry slot, checking THAT slot.
        bool named=false; uint32_t named_slot=EM_NO_ENTRY;
        for(const auto& item:loaded.name_table)if(item.first==fn_name){named=true;named_slot=item.second;break;}
        void* entry=nullptr;
        uint32_t selected_slot=EM_NO_ENTRY;
        std::string entry_label=fn_name;
        if(named){
            if(loaded.is_coroutine_body(named_slot)){
                std::fprintf(stderr,"ember: loaded entry '%s' cannot be called by the host: it is a coroutine "
                             "body (it yields; start it with coroutine_start)\n",fn_name.c_str());
                return 2;
            }
            // CX-26: a lambda body is refused the same way (entry_by_name
            // hands it out as nullptr); say why instead of "not found".
            if(loaded.is_lambda_body(named_slot)){
                std::fprintf(stderr,"ember: loaded entry '%s' cannot be called by the host: it is a lambda "
                             "body (not a host entry; it reads its first argument as a capture environment)\n",
                             fn_name.c_str());
                return 2;
            }
            entry=loaded.entry_by_name(fn_name.c_str());
            selected_slot=named_slot;
            if(!entry){std::fprintf(stderr,"ember: loaded entry '%s' not found\n",fn_name.c_str());return 2;}
        }else if(fn_explicit){
            std::fprintf(stderr,"ember: loaded entry '%s' not found\n",fn_name.c_str());return 2;
        }else{
            selected_slot=loaded.entry_slot;
            entry_label="<recorded entry slot "+std::to_string(selected_slot)+">";
            if(selected_slot!=EM_NO_ENTRY&&loaded.is_coroutine_body(selected_slot)){
                std::fprintf(stderr,"ember: loaded entry '%s' cannot be called by the host: it is a coroutine "
                             "body (it yields; start it with coroutine_start)\n",entry_label.c_str());
                return 2;
            }
            if(selected_slot!=EM_NO_ENTRY&&loaded.is_lambda_body(selected_slot)){
                std::fprintf(stderr,"ember: loaded entry '%s' cannot be called by the host: it is a lambda "
                             "body (not a host entry; it reads its first argument as a capture environment)\n",
                             entry_label.c_str());
                return 2;
            }
            entry=loaded.entry();
            if(!entry){std::fprintf(stderr,"ember: loaded entry '%s' not found (and no usable recorded entry slot)\n",
                                    fn_name.c_str());return 2;}
        }
        // K5 (F120): the entry is called through ember_call_void, which
        // leaves context_t* (and the entry address) in the argument registers,
        // so the RECORDED signature of the selected slot must be exactly
        // fn() -> void|int|bool. A module that records no signature for the
        // slot (v1) is refused rather than guessed at.
        if (selected_slot >= loaded.signatures_by_slot.size()) {
            std::fprintf(stderr, "ember: loaded entry '%s' has no recorded signature; refusing to call it\n",
                         entry_label.c_str());
            return 2;
        }
        {
            const EmSignature& sig = loaded.signatures_by_slot[selected_slot];
            std::string why;
            if (!host_signature_ok(sig.params, sig.ret, HostThunk::Void, &why)) {
                std::fprintf(stderr, "ember: loaded entry '%s' cannot be called by the host: %s\n",
                             entry_label.c_str(), why.c_str());
                return 2;
            }
        }
        const bool is_void = loaded.signatures_by_slot[selected_slot].ret.is_void();
        // Execution context: the entry runs through the context-aware thunk
        // with a finite budget + depth limit. What that buys depends on the
        // module:
        //  - re-emitted v5/v6 IR is loaded with context-register guards that
        //    trap through ember_cli_trap (cli_em_policy, F124): a runaway
        //    loop/recursion or bounds/div trap returns here -> exit 70;
        //  - CLI emit-em output is v5 IR (RC68) and gets exactly that; a
        //    function it had to write as raw code (F118) carries context-
        //    register budget/depth guards, so a runaway loop or recursion is
        //    STOPPED, but it has no trap stub baked in: a guard (or bounds/
        //    div) trap executes udf/ud2 and this process dies with SIGILL;
        //  - an older/third-party raw .em built without context-register
        //    guards runs unbounded (raw code needs the back-compat opt-in;
        //    --deny-raw-em refuses it).
        // The RSS failsafe (safety::check_memory_limit) is a pre-flight check.
        ember::context_t ectx;
        ectx.budget_remaining = g_cli_call_budget;
        ectx.max_call_depth = cli_stack_depth_limit();
        CliGcMeterScope gc_meter(&ectx);   // RV-runtime-10: metered, never attached (.em envs stay pinned)
        ectx.has_checkpoint = true;
        if (EMBER_SETJMP(ectx.checkpoint)) {
            // Arrived via a trap longjmp — recoverable exit.
            ectx.has_checkpoint = false;
            const ember::TrapReason r = ember::effective_trap(ectx);
            const ember::TrapLocation loc = ember::effective_trap_loc(ectx);
            std::fprintf(stderr, "ember: loaded .em trapped: %s%s\n",
                         cli_loc_detail(ember::effective_trap_detail(ectx), r, loc).c_str(),
                         cli_trap_hint(r));
            cli_print_callers(loc);
            return 70;
        }
        safety::check_memory_limit();  // pre-flight RSS check before executing the .em
        int64_t result = ember::ember_call_void(entry, &ectx);
        ectx.has_checkpoint = false;
        if (ectx.pending_trap != ember::TrapReason::None) {
            const ember::TrapReason r = ectx.pending_trap;
            const ember::TrapLocation loc = ember::effective_trap_loc(ectx);
            std::fprintf(stderr, "ember: loaded .em trapped: %s%s\n",
                         cli_loc_detail(ectx.pending_detail, r, loc).c_str(),
                         cli_trap_hint(r));
            cli_print_callers(loc);
            return 70;
        }
        return is_void ? 0 : int(result);
    }

    // ---- compile + run via the shared helper (extracted from main) ----
    // main() now just parses args + dispatches; the full
    // read→imports→lex→parse→sema→codegen→finalize→call→cleanup pipeline
    // lives in run_ember_file() above, shared by `run`/`bench`/`--emit-em`/
    // `--tick`/`test`.
    RunOptions opts;
    opts.fn_name = fn_name;
    opts.fn_explicit = fn_explicit;
    opts.dump = dump;
    opts.emit_em_path = emit_em_path;
    opts.passes_spec = passes_spec;
    opts.jit_level = g_cli_jit_level;
    opts.backend = g_cli_backend;
    opts.profile = profile;
    opts.pass_seed = pass_seed;
    opts.tick_mode = tick_mode;
    opts.tick_interval_ms = tick_interval_ms;
    opts.tick_max = tick_max;
    opts.bench_mode = bench_mode;
    opts.bench_iters = bench_iters;
    opts.bench_warmup = bench_warmup;
    opts.ffi_mode = ffi_mode;
    opts.allow_io_mode = allow_io_mode;
    opts.allow_native_code = allow_native_code;
    opts.gc_env = gc_env;
    opts.strict_globals = strict_globals;
    opts.debug = debug;
    opts.mem_limit_set = g_cli_mem_limit_set;
    opts.mem_limit = g_cli_mem_limit;

    RunResult result = run_ember_file(file, opts);
    return result.exit_code;
}
