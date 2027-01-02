# ember - canonical language build (RESTRUCTURE_PLAN.md Section 2).
#
# Defines the three ember libraries (ember, ember_frontend, ember_import) and
# the two .em/import round-trip test executables. Consumed by prism via
# add_subdirectory() - prism links ember/ember_frontend/ember_import and gets
# their PUBLIC include dirs (src/) transitively. The obfuscation features
# (string encryption, MBA, CPUID gate) are part of the language codegen and
# ship here; prism wires the host-side natives (__str_decrypt etc.).

cmake_minimum_required(VERSION 3.16)
# macOS: the oldest system the filter plugin promises to load on (its Info.plist says 11.0). Must come before project() so every
# target, including the libraries linked into the plugin, is built for it, not for the SDK of the machine that built it.
if(APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()
project(ember VERSION 1.0.0 LANGUAGES CXX)
# The vendored ed25519 (thirdparty/ed25519) is C99; enable the C language so
# CMake links it correctly (F2 .em content authentication). ember itself stays C++17.
enable_language(C)
# Enable the assembler so the Darwin ARM64 host->JIT thunks (.S) compile
# (plan_MACOS_ARM64.md Phase 4). Harmless on platforms that don't use it.
enable_language(ASM)
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    set(CMAKE_C_STANDARD 99)
    set(CMAKE_C_STANDARD_REQUIRED ON)
    set(CMAKE_C_EXTENSIONS OFF)
endif()

if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "MSVC x64 not yet supported; use MinGW")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ---- WASM W1: the Emscripten ThinIR-interpreter target (plan_WASM.md) ----
# When ON, the build targets WebAssembly via Emscripten (em++). The backend is
# the ThinIR INTERPRETER (src/thin_interp.cpp) — no JIT, no executable memory.
# The EMBER_WASM_INTERP macro is defined ONLY on the WASM targets (not global),
# so the native build is byte-identical (the #ifdef branches are inactive).
# Build: emcmake cmake -G Ninja -DCMAKE_CXX_COMPILER=em++ -DEMBER_WASM_INTERP=ON -B buildwasm ..
option(EMBER_WASM_INTERP "Build the WebAssembly ThinIR-interpreter target (Emscripten)" OFF)
# ---- iOS / No-JIT mode (GA-IOS-01) ----
# When ON, builds with EMBER_NO_JIT (no executable memory, no JIT thunks, no
# call_raw; interpreter execution). EMBER_TARGET_IOS or CMAKE_SYSTEM_NAME=iOS
# forces EMBER_NO_JIT ON; EMBER_WASM_INTERP also implies EMBER_NO_JIT.
option(EMBER_TARGET_IOS "Target iOS (forces EMBER_NO_JIT)" OFF)
option(EMBER_NO_JIT "Build without executable memory / JIT (interpreter only)" OFF)
if(EMBER_TARGET_IOS OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(EMBER_TARGET_IOS ON CACHE BOOL "Target iOS (forces EMBER_NO_JIT)" FORCE)
    set(EMBER_NO_JIT ON CACHE BOOL "Build without executable memory / JIT (interpreter only)" FORCE)
endif()
if(EMBER_WASM_INTERP)
    set(EMBER_NO_JIT ON)
endif()

# What code the native JIT writes for the console when nobody says otherwise (docs/planning/plan_ARM_SPEED.md section 4.1):
# 0 plain (today's code), 1 tidy, 2 lean. EMBER_JIT_LEVEL (the environment) and --jit-level beat it. It is 0; the programs
# handed out for handhelds are built with 2 (tools/build_handheld_runtime.sh, the PortMaster zip in release.yml; section 12 of the plan).
set(EMBER_JIT_LEVEL_DEFAULT 0 CACHE STRING "Default code generation level of the console JIT: 0, 1 or 2")
set_property(CACHE EMBER_JIT_LEVEL_DEFAULT PROPERTY STRINGS 0 1 2)
if(NOT EMBER_JIT_LEVEL_DEFAULT MATCHES "^[012]$")
    message(FATAL_ERROR "EMBER_JIT_LEVEL_DEFAULT must be 0, 1 or 2 (got '${EMBER_JIT_LEVEL_DEFAULT}')")
endif()

# Ember Pocket console (docs/planning/plan_RETRO_CONSOLE.md): exception model for every WASM TU.
#   js   = Emscripten JS exceptions (default; the existing build_wasm tree is unchanged)
#   wasm = native wasm exceptions (legacy proposal; ~4x faster interpreter; Chrome 95+/Firefox 100+/Safari 15.2+)
set(EMBER_WASM_EH "js" CACHE STRING "WASM exception handling: js or wasm")
set_property(CACHE EMBER_WASM_EH PROPERTY STRINGS js wasm)
option(EMBER_CONSOLE_WASM2JS "Build the console web module as pure JS (wasm2js); needs EMBER_WASM_EH=js" OFF)

# ---- Execution hosts (F190 / TC68 + Linux x86-64 SysV JIT) ----
# Scripts execute natively on Win64 x86-64, Apple ARM64 (AAPCS64), Linux x86-64
# (SysV AMD64 ThinIR-only), Linux AArch64 (AAPCS64 ThinIR-only), and WASM (ThinIR interpreter).
option(EMBER_AST_CAST_CHECK "Every ast_as<T*>() also asks dynamic_cast and aborts if the two answers differ (slow; src/ast_cast.hpp)" OFF)
if(EMBER_AST_CAST_CHECK)
    add_compile_definitions(EMBER_AST_CAST_CHECK=1)
endif()
option(EMBER_REQUIRE_JIT_HOST "Fail configuration on a host that cannot execute JIT code" OFF)

# ---- Apple AArch64 & Linux x86-64 target probes ----
# Target-probed via check_cxx_source_compiles so cross-compiles and multi-arch
# builds never misdetect based on CMAKE_SYSTEM_PROCESSOR alone.
set(EMBER_APPLE_ARM64 OFF)
if(APPLE AND NOT EMBER_WASM_INTERP)
    include(CheckCXXSourceCompiles)
    # Re-probe on every configure: check_cxx_source_compiles caches its
    # result, and a reconfigure with a different CMAKE_OSX_ARCHITECTURES /
    # -arch must not keep the old target's answer.
    unset(EMBER_TARGET_IS_AARCH64 CACHE)
    check_cxx_source_compiles("
#if !defined(__aarch64__)
#error \"not an AArch64 target\"
#endif
int main() { return 0; }" EMBER_TARGET_IS_AARCH64)
    if(EMBER_TARGET_IS_AARCH64)
        set(EMBER_APPLE_ARM64 ON)
    endif()
endif()

set(EMBER_LINUX_X64 OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT EMBER_WASM_INTERP)
    include(CheckCXXSourceCompiles)
    unset(EMBER_TARGET_IS_LINUX_X64 CACHE)
    check_cxx_source_compiles("
#if !defined(__linux__) || !defined(__x86_64__)
#error \"not a Linux x86-64 target\"
#endif
int main() { return 0; }" EMBER_TARGET_IS_LINUX_X64)
    if(EMBER_TARGET_IS_LINUX_X64)
        set(EMBER_LINUX_X64 ON)
    endif()
endif()

set(EMBER_LINUX_ARM64 OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT EMBER_WASM_INTERP)
    include(CheckCXXSourceCompiles)
    unset(EMBER_TARGET_IS_LINUX_ARM64 CACHE)
    check_cxx_source_compiles("
#if !defined(__linux__) || !defined(__aarch64__)
#error \"not a Linux AArch64 target\"
#endif
int main() { return 0; }" EMBER_TARGET_IS_LINUX_ARM64)
    if(EMBER_TARGET_IS_LINUX_ARM64)
        set(EMBER_LINUX_ARM64 ON)
    endif()
endif()

if(EMBER_REQUIRE_JIT_HOST AND NOT EMBER_NO_JIT AND NOT EMBER_WASM_INTERP AND NOT WIN32 AND NOT EMBER_APPLE_ARM64 AND NOT EMBER_LINUX_X64 AND NOT EMBER_LINUX_ARM64)
    message(FATAL_ERROR "ember: ${CMAKE_SYSTEM_NAME} (${CMAKE_SYSTEM_PROCESSOR}) is not a supported native JIT host")
endif()

if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
    # A program gets the same numbers on every machine, so no compiler may fuse a*b+c into one rounding, anywhere in the project. GCC does so
    # by default where the processor can (AArch64: it had fused the products of mat4 and quat, ext_mat.cpp and ext_quat.cpp); on x86-64 and in
    # WebAssembly nothing changes. tools/check_no_fma.sh proves it on the object files (console/linux/test_qemu_aarch64.sh).
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-ffp-contract=off>)
endif()

# ---- Binary hardening flags (compile-time security mitigations) ----
# Feature-detected so we only enable what the compiler supports.
include(CheckCXXCompilerFlag)
# Clang (incl. Apple clang on arm64) *accepts* target-inapplicable flags such as
# -fstack-clash-protection with only an "argument unused" warning, so a plain
# check_cxx_compiler_flag reports them as supported and every TU then warns.
# Promote that warning to an error for the probes so detection is accurate.
set(_ember_saved_required_flags "${CMAKE_REQUIRED_FLAGS}")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -Werror=unused-command-line-argument")
endif()
check_cxx_compiler_flag("-fstack-protector-strong" EMBER_HAS_STACK_PROTECTOR_STRONG)
check_cxx_compiler_flag("-fstack-clash-protection" EMBER_HAS_STACK_CLASH_PROTECTION)
check_cxx_compiler_flag("-fcf-protection" EMBER_HAS_CF_PROTECTION)
set(CMAKE_REQUIRED_FLAGS "${_ember_saved_required_flags}")
if(EMBER_HAS_STACK_PROTECTOR_STRONG)
    add_compile_options(-fstack-protector-strong)
endif()
# Not meaningful for wasm (linear-memory stack, no guard pages), and em++
# accepts the flag in the probe but warns on every TU.
if(EMBER_HAS_STACK_CLASH_PROTECTION AND NOT EMSCRIPTEN)
    add_compile_options(-fstack-clash-protection)
endif()
if(EMBER_HAS_CF_PROTECTION)
    if(EMBER_LINUX_X64)
        # Keep Intel CET IBT (endbr64) while disabling SHSTK (shadow stack) so
        # user-space coroutine stack switching and in-JIT Throw unwinding work
        # cleanly on CET-enabled Linux kernels.
        add_compile_options(-fcf-protection=branch)
    else()
        add_compile_options(-fcf-protection)
    endif()
endif()
# _FORTIFY_SOURCE requires optimization, so gate on Release/RelWithDebInfo
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
    check_cxx_compiler_flag("-D_FORTIFY_SOURCE=2" EMBER_HAS_FORTIFY_SOURCE)
    if(EMBER_HAS_FORTIFY_SOURCE)
        add_compile_options(-D_FORTIFY_SOURCE=2)
    endif()
endif()

# ---- libFuzzer instrumentation (declared BEFORE every library) ----
# The fuzz harnesses (tests/fuzz/, near the end of this file) are only useful
# if the code they drive is instrumented too: -fsanitize=fuzzer on the harness
# TU alone gives libFuzzer no coverage/CMP feedback from inside em_loader.cpp /
# thin_ir_ser.cpp / lexer.cpp / parser.cpp and no ASan checks there. So with
# ENABLE_FUZZERS every target in this build gets SanitizerCoverage (no libFuzzer
# main: fuzzer-no-link) + ASan + UBSan; the harness targets add -fsanitize=fuzzer
# on top for their link. Use a dedicated build directory for this, and point
# BOTH CMAKE_C_COMPILER and CMAKE_CXX_COMPILER at clang (the vendored ed25519
# sources are C; gcc rejects -fsanitize=fuzzer-no-link).
option(ENABLE_FUZZERS "Build libFuzzer harnesses (Linux, requires -fsanitize=fuzzer support)" OFF)
if(ENABLE_FUZZERS)
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-fsanitize=fuzzer-no-link,address,undefined;-fno-omit-frame-pointer>")
    add_link_options(-fsanitize=address,undefined)
    # The default build type is Release, whose flags end in -O3 -DNDEBUG and come before these options: an assert() would be compiled out of every fuzz build.
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-UNDEBUG>")
endif()

# ---- vendored Ed25519 (F2 .em content authentication, docs/spec/SPEC_AUDIT_2026-07-10.md F2) ----
# orlp/ed25519 (public domain, see thirdparty/ed25519/license.txt) — the small,
# portable Ed25519 implementation ember links for `.em` signature sign/verify.
# Compiled as C99 (the sources are C; g++ compiles them in C++ mode as .c via
# language-per-source). ED25519_NO_SEED excludes seed.c's CSPRNG (wincrypt on
# Windows — a platform coupling the audit asked ember to avoid for portability);
# the test harness uses a DETERMINISTIC 32-byte seed so a tamper test is
# reproducible, and production hosts that want a CSPRNG seed provide their own
# 32-byte seed to ember::ed25519::keypair_from_seed.
add_library(ember_ed25519 STATIC
    thirdparty/ed25519/fe.c
    thirdparty/ed25519/ge.c
    thirdparty/ed25519/sc.c
    thirdparty/ed25519/sha512.c
    thirdparty/ed25519/keypair.c
    thirdparty/ed25519/sign.c
    thirdparty/ed25519/verify.c
    thirdparty/ed25519/add_scalar.c
    thirdparty/ed25519/key_exchange.c
)
target_include_directories(ember_ed25519 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/ed25519)
target_compile_definitions(ember_ed25519 PUBLIC ED25519_NO_SEED)
if(NOT MSVC)
    target_compile_options(ember_ed25519 PRIVATE -Wno-sign-compare -Wno-unused-parameter -Wno-unused-variable -Wno-missing-field-initializers)
endif()
# Deliberate UBSan suppression for the vendored ref10 field arithmetic: its
# carry code left-shifts NEGATIVE limbs (`carry << 25`, fe.c / ge.c), which is
# undefined in C99 but compiles to the intended two's-complement shift on
# every supported compiler (ref10 / SUPERCOP rely on it, and C++20 / C23 define
# it). Under ENABLE_FUZZERS (UBSan halt_on_error) it aborted em_signed and
# em_redteam_audit on "left shift of negative value" before any ember code
# ran. Only the shift-base check is dropped, only for this target; ASan and
# the other UBSan checks stay on. Rewriting the vendored sources with
# multiplications is the alternative (thirdparty/ is kept verbatim upstream).
if(ENABLE_FUZZERS)
    target_compile_options(ember_ed25519 PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fno-sanitize=shift-base>")
endif()

# ---- core runtime lib: JIT memory, engine, .em serialize/load, module registry ----
add_library(ember STATIC
    src/jit_memory.cpp
    src/platform.cpp         # platform abstraction (JIT memory, exec path) — groundwork for Linux/macOS/ARM ports
    src/engine.cpp
    src/em_writer.cpp
    src/module_registry.cpp
    # Stage A c1 (IL-.em): the thin three-address IR data structures' debug
    # pretty-printer. Lives in the CORE lib (not ember_frontend) because it
    # touches Type ONLY through public data members + the Prim enum — it never
    # calls a Type method (those live in types.cpp / ember_frontend, and ember
    # must not depend on ember_frontend: the link direction is one-way). Same
    # self-contained pattern em_writer.cpp / em_loader.cpp already follow. The
    # struct test links only `ember` and so reaches dump() directly.
    #
    # Stage B c1a: the shared .em canonical-type codec (em_type_codec.{hpp,cpp})
    # deduplicates the Type/EmSignature on-disk encoding that em_writer.cpp
    # (emit_type/emit_signature/validate_canonical_type/validate_signature) and
    # em_loader.cpp (parse_type/canonical_type_same/parse_signature) previously
    # carried as private anon-namespace copies. Same self-contained pattern: it
    # touches Type ONLY through public data members + the Prim enum and never
    # calls a Type method, so it stays in the core lib with no ember_frontend
    # dependency. Both em_writer.cpp and em_loader.cpp now #include it.
    src/thin_ir.cpp
    src/em_type_codec.cpp
    # Stage 3: linear-scan register allocation over the ThinFunction. Runs
    # after the optimization passes, before emit_x64. Self-contained: touches
    # Type only via public data members + the Prim enum (same rule as
    # thin_ir.cpp / thin_ir_ser.cpp), so it stays in the core lib with no
    # ember_frontend dependency.
    src/regalloc.cpp
    # Stage B c1b: the ThinFunction serializer/deserializer (thin_ir_ser.{hpp,cpp}).
    # Turns a ThinFunction into an opaque byte blob (the ir_blob a v5 .em
    # per-function record carries) and back. Self-contained: touches Type only
    # via em_type_codec (emit_type/parse_type) + ThinFunction public members.
    src/thin_ir_ser.cpp
    src/thin_ir_memory.cpp
    # Phase 2 (plan_POLYMORPHIC_CODE_ENGINE.md §6.1/§6.2): the shared
    # IR-authoring foundation. thin_effects.{hpp,cpp} is the public exhaustive
    # operation-effect model (replaces the private side-effect switch in
    # ext_opt.cpp); thin_ir_mutation.{hpp,cpp} is the checked, transactional
    # mutation helper (central VReg enumeration, frame allocation, CFG edits,
    # regalloc invalidation). Both are self-contained: they touch Type only
    # via public data members + the Prim enum, so they stay in the core lib
    # with no ember_frontend dependency (one-way link direction).
    src/thin_effects.cpp
    src/thin_ir_mutation.cpp
    # Red 1 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §14.3): the versioned
    # reference affine dispatch permutation. Self-contained — only unsigned
    # integer arithmetic + the shared ExtensionResult/ExtensionError vocabulary
    # (extension_registry.hpp), no Type methods, no frontend symbols — so it
    # stays in the core lib with no ember_frontend dependency (one-way link
    # direction), matching thin_ir.cpp / thin_ir_ser.cpp / em_type_codec.cpp.
    src/keyed_dispatch.cpp
    src/key_provider.cpp          # Red 5: immutable provider boundary + dispatch key adapter (§6.1)
    src/gc.cpp              # GC: tracing mark-sweep core (foundational infra for lambdas/coroutines)
    src/store_context.cpp   # per-context extension-store quotas (HandleTable charging, OutOfMemory delivery)
    src/trap_locs.cpp       # GA-DIAG-04: --debug pc->line tables, trap-location capture + report
    src/safety.cpp          # process-wide failsafes: RSS memory cap, recursion depth guard, deadline
)
target_include_directories(ember PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ember PUBLIC ember_ed25519)  # F2 .em content authentication
# safety.cpp uses GetProcessMemoryInfo (psapi) on Windows for RSS measurement.
if(WIN32)
    target_link_libraries(ember PUBLIC psapi)
endif()
# Darwin ARM64 host->JIT ABI thunks (out-of-line AAPCS64 assembly). Installs
# x19 = context_t* + marshals the script arg + blr the entry. plan_MACOS_ARM64.md
# Phase 4 — replaces the engine.cpp inline-asm approach (which is x86-only).
if(EMBER_NO_JIT)
    target_compile_definitions(ember PUBLIC EMBER_NO_JIT)
endif()
if(NOT EMBER_NO_JIT)
if(EMBER_APPLE_ARM64 OR EMBER_LINUX_ARM64)
    target_sources(ember PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/darwin_arm64_thunks.S)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/darwin_arm64_thunks.S PROPERTIES LANGUAGE ASM)
elseif(EMBER_LINUX_X64)
    target_sources(ember PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/linux_x64_thunks.S)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/linux_x64_thunks.S PROPERTIES LANGUAGE ASM)
endif()
endif() # NOT EMBER_NO_JIT

# ---- frontend lib: lexer, types, parser, sema, codegen ----
# ---- frontend lib: lexer, types, parser, sema, codegen ----
# The source list is conditional on EMBER_WASM_INTERP: the WASM target excludes
# the native JIT emit passes (thin_emit.cpp's emit_x64, thin_emit_arm64.cpp's
# emit_arm64) + the .em v5 IR re-emit loader (em_loader.cpp: re-emits to native
# + alloc_executable) + the host-boundary JIT compile/reload drivers
# (module_build.cpp, keyed_hot_reload.cpp: finalize/alloc_executable). The WASM
# backend is the ThinIR interpreter (thin_interp.cpp) — it goes AST ->
# lower_function -> interpret_thin, never emit_x64/emit_arm64/alloc_executable.
# aapcs64_classify.cpp is ARM64-emit-only (unused by the interpreter).
set(EMBER_FRONTEND_SOURCES
    src/lexer.cpp
    src/types.cpp
    src/parser.cpp
    src/sema.cpp
    src/list_store.cpp      # growable lists T[..]: the module-owned store and its natives (plan_TYPED_CONTAINERS.md)
    src/codegen.cpp
    src/codegen_level.cpp
    src/thin_lower.cpp
    src/peephole.cpp
    # WASM W0 (plan_WASM.md): the ThinIR interpreter — the WASM backend. WASM
    # has no JIT (no user-allocated executable memory), so the WASM backend is
    # a C++ interpreter that walks a lowered ThinFunction instead of emitting
    # native code. This is "emit_arm64 but in C++" (strictly easier: no ABI
    # marshaling, no regalloc, no relocations, no encodings). Built natively
    # first (alongside the JIT, macOS ARM64) + validated against emit_arm64;
    # Emscripten/wasi-sdk comes in W1. ADDITIVE: the interpreter does not
    # touch the JIT path (no existing src/ files are modified to add it).
    # Portable C++17 (no macOS-specific APIs; compiles under Emscripten/wasi-sdk
    # later). Uses std::fmod (overloaded), NOT std::fmodf.
    src/thin_interp.cpp
    # the general native call by the machine's own rules (x86-64 SysV and AArch64 on Linux; empty elsewhere)
    src/native_call_generic.cpp
    # Stage B c2: em_loader.cpp moved here from the core `ember` lib because the
    # v5 IR re-emit path (deserialize_thin_function + emit_x64) needs frontend
    # symbols (emit_x64 from thin_emit.cpp, CodeGenCtx from codegen.hpp). The
    # core lib must not depend on ember_frontend (one-way link direction), so
    # the loader — which now drives the IR re-emit — lives in the frontend.
    # em_loader.hpp stays in src/ (available to both libs); only the .cpp moved.
    # em_writer.cpp stays in the core lib (it has no frontend dependencies).
    src/em_loader.cpp
    # Stage C: the composable pass system infrastructure (ember_pass.{hpp,cpp}).
    # The pass manager, type-erased PassConcept/PassModel, PreservedAnalyses,
    # CRTP EmberPassInfoMixin, and instrumentation callbacks. Passes operate on
    # ThinFunction (core) but the pass system is a frontend concern (passes run
    # at compile time over the IR produced by lower_function).
    src/ember_pass.cpp
    # Phase 2 (plan_POLYMORPHIC_CODE_ENGINE.md §5, §9.3 Red 3): the shared,
    # versioned, stable seed-derivation service. SeedRequest + the immutable /
    # thread-safe SeedDeriver interface, the fixed-root implementation, the
    # u64→256-bit root adapter, and the pinned SplitMix64 StableRng helper.
    # Lives in ember_frontend alongside ember_pass.cpp (a compile-time pass
    # concern) and depends only on extension_registry.hpp (header-only) + the
    # C++ standard library.
    src/seed_derivation.cpp
    # Red 2 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §7, §14.3): the
    # stable canonical ABI fingerprint classifier. A concrete CallableDescriptor
    # + a pinned byte encoder + a non-std::hash 64-bit FNV-1a fingerprint.
    # Lives in ember_frontend (a compile-time/layout concern) and depends only
    # on the C++ standard library.
    src/dispatch_abi.cpp
    # Red 3 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md §5, §9.2, §14.3): the
    # logical/physical module layout planner, identity layout, and the configured
    # KeyedDispatchRegistry for implicit-keyed-v1. A compile-time/layout concern
    # that depends on keyed_dispatch.* (core ember, the Red 1 helper — reached via
    # ember_frontend -> ember) and dispatch_abi.hpp (Red 2 header-only enum types).
    # No cycle: the core lib never depends on ember_frontend.
    src/module_layout.cpp
    # Red 6 (plan_POLYMORPHIC_CODE_ENGINE.md §4.2, §9.3): the immutable, shared
    # PolymorphicPassOptions record + its validation. A compile-time pass concern
    # that depends only on extension_registry.hpp + seed_derivation.hpp +
    # thin_ir_mutation.hpp (header-only types) + the C++ standard library. Lives
    # in ember_frontend alongside seed_derivation.cpp / ember_pass.cpp.
    src/polymorphic_options.cpp
)
# Native-JIT-only frontend sources: under EMBER_WASM_INTERP the interpreter
# backend replaces the native emit, so the JIT emit passes (thin_emit.cpp's
# emit_x64, thin_emit_arm64.cpp's emit_arm64) are NOT needed. They are pure C++
# byte-vector emitters (no inline asm — the asm is in engine.cpp, gated) and
# WOULD compile under Emscripten, but they are dead code in WASM (the
# interpreter never calls emit_x64/emit_arm64). They are kept IN the WASM build
# so codegen.cpp's compile_func/compile_func_checked (which reference emit_x64)
# resolve without gating codegen.cpp — the simpler, lower-risk path. The .em
# v5 IR re-emit loader (em_loader.cpp) + the host-boundary JIT compile/reload
# drivers (module_build.cpp, keyed_hot_reload.cpp) likewise compile as dead C++
# under Emscripten (they reference finalize/alloc_executable, stubbed under
# WASM) and are kept in so no transitive symbol goes unresolved.
set_source_files_properties(src/codegen_level.cpp PROPERTIES COMPILE_DEFINITIONS "EMBER_JIT_LEVEL_DEFAULT=${EMBER_JIT_LEVEL_DEFAULT}")
list(APPEND EMBER_FRONTEND_SOURCES
    src/thin_emit.cpp
    src/thin_emit_arm64.cpp
    src/thin_emit_arm64_num.cpp
    src/thin_emit_wasm.cpp
    src/module_build.cpp
    src/keyed_hot_reload.cpp
    src/aapcs64_classify.cpp
    src/sysv_x64_classify.cpp
    src/call_layout.cpp
)
# (No sources are excluded under EMBER_WASM_INTERP — see comment above. The
# EMBER_WASM_INTERP macro gates the platform/engine/jit_memory stubs, not the
# frontend source list.)
add_library(ember_frontend STATIC ${EMBER_FRONTEND_SOURCES})
target_include_directories(ember_frontend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ember_frontend PUBLIC ember)
# engine.cpp (core ember) calls resolve_keyed_dispatch, which lives in
# module_layout.cpp (ember_frontend). Declaring the reverse edge makes the two
# static libraries one strongly connected component, so CMake repeats them on
# the link line and GNU ld resolves the call even when libember.a is pulled in
# late by an extension library (sema_check on MinGW, CI 2026-12-01).
target_link_libraries(ember INTERFACE ember_frontend)

# ---- import lib: textual `import "path";` inclusion resolver (the bundle mechanism, BUNDLING_AND_EM_MODULES.md Section 1.2) ----
add_library(ember_import STATIC src/import.cpp)
target_include_directories(ember_import PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# ---- extensions: reusable non-cheat-specific language addons (RESTRUCTURE_PLAN.md Section 6) ----
# An extension is a set of ember::NativeSig registrations + OpOverloadTable
# entries + host C++ backing, NOT a grammar/type-system change (those are
# ROADMAP Tier 1+ language features). These are the docs/ROADMAP.md Tier 0
# standard addon set relocated out of prism's prism_script_host.cpp by the Section 6
# audit (see ember/extensions/AUDIT.md): vec, quat, mat, string, array, math,
# sync, and lifecycle. Each is a self-contained TU depending only on ember's
# public headers (sema.hpp/ast.hpp) + the stdlib; no prism dependency. A
# consumer (prism, or a future second consumer) links whichever extensions
# it wants and calls the extension's register_natives/register_overloads/
# reset from its own host native-table builder. See ember/extensions/README.md.
function(ember_add_extension name src)
    add_library(ember_ext_${name} STATIC ${src})
    target_include_directories(ember_ext_${name} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/extensions/${name})
    target_link_libraries(ember_ext_${name} PUBLIC ember_frontend)
endfunction()

ember_add_extension(vec       extensions/vec/ext_vec.cpp)
ember_add_extension(quat      extensions/quat/ext_quat.cpp)
ember_add_extension(mat       extensions/mat/ext_mat.cpp)
ember_add_extension(string   extensions/string/ext_string.cpp)
ember_add_extension(array    extensions/array/ext_array.cpp)
ember_add_extension(math     extensions/math/ext_math.cpp)
# GA-POCKET-08: the transcendental math natives are musl's functions (thirdparty/musl_libm), compiled the same way on
# every platform, so a cart gets the same bits from glibc, macOS, MinGW and the web modules. A prefix header is
# force-included (system headers first, then every symbol renamed, no fused multiply-add paths); -ffp-contract=off on
# every compiler (AArch64 compilers contract by default), never fast-math. The C language is enabled at the top (ed25519).
set(EMBER_MUSL_LIBM_DIR ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/musl_libm)
set(EMBER_MUSL_LIBM_SRC)
foreach(f sin cos tan asin acos atan atan2 exp log log2 log10 pow hypot sinf cosf tanf atanf atan2f expf logf powf
          __sin __cos __tan __sindf __cosdf __tandf __rem_pio2 __rem_pio2f __rem_pio2_large
          __math_divzero __math_divzerof __math_invalid __math_invalidf __math_oflow __math_oflowf
          __math_uflow __math_uflowf __math_xflow __math_xflowf
          exp_data log_data log2_data pow_data exp2f_data logf_data powf_data)
    list(APPEND EMBER_MUSL_LIBM_SRC ${EMBER_MUSL_LIBM_DIR}/${f}.c)
endforeach()
add_library(ember_musl_libm STATIC ${EMBER_MUSL_LIBM_SRC})
target_include_directories(ember_musl_libm PUBLIC ${EMBER_MUSL_LIBM_DIR})
if(NOT MSVC)
    target_compile_options(ember_musl_libm PRIVATE -ffp-contract=off -include ${EMBER_MUSL_LIBM_DIR}/ember_musl_prefix.h
        -fno-fast-math -Wno-unused-but-set-variable -Wno-unused-function -Wno-unused-variable -Wno-parentheses
        -Wno-sign-compare -Wno-missing-braces -Wno-implicit-fallthrough -Werror=implicit-function-declaration)
else()
    target_compile_options(ember_musl_libm PRIVATE /fp:precise /FI${EMBER_MUSL_LIBM_DIR}/ember_musl_prefix.h /w)
endif()
target_link_libraries(ember_ext_math PUBLIC ember_musl_libm)
# lerp_f64/lerp_f32 are `a + (b - a) * t`: no backend fuses it, so the host build must not either (GCC on AArch64
# contracts to fmadd by default). The conformance suite (tests/backend_conf) compares the results bit for bit.
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/extensions/math/ext_math.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/thin_interp.cpp
    PROPERTIES COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>")
ember_add_extension(map      extensions/map/ext_map.cpp)
# c1 GC trace-callback integration: the array / map / vec / string host-store
# extensions register idempotent trace callbacks + invoke the write-barrier
# facade against the current thread-local GC runtime (ext_gc). They link
# ember_ext_gc PRIVATE: the facade is an implementation detail (not exposed in
# the extensions' public headers), and a STATIC library's PRIVATE dependency is
# still placed on the link line of any consumer (to resolve the facade symbols
# the extension's objects reference), so executables linking only
# ember_ext_array (e.g. ext_bounds_test) get ember_ext_gc transitively without
# a hard PUBLIC propagation. No cycle: ember_ext_gc -> ember_frontend -> ember,
# and ember_ext_gc does NOT depend on array/map/vec/string, so the link
# direction stays one-way (extension -> gc -> frontend -> core).
target_link_libraries(ember_ext_array PRIVATE ember_ext_gc)
target_link_libraries(ember_ext_map   PRIVATE ember_ext_gc)
target_link_libraries(ember_ext_vec   PRIVATE ember_ext_gc)
target_link_libraries(ember_ext_string PRIVATE ember_ext_gc)
ember_add_extension(sync     extensions/sync/ext_sync.cpp)
# WASM W1: thread/coroutine/call_raw are IMPOSSIBLE in WASM (no pthreads w/o
# -pthread, no asm context switch, no executable memory to call_raw into) and
# are NOT built under EMBER_WASM_INTERP. Scripts using thread_spawn/join,
# yield/coroutine_start, or make_executable/call_raw fail at sema with
# "unknown native" in the WASM CLI (the natives are not registered). See
# docs/planning/WASM_PROGRESS.md W1.
if(NOT EMBER_WASM_INTERP)
ember_add_extension(thread   extensions/thread/ext_thread.cpp)   # Tier 4: in-context threads (thread_spawn/join + call_mutex serialization)
# coroutine extension: Windows uses fibers (CreateFiber/SwitchToFiber);
# Apple Silicon (plan_MACOS_ARM64.md Phase 8) uses a hand-written AAPCS64
# context switch (src/darwin_arm64_ctx_switch.S) — NOT ucontext (deprecated/
# problematic on Apple). Other platforms get the empty stub so link targets
# that reference ember_ext_coroutine still resolve. The same ext_coroutine.cpp
# source serves Windows + Apple (guarded internally with #if/_WIN32 / #elif
# __APPLE__); the Darwin ctx-switch .S is compiled into the extension lib.
if(WIN32)
    ember_add_extension(coroutine extensions/coroutine/ext_coroutine.cpp) # #21 coroutines with yield (Windows fibers)
elseif(EMBER_APPLE_ARM64 OR EMBER_LINUX_ARM64)
    add_library(ember_ext_coroutine STATIC extensions/coroutine/ext_coroutine.cpp)
    target_include_directories(ember_ext_coroutine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/extensions/coroutine)
    target_link_libraries(ember_ext_coroutine PUBLIC ember_frontend)
    target_sources(ember_ext_coroutine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/darwin_arm64_ctx_switch.S)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/darwin_arm64_ctx_switch.S PROPERTIES LANGUAGE ASM)
elseif(EMBER_LINUX_X64)
    add_library(ember_ext_coroutine STATIC extensions/coroutine/ext_coroutine.cpp)
    target_include_directories(ember_ext_coroutine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/extensions/coroutine)
    target_link_libraries(ember_ext_coroutine PUBLIC ember_frontend)
    target_sources(ember_ext_coroutine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/linux_x64_ctx_switch.S)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/linux_x64_ctx_switch.S PROPERTIES LANGUAGE ASM)
else()
    add_library(ember_ext_coroutine STATIC extensions/coroutine/ext_coroutine_stub.cpp)
    target_include_directories(ember_ext_coroutine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/extensions/coroutine)
    target_link_libraries(ember_ext_coroutine PUBLIC ember_frontend)
endif()
endif() # NOT EMBER_WASM_INTERP (thread + coroutine)
ember_add_extension(gc extensions/gc/ext_gc.cpp)            # tracing GC runtime: wires ember::gc::GcHeap into the engine for lambda env heap management (#20)
ember_add_extension(lifecycle extensions/lifecycle/ext_lifecycle.cpp)
ember_add_extension(opt extensions/opt/ext_opt.cpp)         # Stage C: IR optimization passes
target_sources(ember_ext_opt PRIVATE
    extensions/opt/opt_tco.cpp
    extensions/opt/opt_ssa.cpp
    extensions/opt/opt_inline.cpp)
ember_add_extension(obf extensions/obf/ext_obf.cpp)           # Stage C Step 5: IR obfuscation passes
# ext_io: OS I/O (console + file + path), core subset (docs/planning/plan_OS_IO_EXTENSIONS.md).
# Links ext_array (file_read_bytes mints + file_write_bytes reads array<u8> handles via
# get_bytes/alloc_bytes) + ext_string (print/read_line/path_* read + mint string handles
# via slot/alloc). Both are core extensions the CLI already registers; the coupling is
# one-directional (ext_io calls into them; they do not know about ext_io).
ember_add_extension(io extensions/io/ext_io.cpp)
target_link_libraries(ember_ext_io PUBLIC ember_ext_array ember_ext_string)
# ext_call_raw: raw x64 execution natives (the self-hosting Stage 4 gap).
# Three PERM_FFI-gated natives that bridge the ember-written codegen's output
# to actual execution: make_executable(array<u8>) -> fn_ptr (copies bytes to a
# W^X RX page via jit_memory), call_raw(fn_ptr, arg) -> i64 (invokes the entry),
# free_executable_ptr(ptr) (releases the page). Depends on ember_ext_array
# (make_executable reads the array<u8> handle via ext_array::get_bytes) + the
# ember core lib (jit_memory: alloc_executable / free_executable, pulled in
# transitively via ember_frontend -> ember). Stateless (no host slot vector;
# executable pages are caller-owned via free_executable_ptr). PERM_FFI-gated
# at the sema call site (minting + calling executable pages is a security
# surface — gated the same way ext_io is).
# WASM W1: NOT built under EMBER_WASM_INTERP (no executable memory in WASM;
# call_raw cannot invoke native bytes). See the thread/coroutine gate above.
set(EMBER_CALL_RAW_LIB "")
if(NOT EMBER_NO_JIT AND NOT EMBER_WASM_INTERP)
ember_add_extension(call_raw extensions/call_raw/ext_call_raw.cpp)
target_link_libraries(ember_ext_call_raw PUBLIC ember_ext_array ember_ext_string ember_ext_coroutine)
set(EMBER_CALL_RAW_LIB ember_ext_call_raw)
endif() # NOT EMBER_NO_JIT && NOT EMBER_WASM_INTERP (call_raw)
# ext_audio: allocation-free raw access to host-owned f32/f64/i32 DSP buffers.
# The six bindings are PERM_FFI-gated because scripts supply raw pointers.
ember_add_extension(audio extensions/audio/ext_audio.cpp)

# ---- WASM W1: under EMBER_WASM_INTERP, skip the native-only VST3 + test/exec
# targets (they use the JIT, Win32/macOS APIs, std::thread, CreateProcess,
# SEH, fibers, or the 3 stubbed extensions). The WASM build produces ONLY the
# ember_wasm CLI (defined in the EMBER_WASM_INTERP block at the end of this
# file). Natively (EMBER_WASM_INTERP OFF) everything below builds unchanged.
if(NOT EMBER_WASM_INTERP)

# ---- VST3 audio plugin wrapper (self-contained MIT COM ABI + optional external SDK) ----
option(EMBER_BUILD_VST3 "Build the Ember VST3 audio plugin wrapper" ON)
set(EMBER_VST3_SDK_DIR "" CACHE PATH "Optional path to external Steinberg VST3 SDK")
if(EMBER_BUILD_VST3)
    # Static libs linked into the .vst3 shared library module must be PIC on POSIX.
    set_target_properties(ember_ed25519 ember_musl_libm ember ember_frontend ember_ext_audio ember_ext_math ember_ext_opt
        PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if(EMBER_VST3_SDK_DIR AND EXISTS "${EMBER_VST3_SDK_DIR}/CMakeLists.txt")
        set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
        set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
        set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
        add_subdirectory("${EMBER_VST3_SDK_DIR}" "${CMAKE_BINARY_DIR}/vst3sdk_ext" EXCLUDE_FROM_ALL)
    endif()
    add_subdirectory(examples/vst3_wrapper)
endif()

# ---- tests: .em pre-compile round-trip + live import cross-module round-trip ----
# These link only ember + ember_frontend (no prism/prism_script_host) so they
# stay free of the prism panel-API link surface - the test functions use no
# natives/globals/structs, so an empty native table is a valid sema input.
enable_testing()

add_executable(em_roundtrip_test examples/em_roundtrip_test.cpp)
target_link_libraries(em_roundtrip_test PRIVATE ember ember_frontend)
add_test(NAME em_roundtrip COMMAND em_roundtrip_test)

# em_bytes_test: unit test for the in-memory .em round-trip (write_em_bytes /
# load_em_bytes — the APIs the standalone exe bundler + stub use). Covers the
# happy path (compile -> serialize -> load -> run -> compare to JIT) and the
# error paths (null data, short buffer, bad magic).
add_executable(em_bytes_test examples/em_bytes_test.cpp)
target_link_libraries(em_bytes_test PRIVATE ember ember_frontend)
add_test(NAME em_bytes COMMAND em_bytes_test)

add_executable(import_roundtrip_test examples/import_roundtrip_test.cpp)
target_link_libraries(import_roundtrip_test PRIVATE ember ember_frontend)
add_test(NAME import_roundtrip COMMAND import_roundtrip_test)

add_executable(em_loader_hardening_test examples/em_loader_hardening_test.cpp)
target_link_libraries(em_loader_hardening_test PRIVATE ember ember_frontend)
add_test(NAME em_loader_hardening COMMAND em_loader_hardening_test)

# Phase 1 (plan_MACOS_ARM64.md): Darwin W^X JIT memory end-to-end proof —
# allocates an RX MAP_JIT page, writes a hand-coded ARM64 fn (mov x0,#42; ret),
# seals it (pthread_jit_write_protect_np + mprotect EXEC + sys_icache_invalidate),
# executes it, and frees it. Also exercises the two-phase alloc_rw->patch->seal
# path. Apple-only (the W^X mechanism is Apple-Silicon-specific).
# CM-emit_arm64 (round 3b): the tests in this block that execute AArch64 code,
# select the AArch64 backend through compile_func, or use AArch64 register
# variables are gated on EMBER_APPLE_ARM64 (the TARGET architecture), so an
# x86_64 macOS build (the Rosetta mirror) configures and compiles cleanly. The
# arch-neutral ones (arm64_emitter byte tests, thin_interp, aapcs64_classify)
# stay on every Apple build.
if(APPLE)
  if(EMBER_APPLE_ARM64)
    add_executable(jit_memory_darwin_test tests/jit_memory_darwin_test.cpp)
    target_link_libraries(jit_memory_darwin_test PRIVATE ember ember_ed25519)
    add_test(NAME jit_memory_darwin COMMAND jit_memory_darwin_test)
    set_tests_properties(jit_memory_darwin PROPERTIES TIMEOUT 30)
  endif()
    # Phase 3: the ARM64 assembler byte-exact unit tests (arm64_emitter.hpp).
    # Header-only emitter; the test is standalone (links no ember libs).
    add_executable(arm64_emitter_test tests/arm64_emitter_test.cpp)
    add_test(NAME arm64_emitter COMMAND arm64_emitter_test)
    set_tests_properties(arm64_emitter PROPERTIES TIMEOUT 30)
    # Phase 4: the ARM64 ThinIR emit end-to-end gate (emit_arm64). Lowers real
    # ember sources to ThinFunction, emits ARM64, finalizes (alloc_executable),
    # installs a dispatch table, and CALLS the JIT'd ARM64 code via a C fn ptr —
    # asserting the correct i64 return. Integer + control-flow + scalar
    # native/script calls; frame-only (no regalloc); safety OFF (no x19 access)
    # so a raw AAPCS64 C call works. Links ember + ember_frontend (emit_arm64
    # + lower_function + jit_memory) + ember_ed25519 (transitive ember dep).
    # AArch64-only: AArch64 register variables (asm("x0")..) + executes ARM64.
  if(EMBER_APPLE_ARM64)
    add_executable(emit_arm64_test tests/emit_arm64_test.cpp)
    target_link_libraries(emit_arm64_test PRIVATE ember ember_frontend ember_ed25519
        ember_ext_string ember_ext_array ember_ext_gc)
    target_compile_definitions(emit_arm64_test PRIVATE EMBER_LANG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/lang")
    add_test(NAME emit_arm64 COMMAND emit_arm64_test)
    # dbg_lambda_test is a self-described TEMPORARY debug harness (it dumps
    # thin IR + ARM64 bytes and asserts nothing), so it is not a test gate:
    # kept buildable on demand (`--target dbg_lambda_test`), but out of `all`
    # and out of ctest.
    add_executable(dbg_lambda_test EXCLUDE_FROM_ALL tests/dbg_lambda_test.cpp)
    target_link_libraries(dbg_lambda_test PRIVATE ember ember_frontend ember_ed25519
        ember_ext_string ember_ext_array ember_ext_gc)
    set_tests_properties(emit_arm64 PROPERTIES TIMEOUT 30)
  endif()
    # WASM W0 (plan_WASM.md): the ThinIR interpreter end-to-end gate. Lowers
    # real ember sources to ThinFunction (via lower_function) then runs them
    # through interpret_thin (the C++ interpreter) + asserts the correct i64/
    # f64/struct/slice/try-catch/GC results, matching emit_arm64. Covers: int
    # arithmetic, control flow (if/while/for), calls + recursion, floats, casts,
    # structs (by-value arg/return), slices, for-each, match, try/catch/throw,
    # lambdas + GC (gc_full-style), coroutines (STUB), cross-module handles.
    # Built on Apple, Linux x86-64, and Linux AArch64 (Emscripten/wasi-sdk is W1).
    # Links ember_frontend (lower_function + thin_interp) + the string/array/gc
    # extensions (for the slice/string/GC test probes).
    add_executable(thin_interp_test tests/thin_interp_test.cpp)
    target_link_libraries(thin_interp_test PRIVATE ember ember_frontend ember_ed25519
        ember_ext_string ember_ext_array ember_ext_gc)
    target_compile_definitions(thin_interp_test PRIVATE EMBER_LANG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/lang")
    add_test(NAME thin_interp COMMAND thin_interp_test)
    set_tests_properties(thin_interp PROPERTIES TIMEOUT 60)
    # Phase 6c: the AAPCS64 aggregate classifier unit tests (pure logic, no JIT).
    add_executable(aapcs64_classify_test tests/aapcs64_classify_test.cpp src/aapcs64_classify.cpp)
    target_link_libraries(aapcs64_classify_test PRIVATE ember_frontend ember ember_ed25519)
    add_test(NAME aapcs64_classify COMMAND aapcs64_classify_test)
    set_tests_properties(aapcs64_classify PROPERTIES TIMEOUT 30)
    # Phase 8: Darwin ARM64 cooperative coroutines (yield/resume) via the
    # hand-written AAPCS64 ember_ctx_switch (src/darwin_arm64_ctx_switch.S) —
    # NOT ucontext (deprecated/problematic on Apple; plan §8). Drives a
    # generator from C++ (resume 4x -> 1,2,3,0) + JIT'd-main integration cases
    # mirroring the tests/lang/valid_coroutine_*.ember scripts. Links the
    # coroutine extension (which carries the .S) + ember (ember_call_i64 thunk)
    # + ember_frontend (emit_arm64/lower_function) + ember_ed25519 (transitive).
    # AArch64-only from here to the end of the block: the Darwin context
    # switch, ARM64 codegen rejection, and the x18 scan of emitted ARM64 code.
  if(EMBER_APPLE_ARM64)
    add_executable(coroutine_darwin_test tests/coroutine_darwin_test.cpp)
    target_link_libraries(coroutine_darwin_test PRIVATE
        ember ember_frontend ember_ed25519 ember_ext_coroutine)
    add_test(NAME coroutine_darwin COMMAND coroutine_darwin_test)
    set_tests_properties(coroutine_darwin PROPERTIES TIMEOUT 30)
    # Audit H1: ARM64 keyed-dispatch codegen REJECTION gate. Pins that a
    # keyed cross-module call, a legacy->keyed cross-module call, and an
    # @obf_keyed function are all REJECTED at ARM64 codegen (not silently
    # miscompiled / not crashed): @obf_keyed -> compile_func_checked hard
    # fails with the IR-backend-unavailable reason; keyed/legacy->keyed
    # cross-module calls record the rejection in non_serializable_reason.
    # Mirrors the keyed CodeGenCtx setup from examples/keyed_dispatch_*_test
    # (WIN32-gated) but asserts the REJECTION on ARM64. Apple-only.
    add_executable(keyed_dispatch_arm64_reject_test tests/keyed_dispatch_arm64_reject_test.cpp)
    target_link_libraries(keyed_dispatch_arm64_reject_test PRIVATE
        ember ember_frontend ember_ed25519)
    add_test(NAME keyed_dispatch_arm64_reject COMMAND keyed_dispatch_arm64_reject_test)
    set_tests_properties(keyed_dispatch_arm64_reject PROPERTIES TIMEOUT 30)
    # Audit M3: x18-avoidance scan. Verifies the ARM64 JIT (emit_arm64) + the
    # Darwin coroutine ctx_switch NEVER reference x18 (Apple's platform
    # register). Compiles a representative JIT'd fn through the full pipeline
    # + scans every instruction's register fields for register 18; also
    # assembles darwin_arm64_ctx_switch.S + scans it. Apple-only.
    add_executable(x18_avoidance_test tests/x18_avoidance_test.cpp)
    target_link_libraries(x18_avoidance_test PRIVATE
        ember ember_frontend ember_ed25519 ember_ext_string ember_ext_array ember_ext_coroutine)
    add_test(NAME x18_avoidance COMMAND x18_avoidance_test)
    set_tests_properties(x18_avoidance PROPERTIES TIMEOUT 30)
  endif() # EMBER_APPLE_ARM64
endif()

# Linux x86-64: the ARM64 assembler byte tests and the ThinIR interpreter
# end-to-end gate also build and run here (neither executes ARM64 code;
# emit_arm64_test stays ARM64-only). Disjoint from the APPLE and
# EMBER_LINUX_ARM64 blocks.
if(EMBER_LINUX_X64)
    add_executable(arm64_emitter_test tests/arm64_emitter_test.cpp)
    add_test(NAME arm64_emitter COMMAND arm64_emitter_test)
    set_tests_properties(arm64_emitter PROPERTIES TIMEOUT 30)
    add_executable(thin_interp_test tests/thin_interp_test.cpp)
    target_link_libraries(thin_interp_test PRIVATE ember ember_frontend ember_ed25519
        ember_ext_string ember_ext_array ember_ext_gc)
    target_compile_definitions(thin_interp_test PRIVATE EMBER_LANG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/lang")
    add_test(NAME thin_interp COMMAND thin_interp_test)
    set_tests_properties(thin_interp PROPERTIES TIMEOUT 60)
endif()

# math_semantics_matrix: the arithmetic/conversion semantics matrix. Runs every
# tests/lang/valid_math_* and runtime_trap_math_* fixture under
# {no passes, FULL} x {ember_cli (JIT), the ThinIR interpreter} plus the x86-64
# tree-walker and an emit-only ARM64 pass (math_matrix_runner). Under a
# cross-compile emulator (CMAKE_CROSSCOMPILING_EMULATOR) the runs go through it.
if(NOT EMBER_WASM_INTERP)
    find_program(BASH_EXE bash REQUIRED)
    add_executable(math_matrix_runner tests/math_matrix_runner.cpp)
    target_link_libraries(math_matrix_runner PRIVATE ember ember_frontend ember_import ember_ed25519 ember_ext_opt ember_ext_gc)
    add_test(NAME math_semantics_matrix
        COMMAND "${BASH_EXE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_math_matrix.sh
                $<TARGET_FILE:ember_cli> $<TARGET_FILE:math_matrix_runner>
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang
                ${CMAKE_CURRENT_BINARY_DIR}/math_matrix_work)
    set_tests_properties(math_semantics_matrix PROPERTIES TIMEOUT 1800)
    if(CMAKE_CROSSCOMPILING_EMULATOR)
        list(JOIN CMAKE_CROSSCOMPILING_EMULATOR " " _emu)
        set_tests_properties(math_semantics_matrix PROPERTIES
            ENVIRONMENT "MATH_MATRIX_EMULATOR=${_emu}" TIMEOUT 7200)
    endif()

    # trap_loc_matrix (GA-DIAG-04): the --debug runtime-trap location report must be
    # identical on every backend (ember_cli JIT, the interpreter, the tree-walker);
    # release output keeps its old text. The script prefixes MATH_MATRIX_EMULATOR to the
    # real ember_cli itself (like math_matrix above), so it must NOT get the EMBER_TEST_CLI
    # /bin/sh launcher (qemu cannot exec a shell script).
    add_test(NAME trap_loc_matrix
        COMMAND "${BASH_EXE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_trap_loc_matrix.sh
                $<TARGET_FILE:ember_cli> $<TARGET_FILE:math_matrix_runner>
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang
                ${CMAKE_CURRENT_BINARY_DIR}/trap_loc_matrix_work)
    set_tests_properties(trap_loc_matrix PROPERTIES TIMEOUT 900)
    if(CMAKE_CROSSCOMPILING_EMULATOR)
        list(JOIN CMAKE_CROSSCOMPILING_EMULATOR " " _emu)
        set_tests_properties(trap_loc_matrix PROPERTIES
            ENVIRONMENT "MATH_MATRIX_EMULATOR=${_emu}" TIMEOUT 3600)
    endif()
    # GCV-3: GC-rooting fixtures through the tree-walker (math_matrix_runner tw) and the other backends.
    add_test(NAME tw_gc_rooting
        COMMAND "${BASH_EXE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tw_gc_rooting.sh
                $<TARGET_FILE:math_matrix_runner> $<TARGET_FILE:ember_cli>
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang)
    set_tests_properties(tw_gc_rooting PROPERTIES TIMEOUT 300)
    if(CMAKE_CROSSCOMPILING_EMULATOR)
        set_tests_properties(tw_gc_rooting PROPERTIES ENVIRONMENT "MATH_MATRIX_EMULATOR=${_emu}" TIMEOUT 1800)
    endif()
    # The tree-walker on the newer forms (`|` / `..=` items, assert, named missing return, for ranges): one answer with the interpreter.
    add_test(NAME tw_new_forms
        COMMAND "${BASH_EXE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_tw_new_forms.sh
                $<TARGET_FILE:math_matrix_runner>
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang ${CMAKE_CURRENT_SOURCE_DIR}/tests/tw_new_forms)
    set_tests_properties(tw_new_forms PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    if(CMAKE_CROSSCOMPILING_EMULATOR)
        set_tests_properties(tw_new_forms PROPERTIES ENVIRONMENT "MATH_MATRIX_EMULATOR=${_emu}")
    endif()
endif()

if(NOT EMBER_WASM_INTERP)
    # SysV AMD64 psABI §3.2.3 aggregate classifier unit tests (pure logic, no JIT).
    add_executable(sysv_x64_classify_test tests/sysv_x64_classify_test.cpp src/sysv_x64_classify.cpp)
    target_link_libraries(sysv_x64_classify_test PRIVATE ember_frontend ember ember_ed25519)
    add_test(NAME sysv_x64_classify COMMAND sysv_x64_classify_test)
    set_tests_properties(sysv_x64_classify PROPERTIES TIMEOUT 30)
endif()

# Made-up functions with stack places outside their frame given straight to the ARM64 and the x64 generator (docs/planning/plan_ARM_SPEED.md 4.3, point 3): it
# must refuse them at every level. It only writes bytes, so the test runs on every machine. emit_places_test_mut leaves out one check at a time;
# its objects come first on the link line.
if(NOT EMBER_WASM_INTERP)
    add_executable(emit_places_test tests/emit_places_test.cpp)
    add_library(ember_arm64_place_fault_objs OBJECT src/thin_emit_arm64.cpp src/thin_emit.cpp)
    target_include_directories(ember_arm64_place_fault_objs PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_executable(emit_places_test_mut tests/emit_places_test.cpp $<TARGET_OBJECTS:ember_arm64_place_fault_objs>)
    foreach(t ember_arm64_place_fault_objs emit_places_test_mut)
        target_compile_definitions(${t} PRIVATE EMBER_ARM64_PLACE_FAULTS=1 EMBER_JIT_MUTANTS=1)
    endforeach()
    foreach(t emit_places_test emit_places_test_mut)
        target_link_libraries(${t} PRIVATE ember ember_frontend ember_ed25519)
        if(NOT MSVC)
            target_compile_options(${t} PRIVATE -Werror=switch)      # a new ThinOp: named_places() must say which places it names
        endif()
    endforeach()
    if(CMAKE_CROSSCOMPILING)
        add_test(NAME emit_places COMMAND emit_places_test --quick --count 3000)
        add_test(NAME emit_places_controls COMMAND emit_places_test_mut --quick --count 500)
    else()
        add_test(NAME emit_places COMMAND emit_places_test)
        add_test(NAME emit_places_controls COMMAND emit_places_test_mut --count 4000)
    endif()
    set_tests_properties(emit_places emit_places_controls PROPERTIES TIMEOUT 300)
endif()

if(EMBER_LINUX_ARM64)
    add_executable(emit_arm64_test tests/emit_arm64_test.cpp)
    target_link_libraries(emit_arm64_test PRIVATE ember ember_frontend ember_ed25519
        ember_ext_string ember_ext_array ember_ext_gc)
    add_test(NAME emit_arm64 COMMAND emit_arm64_test)
    # the generator for functions of numbers (ember_aot's filters) against the ordinary one, on programs made by chance
    add_executable(emit_arm64_num_test tests/emit_arm64_num_test.cpp)
    if(EMBER_GLIBC_COMPAT)      # (EMBER_GLIBC_COMPAT_SRC is only set further down)
        target_sources(emit_arm64_num_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/glibc_compat.c)
    endif()
    target_link_libraries(emit_arm64_num_test PRIVATE ember ember_frontend ember_ed25519 ember_ext_audio ember_ext_math ember_ext_opt ember_frontend ember)
    add_test(NAME emit_arm64_num COMMAND emit_arm64_num_test)
    set_tests_properties(emit_arm64_num PROPERTIES TIMEOUT 600)
    add_executable(coroutine_linux_arm64_test tests/coroutine_darwin_test.cpp)
    target_link_libraries(coroutine_linux_arm64_test PRIVATE
        ember ember_frontend ember_ed25519 ember_ext_coroutine)
    add_test(NAME coroutine_linux_arm64 COMMAND coroutine_linux_arm64_test)
    add_executable(arm64_emitter_test tests/arm64_emitter_test.cpp)
    add_test(NAME arm64_emitter COMMAND arm64_emitter_test)
    add_executable(aapcs64_classify_test tests/aapcs64_classify_test.cpp src/aapcs64_classify.cpp)
    target_link_libraries(aapcs64_classify_test PRIVATE ember_frontend ember ember_ed25519)
    add_test(NAME aapcs64_classify COMMAND aapcs64_classify_test)
    add_executable(thin_interp_test tests/thin_interp_test.cpp)
    target_link_libraries(thin_interp_test PRIVATE ember ember_frontend ember_ed25519
        ember_ext_string ember_ext_array ember_ext_gc)
    target_compile_definitions(thin_interp_test PRIVATE EMBER_LANG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/lang")
    add_test(NAME thin_interp COMMAND thin_interp_test)
    set_tests_properties(thin_interp PROPERTIES TIMEOUT 60)
    add_executable(jit_memory_linux_arm64_test tests/jit_memory_darwin_test.cpp)
    target_link_libraries(jit_memory_linux_arm64_test PRIVATE ember ember_ed25519)
    add_test(NAME jit_memory_linux_arm64 COMMAND jit_memory_linux_arm64_test)
    add_executable(keyed_dispatch_arm64_reject_test tests/keyed_dispatch_arm64_reject_test.cpp)
    target_link_libraries(keyed_dispatch_arm64_reject_test PRIVATE ember ember_frontend ember_ed25519)
    add_test(NAME keyed_dispatch_arm64_reject COMMAND keyed_dispatch_arm64_reject_test)
    add_executable(x18_avoidance_test tests/x18_avoidance_test.cpp)
    target_link_libraries(x18_avoidance_test PRIVATE ember ember_frontend ember_ed25519 ember_ext_string ember_ext_array ember_ext_coroutine)
    add_test(NAME x18_avoidance COMMAND x18_avoidance_test)
endif()

if(EMBER_LINUX_X64)
    # End-to-end native execution gate for emit_x64 in SysV AMD64 mode.
    add_executable(emit_x64_sysv_test tests/emit_x64_sysv_test.cpp)
    target_link_libraries(emit_x64_sysv_test PRIVATE ember ember_frontend ember_ed25519)
    add_test(NAME emit_x64_sysv COMMAND emit_x64_sysv_test)
    set_tests_properties(emit_x64_sysv PROPERTIES TIMEOUT 30)

    # Linux x86-64 cooperative coroutines (src/linux_x64_ctx_switch.S + ext_coroutine).
    add_executable(coroutine_linux_test tests/coroutine_darwin_test.cpp)
    target_link_libraries(coroutine_linux_test PRIVATE
        ember ember_frontend ember_ed25519 ember_ext_coroutine)
    add_test(NAME coroutine_linux COMMAND coroutine_linux_test)
    set_tests_properties(coroutine_linux PROPERTIES TIMEOUT 30)
endif()

# ext_runtime_test: runtime coverage for the relocated extensions (RESTRUCTURE_PLAN.md Section 6).
# em_roundtrip/import_roundtrip call NO relocated native; this one calls the math
# extension's sqrt through the full pipeline, proving the extension relocation
# registers correctly at runtime (not just links cleanly). Links ember_ext_math
# directly (no prism_script_host) to prove the extensions are reusable outside prism.
add_executable(ext_runtime_test examples/ext_runtime_test.cpp)
target_link_libraries(ext_runtime_test PRIVATE ember ember_frontend ember_ext_math)
add_test(NAME ext_runtime COMMAND ext_runtime_test)

add_executable(permissions_test examples/permissions_test.cpp)
target_link_libraries(permissions_test PRIVATE ember ember_frontend)
add_test(NAME permissions COMMAND permissions_test)

# call_raw_test: runtime coverage for the call_raw native (extensions/call_raw,
# the self-hosting Stage 4 gap from plan_SELF_HOSTING.md). Exercises call_raw
# through the full lex->parse->sema->codegen->JIT->call path AND directly at
# the C++ level (compile a simple fn via the C++ codegen, get its entry pointer,
# call it via call_raw, verify the result), plus the PERM_FFI gating check.
# Links ember_ext_call_raw directly (no prism) to prove the extension is reusable.
if(NOT EMBER_NO_JIT AND NOT EMBER_WASM_INTERP)
add_executable(call_raw_test examples/call_raw_test.cpp)
target_link_libraries(call_raw_test PRIVATE ember ember_frontend ember_ext_call_raw)
add_test(NAME call_raw COMMAND call_raw_test)
endif()

# @realtime sema contract gate: positive DAG helpers + all 8 rejection classes.
add_executable(realtime_sema_test tests/realtime_sema_test.cpp)
target_link_libraries(realtime_sema_test PRIVATE
    ember ember_frontend
    ember_ext_audio ember_ext_math ember_ext_array ember_ext_map
    ember_ext_string ember_ext_io ember_ext_gc ember_ext_sync
    ember_ext_thread ember_ext_coroutine ${EMBER_CALL_RAW_LIB})
add_test(NAME realtime_sema COMMAND realtime_sema_test)
set_tests_properties(realtime_sema PROPERTIES TIMEOUT 30)

# VST3 headless DSP gate: legacy gain/delay + all 5 reference VST3 plugins +
# 3-node AudioPipeline vs C++ references + 7-size block-partition invariance +
# compile-check of all 13 *_vst.ember plugins and of the 4 filters in examples/filters.
add_executable(vst_dsp_harness examples/vst_dsp_harness.cpp)
if(TARGET ember_vst3_processor)
    target_link_libraries(vst_dsp_harness PRIVATE ember_vst3_processor)
else()
    target_sources(vst_dsp_harness PRIVATE examples/vst3_wrapper/audio_pipeline.cpp)
    target_include_directories(vst_dsp_harness PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/vst3_wrapper
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/extensions/audio
        ${CMAKE_CURRENT_SOURCE_DIR}/extensions/math)
    target_link_libraries(vst_dsp_harness PRIVATE ember ember_frontend ember_ext_audio ember_ext_math ember_ext_opt)
endif()
add_test(NAME vst_dsp_harness COMMAND vst_dsp_harness
    ${CMAKE_CURRENT_SOURCE_DIR}/examples/scripts/gain_plugin.ember
    ${CMAKE_CURRENT_SOURCE_DIR}/examples/scripts/delay_plugin.ember
    ${CMAKE_CURRENT_SOURCE_DIR}/examples/vst3_wrapper)
set_tests_properties(vst_dsp_harness PROPERTIES TIMEOUT 60)

# Filter lab: compiles an @realtime VST filter script with the wrapper's own ProcessPlan, feeds it
# spectra, and checks the result against reference models (docs/FILTER_LAB.md).
option(EMBER_FILTER_LAB "Build the filter lab (tools/filter_lab) and its tests" ON)
if(EMBER_FILTER_LAB)
    add_executable(filter_lab
        tools/filter_lab/main.cpp tools/filter_lab/dsp.cpp tools/filter_lab/checks.cpp
        tools/filter_lab/spec.cpp tools/filter_lab/report.cpp tools/filter_lab/selftest.cpp
        tools/filter_lab/models_circuits.cpp tools/filter_lab/render.cpp tools/filter_lab/ref_ode.cpp)
    if(EMBER_GLIBC_COMPAT)   # old-glibc aarch64 build: the shims for the static libstdc++ (see the toolchain file)
        target_sources(filter_lab PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/glibc_compat.c)
    endif()
    target_include_directories(filter_lab PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/tools/filter_lab
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/vst3_wrapper)
    if(TARGET ember_vst3_processor)
        target_link_libraries(filter_lab PRIVATE ember_vst3_processor)
    else()
        target_sources(filter_lab PRIVATE examples/vst3_wrapper/audio_pipeline.cpp)
        target_include_directories(filter_lab PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${CMAKE_CURRENT_SOURCE_DIR}/extensions/audio
            ${CMAKE_CURRENT_SOURCE_DIR}/extensions/math)
        target_link_libraries(filter_lab PRIVATE ember ember_frontend ember_ext_audio ember_ext_math ember_ext_opt)
    endif()
    set(FILTER_LAB_TIMEOUT 900)   # (a hang guard: the cascade took 220 s of the 300 on a busy machine)
    if(CMAKE_CROSSCOMPILING_EMULATOR)
        set(FILTER_LAB_TIMEOUT 900)
    endif()
    add_test(NAME filter_lab_selftest COMMAND filter_lab selftest)
    set_tests_properties(filter_lab_selftest PROPERTIES TIMEOUT ${FILTER_LAB_TIMEOUT})
    add_test(NAME filter_lab_controls COMMAND filter_lab run
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/filter_lab/controls.flab --tier quick
        --out ${CMAKE_CURRENT_BINARY_DIR}/filter_lab_out/controls)
    set_tests_properties(filter_lab_controls PROPERTIES TIMEOUT ${FILTER_LAB_TIMEOUT})
    # The four classic-circuit filters (examples/filters): one quick-tier lab run each, and a check that the committed
    # scripts equal what assemble.sh builds from their parts (the shared blocks stay byte-identical).
    foreach(_flt howl cascade prism squelch)
        add_test(NAME filter_lab_${_flt} COMMAND filter_lab run
            ${CMAKE_CURRENT_SOURCE_DIR}/examples/filters/${_flt}.flab --tier quick
            --out ${CMAKE_CURRENT_BINARY_DIR}/filter_lab_out/${_flt})
        set_tests_properties(filter_lab_${_flt} PROPERTIES TIMEOUT ${FILTER_LAB_TIMEOUT})
    endforeach()
    if(UNIX)
        add_test(NAME filter_scripts_assembled COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/examples/filters/assemble.sh check)
    endif()
endif()

# filter_ref: the native reference of the wasm filter comparison (tests/backend_conf/filter_ref.cpp; docs/planning/plan_WASM_BACKEND.md section 8.2).
if(EMBER_FILTER_LAB AND UNIX AND NOT APPLE)
    add_executable(filter_ref tests/backend_conf/filter_ref.cpp)
    target_include_directories(filter_ref PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/examples/vst3_wrapper)
    if(TARGET ember_vst3_processor)
        target_link_libraries(filter_ref PRIVATE ember_vst3_processor ember_wasm_build ${CMAKE_DL_LIBS})
    else()
        target_sources(filter_ref PRIVATE examples/vst3_wrapper/audio_pipeline.cpp)
        target_include_directories(filter_ref PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/extensions/audio
            ${CMAKE_CURRENT_SOURCE_DIR}/extensions/math)
        target_link_libraries(filter_ref PRIVATE ember_wasm_build ember ember_frontend ember_ext_audio ember_ext_math ember_ext_opt ${CMAKE_DL_LIBS})
    endif()
    target_link_options(filter_ref PRIVATE -Wl,--wrap=ember_musl_tan -Wl,--wrap=ember_musl_exp -Wl,--wrap=ember_musl_log)
endif()

# filter_bench: CPU cost of the Ember filters, measured through the wrapper's own compile path (tools/filter_bench/main.cpp).
if(EMBER_FILTER_LAB)
    add_executable(filter_bench tools/filter_bench/main.cpp)
    if(EMBER_GLIBC_COMPAT)   # old-glibc aarch64 build: the shims for the static libstdc++ (see the toolchain file)
        target_sources(filter_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/glibc_compat.c)
    endif()
    target_include_directories(filter_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/examples/vst3_wrapper)
    if(TARGET ember_vst3_processor)
        target_link_libraries(filter_bench PRIVATE ember_vst3_processor)
    else()
        target_sources(filter_bench PRIVATE examples/vst3_wrapper/audio_pipeline.cpp)
        target_include_directories(filter_bench PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
            ${CMAKE_CURRENT_SOURCE_DIR}/extensions/audio
            ${CMAKE_CURRENT_SOURCE_DIR}/extensions/math)
        target_link_libraries(filter_bench PRIVATE ember ember_frontend ember_ext_audio ember_ext_math ember_ext_opt)
    endif()
endif()

if(TARGET ember_gain)
    # Dynamically loads the built .vst3 shared module via dlopen/LoadLibrary and
    # validates VST3 COM factory/component/processor/controller ABI end-to-end.
    add_executable(vst3_abi_validator_test tests/vst3_abi_validator_test.cpp)
    target_include_directories(vst3_abi_validator_test PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/vst3_wrapper)
    target_compile_features(vst3_abi_validator_test PRIVATE cxx_std_17)
    if(UNIX AND NOT APPLE)
        target_link_libraries(vst3_abi_validator_test PRIVATE dl)
    endif()
    add_dependencies(vst3_abi_validator_test ember_gain)
    add_test(NAME vst3_abi_validator COMMAND vst3_abi_validator_test
        $<TARGET_FILE:ember_gain>
        ${CMAKE_CURRENT_SOURCE_DIR}/examples/vst3_wrapper)
    set_tests_properties(vst3_abi_validator PROPERTIES TIMEOUT 60)
endif()

if(TARGET vst3_stress_tests)
    add_test(NAME vst3_stress COMMAND vst3_stress_tests stress)
    add_test(NAME vst3_realtime_contract COMMAND vst3_stress_tests realtime)
    add_test(NAME vst3_hot_reload_soak COMMAND vst3_stress_tests hotreload --reloads 1000)
    add_test(NAME vst3_fuzz COMMAND vst3_stress_tests fuzz)
    add_test(NAME vst3_soak COMMAND vst3_stress_tests soak --seconds 30)
    set_tests_properties(vst3_stress vst3_realtime_contract vst3_hot_reload_soak vst3_fuzz PROPERTIES TIMEOUT 120)
    set_tests_properties(vst3_soak PROPERTIES TIMEOUT 180 LABELS soak)   # (it runs 30 s by design; 60 was half used on a busy machine)
endif()

# for_each_array_test: pins the iterable() hook's array<T> case (Tier 1) -
# `for (x in array_handle)` lowered to array_length(h) + array_get_*(h, i).
# Each probe compiles a tiny .ember through the full pipeline with the array
# extension natives registered and reads the i64 return DIRECTLY via a C
# reinterpret of the JIT entry (a non-circular direct-value probe, including a
# >8-bit full-i64 storage pin that ember_cli's 8-bit exit code can't observe).
# Links ember_ext_array directly (no prism_script_host) to prove the array
# extension + the for-each lowering are reusable outside any specific host.
add_executable(for_each_array_test examples/for_each_array_test.cpp)
target_link_libraries(for_each_array_test PRIVATE ember ember_frontend ember_ext_array)
add_test(NAME for_each_array COMMAND for_each_array_test)

# for_each_map_test: iterable() hook, map + host-collection cases.
add_executable(for_each_map_test examples/for_each_map_test.cpp)
target_link_libraries(for_each_map_test PRIVATE ember ember_frontend ember_ext_array ember_ext_map)
add_test(NAME for_each_map COMMAND for_each_map_test)

# handle_table_test: generation-tagged HandleTable<T> (GA-SAFE-03): first handle 1,
# stale/forged handle rejection, epoch after reset, generation growth, 4-thread stress.
add_executable(handle_table_test tests/handle_table_test.cpp)
target_include_directories(handle_table_test PRIVATE src)
find_package(Threads REQUIRED)
target_link_libraries(handle_table_test PRIVATE ember Threads::Threads)
add_test(NAME handle_table COMMAND handle_table_test)
set_tests_properties(handle_table PROPERTIES TIMEOUT 120)

# store_quota_test: per-context extension-store quotas (GA-SAFE-03 part 2): two
# contexts on two threads, handle/byte quota, credit on free/reset, process-default
# quota without a context, OutOfMemory through the interpreter and the JIT.
add_executable(store_quota_test tests/store_quota_test.cpp)
target_link_libraries(store_quota_test PRIVATE ember ember_frontend ember_ext_string ember_ext_array ember_ext_map ember_ext_math Threads::Threads)
add_test(NAME store_quota COMMAND store_quota_test)

add_executable(list_store_test tests/list_store_test.cpp)
target_link_libraries(list_store_test PRIVATE ember ember_frontend Threads::Threads)
add_test(NAME list_store COMMAND list_store_test)
add_test(NAME list_store_guard COMMAND list_store_test guard)
set_tests_properties(list_store list_store_guard PROPERTIES TIMEOUT 60)
set_tests_properties(store_quota PROPERTIES TIMEOUT 120)

# store_race_test: copy-out accessors (ext_string::copy, ext_array::copy_bytes) racing
# concurrent allocations from another context/thread (F-5), plus a polling MPMC
# consumer against a pushing thread (no table mutex across a wait).
add_executable(store_race_test tests/store_race_test.cpp)
target_link_libraries(store_race_test PRIVATE ember ember_frontend ember_ext_string ember_ext_array ember_ext_sync)
add_test(NAME store_race COMMAND store_race_test)
set_tests_properties(store_race PROPERTIES TIMEOUT 300)

# ext_sync_test: cross-thread sync primitives (atomics, swap buffer, SPSC/MPSC/MPMC
# queues) per docs/plan_SYNC_QUEUES.md. Tier-1 single-thread functional coverage
# (each primitive through the full lex->parse->sema->codegen->JIT->call path) +
# Tier-2 multi-thread stress using the _host accessors (only the script thread
# calls ember; host threads produce/consume via C++ accessors -- the U2 shape,
# never two ember-calling threads on one context). Links ember_ext_sync directly.
add_executable(ext_sync_test examples/ext_sync_test.cpp)
target_link_libraries(ext_sync_test PRIVATE ember ember_frontend ember_ext_sync)
add_test(NAME ext_sync COMMAND ext_sync_test)
set_tests_properties(ext_sync PROPERTIES TIMEOUT 60)

# ext_lifecycle_test: dynamic routine registration (plan_FUNCTION_REFS.md §6).
# register_routine(&fn, data) -> id + unregister_routine(id); the host drives
# the stored routines via host_routines(). Links ember_ext_lifecycle directly.
add_executable(ext_lifecycle_test examples/ext_lifecycle_test.cpp)
target_link_libraries(ext_lifecycle_test PRIVATE ember ember_frontend ember_ext_lifecycle)
add_test(NAME ext_lifecycle COMMAND ext_lifecycle_test)

# ext_map_test: runtime coverage for the map<K,V> host-store extension (D1).
# The map extension ships 7 natives (map_new, map_set, map_get, map_contains,
# map_length, map_remove, map_clear) but had zero ctest coverage. This test
# calls the registered native fn_ptrs directly (the ext_lifecycle_test T4/T5
# shape — the map natives are pure host-side ops over opaque i64 handles, no
# JIT round-trip needed) and asserts the host-store contract: 1-indexed
# handles, set/get/contains/length/remove/clear semantics, missing-key
# behavior, invalid-handle safety, and reset(). Links ember_ext_map directly
# (no prism/prism_script_host) — proving the extension is reusable outside prism.
add_executable(ext_map_test examples/ext_map_test.cpp)
target_link_libraries(ext_map_test PRIVATE ember ember_frontend ember_ext_map)
if(WIN32)
    target_link_libraries(ext_map_test PRIVATE kernel32)
endif()
add_test(NAME ext_map COMMAND ext_map_test)

# gc_test - pins the tracing mark-sweep GC core: alloc+collect, root scanning,
# reachable survives, unreachable collected, ref-graph tracing, cycles.
add_executable(gc_test examples/gc_test.cpp)
target_link_libraries(gc_test PRIVATE ember)
if(WIN32)
    target_link_libraries(gc_test PRIVATE kernel32)
endif()
add_test(NAME gc_core COMMAND gc_test)

# safety_failsafe_test: the RSS failsafe aborts by default; a host of the library can turn it off for good or replace the abort.
add_executable(safety_failsafe_test examples/safety_failsafe_test.cpp)
target_include_directories(safety_failsafe_test PRIVATE src)
target_link_libraries(safety_failsafe_test PRIVATE ember)
if(WIN32)
    target_link_libraries(safety_failsafe_test PRIVATE kernel32)
endif()
add_test(NAME safety_failsafe COMMAND safety_failsafe_test)

# gc_integration_test - the tracing GC WIRED INTO THE ENGINE: ext_gc host API
# (alloc/pin/unroot/collect, heap-stays-bounded loop, auto-collect threshold)
# + the codegen use_gc_env path (compile+run capturing/no-capture/nested/
# lambda-as-arg lambdas + a 2000-lambda loop that triggers auto-collect
# mid-run, proving pinned envs survive). Links the standard extensions +
# ember_ext_gc so the __ember_gc_alloc_env native resolves at codegen time.
add_executable(gc_integration_test examples/gc_integration_test.cpp)
target_link_libraries(gc_integration_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string
    ember_ext_array ember_ext_map ember_ext_math ember_ext_gc)
if(WIN32)
    target_link_libraries(gc_integration_test PRIVATE kernel32)
endif()
add_test(NAME gc_integration COMMAND gc_integration_test)
set_tests_properties(gc_integration PROPERTIES TIMEOUT 60)

# gc_full_test - the FULL GC integration end-to-end proof: by-reference
# lambda capture (fn[&x] capture-list syntax: read post-capture mutation +
# write-through + nested/transitive) + script-visible new/delete (gc_new/
# gc_delete/gc_collect/gc_live: heap stays bounded, unreachable reaped,
# reachable survive). Same harness shape as gc_integration_test (compile+run
# with use_gc_env=true + the gc extension registered).
add_executable(gc_full_test examples/gc_full_test.cpp)
target_link_libraries(gc_full_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string
    ember_ext_array ember_ext_map ember_ext_math ember_ext_gc)
if(WIN32)
    target_link_libraries(gc_full_test PRIVATE kernel32)
endif()
add_test(NAME gc_full COMMAND gc_full_test)
set_tests_properties(gc_full PROPERTIES TIMEOUT 60)

# gc_codegen_integration_test - Tier 3 Tracing GC codegen integration:
# script-visible `new`/`delete`/`*T`/`null`, precise shadow-stack & global root
# scanning across recursion, cycle reclamation, double-delete & aliased-UAF trap
# safety, and by-reference lambda captures via GC shared mutable cells (including
# escaping inc/get closure factories) across both JIT and ThinInterp.
add_executable(gc_codegen_integration_test examples/gc_codegen_integration_test.cpp)
target_link_libraries(gc_codegen_integration_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string
    ember_ext_array ember_ext_map ember_ext_math ember_ext_gc)
if(WIN32)
    target_link_libraries(gc_codegen_integration_test PRIVATE kernel32)
endif()
add_test(NAME gc_codegen_integration COMMAND gc_codegen_integration_test)
set_tests_properties(gc_codegen_integration PROPERTIES TIMEOUT 60)

# ext_bounds_test: runtime bounds-checking coverage for the array<T> and string
# host-store extensions (D4+D5 from docs/audit/AUDIT_2026-07-11_DOCS_TESTS.md).
# D4: array_get_u8/array_set_u8/array_get_i64/array_set_i64 index bounds
# (negative index, OOB index, index==size boundary, index==size-1 last valid);
# an OOB/negative index is a no-op on set and returns 0 on get. D5:
# string_char_at (negative / >=length -> 0) and string_substr (negative start
# or start>=length -> empty; negative len -> to end; len past end -> clamped).
# Calls the registered native fn_ptrs directly (the ext_map_test shape — the
# indexing natives are pure host-side ops over opaque i64 handles, no JIT
# round-trip needed). Links ember_ext_array + ember_ext_string directly (no
# prism/prism_script_host) — proving the extensions are reusable outside prism.
add_executable(ext_bounds_test examples/ext_bounds_test.cpp)
target_link_libraries(ext_bounds_test PRIVATE ember ember_frontend ember_ext_array ember_ext_string)
if(WIN32)
    target_link_libraries(ext_bounds_test PRIVATE kernel32)
endif()
add_test(NAME ext_bounds COMMAND ext_bounds_test)

# Extension registration smoke test (RESTRUCTURE_PLAN.md Section 6): validates the
# relocated non-cheat extensions (vec/quat/mat/string/array/math/sync/lifecycle) register
# their NativeSig + OpOverloadTable entries via the extension entry points.
# Links ONLY the extension libs + ember_frontend (no prism/prism_script_host)
# - proving the extensions are pure ember and self-contained. The end-to-end
# JIT exercise of the same natives is covered by prism's ember_cli path
# (vector_math_demo.ember).
add_executable(ext_registration_test examples/ext_registration_test.cpp)
target_link_libraries(ext_registration_test PRIVATE
    ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string ember_ext_array ember_ext_math
    ember_ext_sync ember_ext_lifecycle ember ember_frontend)
add_test(NAME ext_registration COMMAND ext_registration_test)

# v0.4 hardening regression: pins the red-team V5 (W^X JIT memory) and
# V6 (per-frame byte budget + int32 struct-sizing overflow) mitigations.
# Self-contained (inlined payloads + a VirtualQuery W^X probe). Links the
# core vec/quat/mat/string/array/math extension libs + ember
# (for alloc_executable/VirtualQuery).
# v0_4_hardening_test uses Win32 VirtualQuery/MEMORY_BASIC_INFORMATION to verify
# W^X page protection — a Windows-only harness. plan_MACOS_ARM64.md: a macOS
# W^X verification harness (mach_vm_region/sys_icache_invalidate) is a later task.
if(WIN32)
add_executable(v0_4_hardening_test examples/v0_4_hardening_test.cpp)
target_link_libraries(v0_4_hardening_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
    target_link_libraries(v0_4_hardening_test PRIVATE kernel32)
add_test(NAME v0_4_hardening COMMAND v0_4_hardening_test)
endif()

# v1.0 context thread-safety (Option D + B1): pins the per-call context-register
# (r14) indirection so one compiled body serves N per-thread context_t's, each
# thread's trap longjmp'ing to ITS OWN checkpoint. Mirrors v0_4's harness but
# compiles with use_context_reg=true and calls via ember_call_void (r14=ctx).
add_executable(thread_safety_test examples/thread_safety_test.cpp)
target_link_libraries(thread_safety_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
if(WIN32)
    target_link_libraries(thread_safety_test PRIVATE kernel32)
endif()
add_test(NAME thread_safety COMMAND thread_safety_test)
set_tests_properties(thread_safety PROPERTIES TIMEOUT 30)

# native_call_generic_test: the general native call against the compiler's own call for about 40 signatures; the control swaps two
# floating arguments in the generic call and the table must then fail (WILL_FAIL).
add_executable(native_call_generic_test tests/native_call_generic_test.cpp src/native_call_generic.cpp)
target_include_directories(native_call_generic_test PRIVATE src)
add_test(NAME native_call_generic COMMAND native_call_generic_test)
set_tests_properties(native_call_generic PROPERTIES TIMEOUT 60)
# The control exists only where the general call does (Linux): elsewhere the test has nothing to call and returns 0, which a
# WILL_FAIL test would report as a failure.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME native_call_generic_swap_control COMMAND native_call_generic_test --swap)
    set_tests_properties(native_call_generic_swap_control PROPERTIES TIMEOUT 60 WILL_FAIL TRUE)
endif()

# interp_native_shapes_test: the shapes of the interpreter's typed native list (the one WebAssembly has), positive and negative.
add_executable(interp_native_shapes_test tests/interp_native_shapes_test.cpp)
target_link_libraries(interp_native_shapes_test PRIVATE ember ember_frontend ember_ed25519)
add_test(NAME interp_native_shapes COMMAND interp_native_shapes_test)
set_tests_properties(interp_native_shapes PROPERTIES TIMEOUT 60)

# interp_side_table_test: the interpreter's per-function tables die with the function (hot swap), with a control that keeps one.
add_executable(interp_side_table_test tests/interp_side_table_test.cpp)
target_link_libraries(interp_side_table_test PRIVATE ember ember_frontend ember_ed25519)
add_test(NAME interp_side_table COMMAND interp_side_table_test)
set_tests_properties(interp_side_table PROPERTIES TIMEOUT 60)

# interp_bytecode_test: what the interpreter's decoder makes (src/thin_interp_bc.hpp) against the canonical handlers: functions by hand and
# random ThinIR, the audit of every decoded function, and deliberate faults of the decoder that must be seen.
add_executable(interp_bytecode_test tests/interp_bytecode_test.cpp)
target_link_libraries(interp_bytecode_test PRIVATE ember ember_frontend ember_ed25519)
add_test(NAME interp_bytecode COMMAND interp_bytecode_test)
set_tests_properties(interp_bytecode PROPERTIES TIMEOUT 600)

# stack_limit_test: GA-SAFE-06 / TC43, the byte-based stack limit (deep recursion with big frames traps StackOverflow on small stacks).
if(NOT WIN32)
    add_executable(stack_limit_test examples/stack_limit_test.cpp)
    target_link_libraries(stack_limit_test PRIVATE ember ember_frontend ember_import Threads::Threads)
    add_test(NAME stack_limit COMMAND stack_limit_test)
    set_tests_properties(stack_limit PROPERTIES TIMEOUT 60)
    # the control: the same script with the check compiled out must crash (so the test above is not vacuous)
    set(_emu "")
    if(CMAKE_CROSSCOMPILING_EMULATOR)
        list(JOIN CMAKE_CROSSCOMPILING_EMULATOR " " _emu)
    endif()
    # Only a real crash counts (SIGSEGV 139 or SIGBUS 138): a program that could not be started at all would pass "greater than 127".
    add_test(NAME stack_limit_control COMMAND sh -c "${_emu} \"$0\" control >/dev/null 2>&1; r=$?; [ $r -eq 139 ] || [ $r -eq 138 ]" $<TARGET_FILE:stack_limit_test>)
    set_tests_properties(stack_limit_control PROPERTIES TIMEOUT 60)
endif()

# in_context_threads_test: Tier 4 in-context threads (the `thread` addon +
# aint* atomics). Two ember-calling OS threads on ONE context_t, serialized by
# context_t::call_mutex. Links ember_ext_thread (thread_spawn/join) +
# ember_ext_sync (aint* atomics for shared state). Mirrors thread_safety's
# B1 harness + the lock-around-main-call contract.
add_executable(in_context_threads_test examples/in_context_threads_test.cpp)
target_link_libraries(in_context_threads_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math
    ember_ext_sync ember_ext_thread)
if(WIN32)
    target_link_libraries(in_context_threads_test PRIVATE kernel32)
endif()
add_test(NAME in_context_threads COMMAND in_context_threads_test)
set_tests_properties(in_context_threads PROPERTIES TIMEOUT 60)

# Win64 ABI regressions: switch volatile scratch, raw B1 thunk r14
# preservation, and an aligned-SSE trap stub called from both stack parities.
# win64_abi_test is the Win64 calling-convention proof (MinGW GNU asm x64
# thunks + aligned_trap). Windows-only: no arm64 equivalent yet
# (plan_MACOS_ARM64.md — an arm64 ABI proof test is a later parity task).
if(WIN32)
add_executable(win64_abi_test examples/win64_abi_test.cpp)
target_link_libraries(win64_abi_test PRIVATE ember ember_frontend)
add_test(NAME win64_abi COMMAND win64_abi_test)
endif()

# v1.0 Tier 2 first-class function references: `&fn` handles + `handle(args)`
# indirect call, with the REDSHELL guard #6 (validate the runtime i64 against a
# registered-fn allowlist bitset before indexing the dispatch table, else
# BadCallTarget trap). Mirrors v0_4's harness + builds the fn allowlist.
add_executable(function_refs_test examples/function_refs_test.cpp)
target_link_libraries(function_refs_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
if(WIN32)
    target_link_libraries(function_refs_test PRIVATE kernel32)
endif()
add_test(NAME function_refs COMMAND function_refs_test)

# Tier 4: in-language exceptions (try/catch/throw). try { ... } catch (name) { ... }
# + throw expr; with JIT-emitted setjmp/longjmp over a per-context catch stack
# (context_t::catch_bufs). A throw with no enclosing try/catch unwinds to the
# host checkpoint as a TrapReason::UnhandledThrow (a recoverable runtime trap).
# Mirrors function_refs_test's harness (B1 context-register model, six extensions).
add_executable(try_catch_test examples/try_catch_test.cpp)
target_link_libraries(try_catch_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
if(WIN32)
    target_link_libraries(try_catch_test PRIVATE kernel32)
endif()
target_compile_definitions(try_catch_test PRIVATE EMBER_LANG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/lang")
add_test(NAME try_catch COMMAND try_catch_test)

# v1.0 Tier 2 parameterized function types: `fn(Args)->Ret` as a type, closing
# the bare-fn signature hole. A fn-typed param/variable WITH a signature
# type-checks its args at the call site; a bare `fn` stays the unsound
# backward-compat fallback (runtime guard still validates the handle). Proves
# Type::same equality (fn(i64)->i64 == fn(i64)->i64, != fn(i64,i64)->i64),
# sema accept/reject of matching/mismatched &fn handles, arg type-checking
# through a typed fn param, and runtime dispatch through typed fn params
# (higher-order, fn-as-arg, struct-field fn). Same harness as function_refs.
add_executable(fn_types_test examples/fn_types_test.cpp)
target_link_libraries(fn_types_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
if(WIN32)
    target_link_libraries(fn_types_test PRIVATE kernel32)
endif()
add_test(NAME fn_types COMMAND fn_types_test)

# v0.5 live-modules stress matrix: bidirectional script<->.em cross-module
# linking through the real grammar (link directive + mod::fn calls). Covers
# the user's ask: scripts and .em bundles both able to use either form,
# compiled modules referencing others at runtime. Stresses the .em binary
# type in every direction. Links the six core language addons + module/em libs.
add_executable(v0_5_live_modules_test examples/v0_5_live_modules_test.cpp)
target_link_libraries(v0_5_live_modules_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
if(WIN32)
    target_link_libraries(v0_5_live_modules_test PRIVATE kernel32)
endif()
add_test(NAME v0_5_live_modules COMMAND v0_5_live_modules_test)

# v1.0 Tier 2 cross-module function handles (`&mod::fn` / `mod::fn` returning a
# handle that works across module boundaries). Proves cross-module handle
# creation + call, handle-passed-to-fn + called, out-of-range / unregistered
# forged handles trapping via BadCallTarget, and the intra/cross distinct-
# spaces type rule. Mirrors v0_5's registry/export wiring + function_refs'
# allowlist + trap-checkpoint harness.
add_executable(cross_module_handles_test examples/cross_module_handles_test.cpp)
target_link_libraries(cross_module_handles_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
if(WIN32)
    target_link_libraries(cross_module_handles_test PRIVATE kernel32)
endif()
add_test(NAME cross_module_handles COMMAND cross_module_handles_test)

# F1 pub/priv visibility (docs/spec/SPEC_AUDIT_2026-07-10.md F1): a bundled .em
# module's exported surface is a SUBSET of its functions. `pub fn`/bare `fn`
# are exported; `priv fn` is hidden from the .em name directory (the export
# table) and a cross-module `mod::priv_fn()` call is a sema error. Non-circular:
# cases A-D fail with the F1 fix reverted (see the test's header comment for
# the per-case break). Pins the backward-compat decision (fn=public, priv=private).
add_executable(pub_priv_test examples/pub_priv_test.cpp)
target_link_libraries(pub_priv_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
if(WIN32)
    target_link_libraries(pub_priv_test PRIVATE kernel32)
endif()
add_test(NAME pub_priv COMMAND pub_priv_test)

# ---- F2: signed .em content authentication (docs/spec/SPEC_AUDIT_2026-07-10.md F2) ----
# A NON-CIRCULAR regression for the Ed25519-over-`.em` content-auth path:
#   - case A: a SIGNED v4 .em verifies + runs (the happy path).
#   - case B: a TAMPERED signed .em (flip a CODE byte AFTER signing) is REJECTED
#     at load with a clear "Ed25519 verification FAILED" error — NOT executed
#     (no segfault, no exec page published). This is the load-bearing assertion.
#   - case C: a signed .em whose signature block is corrupted is rejected.
#   - case D: dev-mode (no key) rejects a v4 module; signed-only mode rejects an
#     unsigned v3 module. Pins the key-management policy.
#   - case E: the unsigned v3 path still loads (backward compat — F2 is additive).
# The test links ember (which links ember_ed25519) + ember_frontend so it can
# JIT-compile a real function, serialize it SIGNED, load it back, and tamper a
# code byte in a temp copy. Mirrors pub_priv_test's emit_em shape. See
# examples/em_signed_test.cpp.
add_executable(em_signed_test examples/em_signed_test.cpp)
target_link_libraries(em_signed_test PRIVATE ember ember_frontend)
add_test(NAME em_signed COMMAND em_signed_test)

# ---- lang regression suite: ember_check (parse-only) + sema_check (parse+sema) +
# the run_lang_tests.sh runner that classifies tests/lang/{valid,invalid,sema_valid,
# sema_invalid,import_*}.ember against the two check exes. Ported from prism's
# tests/run_lang_tests.sh (lang-suite portion only); the .ember corpus under
# tests/lang/ is ported verbatim from prism/tests/lang/. The CLI run-via-CLI
# block for the import_* cases soft-fails (SKIP) if ember_cli.exe isn't built
# yet - parse/sema are the hard requirement. See tests/run_lang_tests.sh.
add_executable(ember_check examples/ember_check.cpp)
target_link_libraries(ember_check PRIVATE ember ember_frontend ember_import)

# sema_check links the six core extension libs so scripts that call array/string
# (or any standard-addon) natives sema-check against the registered set -
# EXACTLY the ext_registration_test registration shape (register_natives for
# those six, register_overloads for vec/quat/mat/string), not prism's process/
# render natives.
add_executable(sema_check examples/sema_check.cpp)
target_link_libraries(sema_check PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string ember_ext_array ember_ext_math
    ember_ext_io ember_ext_gc ember_ext_coroutine ember_ext_thread)

# The suite: run the lang classifier script, passing the build dir so it finds
# ember_check.exe / sema_check.exe / ember_cli.exe. bash is required (the script
# is bash, not sh - it uses `local` and `[[ ]]`-style constructs via `set -u`).
find_program(BASH_EXE bash REQUIRED)

# ---- cross-compiled ctest (CMAKE_CROSSCOMPILING_EMULATOR, e.g. qemu-aarch64) ----
# CTest prepends the emulator to a test COMMAND that names a target, but tests
# that spawn ember_cli/ember_check/sema_check as CHILD processes exec the path
# they were given; without binfmt_misc a foreign ELF cannot be exec'd. Hand
# those tests tiny /bin/sh launchers (emu/<tool>) that exec the emulator.
# Native builds keep the real binaries (EMBER_TEST_TOOL_DIR = build dir).
set(EMBER_TEST_TOOL_DIR "${CMAKE_CURRENT_BINARY_DIR}")
set(EMBER_TEST_CLI "$<TARGET_FILE:ember_cli>")
set(EMBER_TEST_EMULATOR "")
if(CMAKE_CROSSCOMPILING AND CMAKE_CROSSCOMPILING_EMULATOR AND NOT WIN32)
    list(JOIN CMAKE_CROSSCOMPILING_EMULATOR " " EMBER_TEST_EMULATOR)
    set(EMBER_TEST_TOOL_DIR "${CMAKE_CURRENT_BINARY_DIR}/emu")
    set(EMBER_TEST_CLI "${EMBER_TEST_TOOL_DIR}/ember_cli")
    foreach(_tool ember_cli ember_check sema_check vst_dsp_harness game_host backend_conf_runner backend_conf_runner_lf list_store_faults_test)
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/emu_in/${_tool}"
             "#!/bin/sh\nexec ${EMBER_TEST_EMULATOR} \"${CMAKE_CURRENT_BINARY_DIR}/${_tool}\" \"$@\"\n")
        file(COPY "${CMAKE_CURRENT_BINARY_DIR}/emu_in/${_tool}" DESTINATION "${EMBER_TEST_TOOL_DIR}"
             FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE
                              WORLD_READ WORLD_EXECUTE)
    endforeach()
endif()
add_test(NAME lang_suite
    COMMAND "${BASH_EXE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_lang_tests.sh"
            "${EMBER_TEST_TOOL_DIR}")
# Direct `bash tests/run_lang_tests.sh <build>` is deterministic 471/471 but
# SLOW on macOS ARM64: measured ~477s wall (Release) for the full parse+sema+
# run corpus — each of the ~471 checks spawns a fresh ember_check/sema_check/
# ember_cli process (parse + JIT compile + run). The old 120s CTest TIMEOUT
# was far too low; 600s was still too tight (CTest killed it at 600s with the
# bash script unfinished — the real run is ~477s + CTest orchestration overhead
# on a loaded CI host). 900s gives honest margin over the measured 477s direct
# run. The script has its own per-test RUN_TIMEOUT=120s watchdogs, so this
# only bounds the outer CTest harness.
set_tests_properties(lang_suite PROPERTIES TIMEOUT 1500)

# ---- standalone ember CLI: prism-decoupled runner ----
# A minimal host that exercises the full parse->sema->codegen->finalize->call
# pipeline (the em_roundtrip_test shape) with the full eight-extension addon
# surface registered (the ext_registration_test shape). Reads a .ember file,
# resolves `import "path";` inlining, compiles, calls the entry fn (default
# main), and exits with the i64 return code (or 0 for void). No prism linkage:
# no VFS, no backends, no proc/shader api, no pak/assets, no print natives.
# Script source to WebAssembly (docs/planning/plan_WASM_BACKEND.md): the emitter itself is in ember_frontend
# (src/thin_emit_wasm.cpp); this library adds the source-to-module recipe, which needs the audio, math and opt extensions.
add_library(ember_wasm_build STATIC src/wasm_build.cpp)
target_link_libraries(ember_wasm_build PUBLIC ember_frontend ember_import ember_ext_audio ember_ext_math ember_ext_opt)

# The backend conformance suite (tests/backend_conf, docs/planning/plan_WASM_BACKEND.md section 8): one runner that executes a
# script on the interpreter and the host's JIT and writes the wasm module for the same IR; a node driver compares everything.
# The runners and their tests are POSIX only (the suite is a shell script over node), so the Windows job does not build them.
if(UNIX)
    add_executable(backend_conf_runner tests/backend_conf/backend_conf_runner.cpp)
    target_link_libraries(backend_conf_runner PRIVATE Threads::Threads ember_wasm_build ember ember_frontend ember_import
        ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string ember_ext_array ember_ext_map ember_ext_math ember_ext_audio ember_ext_opt ember_ext_gc)

    # The same runner built against a copy of the emitter with deliberate faults (the 12 mutants of the plan, section 8.3).
    # The mutated objects come first on the link line, so they replace the emitter archived in ember_frontend.
    add_library(ember_wasm_mutant_objs OBJECT src/thin_emit_wasm.cpp src/wasm_build.cpp)
    target_compile_definitions(ember_wasm_mutant_objs PRIVATE EMBER_WASM_MUTANTS=1)
    target_include_directories(ember_wasm_mutant_objs PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/extensions/audio
        ${CMAKE_CURRENT_SOURCE_DIR}/extensions/math ${CMAKE_CURRENT_SOURCE_DIR}/extensions/opt)
    add_executable(backend_conf_runner_mut tests/backend_conf/backend_conf_runner.cpp $<TARGET_OBJECTS:ember_wasm_mutant_objs>)
    target_link_libraries(backend_conf_runner_mut PRIVATE Threads::Threads ember ember_frontend ember_import
        ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string ember_ext_array ember_ext_map ember_ext_math ember_ext_audio ember_ext_opt ember_ext_gc)

    # Programs under every setting of the JIT (levels, register allocation, passes) against the interpreter and a model in Python:
    # tools/fuzz/jit_fuzz.py. jit_runner_mut has deliberate faults in the emitter; its objects come first on the link line.
    add_executable(jit_runner tools/fuzz/jit_runner.cpp)
    add_library(ember_jit_mutant_objs OBJECT src/thin_emit.cpp)
    target_include_directories(ember_jit_mutant_objs PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/extensions/audio)
    add_executable(jit_runner_mut tools/fuzz/jit_runner.cpp $<TARGET_OBJECTS:ember_jit_mutant_objs>)
    foreach(t ember_jit_mutant_objs jit_runner_mut)
        target_compile_definitions(${t} PRIVATE EMBER_JIT_MUTANTS=1)
    endforeach()
    foreach(t jit_runner jit_runner_mut)
        target_compile_options(${t} PRIVATE -Wno-unused-function -Wno-unused-variable)   # it takes more of backend_conf_runner.cpp than it uses
        target_link_libraries(${t} PRIVATE Threads::Threads ember_wasm_build ember ember_frontend ember_import
            ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string ember_ext_array ember_ext_map ember_ext_math ember_ext_audio ember_ext_opt ember_ext_gc)
    endforeach()
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_FOUND AND NOT CMAKE_CROSSCOMPILING)
        set(_ember_jit_fuzz fixed)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
            list(APPEND _ember_jit_fuzz controls)      # the faults are in the x64 emitter
        endif()
        foreach(mode ${_ember_jit_fuzz})
            add_test(NAME jit_fuzz_${mode} COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/fuzz/jit_fuzz.py ${mode} --build ${CMAKE_BINARY_DIR})
            set_tests_properties(jit_fuzz_${mode} PROPERTIES TIMEOUT 900 LABELS "backend_conf;diff_fuzz")
        endforeach()
    endif()

    # The memory check of loaded IR (src/thin_ir_memory.cpp) against changed modules, judged by a machine of its own. Longer runs:
    # em_memory_fuzz tests/em_memory tests/lang --skip --interp --load --first N --minutes M (fuzz-nightly.yml).
    add_executable(em_memory_fuzz tests/em_memory/em_memory_fuzz.cpp)
    target_link_libraries(em_memory_fuzz PRIVATE Threads::Threads ember_wasm_build ember ember_frontend ember_import
        ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string ember_ext_array ember_ext_map ember_ext_math ember_ext_audio ember_ext_opt ember_ext_gc)
    add_test(NAME em_memory_fixed COMMAND em_memory_fuzz ${CMAKE_CURRENT_SOURCE_DIR}/tests/em_memory ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang
        --skip --interp --load --count 10000)
    set_tests_properties(em_memory_fixed PROPERTIES TIMEOUT 900)
    # controls: with a part of the check switched off the machine must find accesses outside
    foreach(f 1 2)
        add_test(NAME em_memory_fault_${f} COMMAND em_memory_fuzz ${CMAKE_CURRENT_SOURCE_DIR}/tests/em_memory --count 3000 --fault ${f})
        set_tests_properties(em_memory_fault_${f} PROPERTIES TIMEOUT 600 PASS_REGULAR_EXPRESSION "VIOLATION")
    endforeach()

    # The same runner with the list store's faults compiled in (tests/list_safety): each fault must kill a program on every back end.
    # list_store.cpp is compiled again here with EMBER_LIST_STORE_FAULTS, and its objects come first on the link line.
    add_library(ember_list_store_faults OBJECT src/list_store.cpp)
    target_compile_definitions(ember_list_store_faults PRIVATE EMBER_LIST_STORE_FAULTS=1)
    target_include_directories(ember_list_store_faults PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    add_executable(backend_conf_runner_lf tests/backend_conf/backend_conf_runner.cpp $<TARGET_OBJECTS:ember_list_store_faults>)
    target_link_libraries(backend_conf_runner_lf PRIVATE Threads::Threads ember_wasm_build ember ember_frontend ember_import
        ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string ember_ext_array ember_ext_map ember_ext_math ember_ext_audio ember_ext_opt ember_ext_gc)
    add_test(NAME list_safety COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/list_safety/run_list_safety.sh ${EMBER_TEST_TOOL_DIR})
    set_tests_properties(list_safety PROPERTIES TIMEOUT 600 ENVIRONMENT "LIST_SAFETY_NEED_CONTROLS=1")
    # Random programs against a model (tests/list_model): clean run, then each store fault as a control that must be caught.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME list_model COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/list_model/run_list_model.py ${EMBER_TEST_TOOL_DIR} 1 10 200)
        set_tests_properties(list_model PROPERTIES TIMEOUT 900)
        foreach(f 1 2 3 4 8 9)
            add_test(NAME list_model_fault_${f} COMMAND ${CMAKE_COMMAND} -DEXE=${Python3_EXECUTABLE}
                -DARGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/list_model/run_list_model.py\ ${EMBER_TEST_TOOL_DIR}\ 1\ 6\ 300
                -DENVVAR=LIST_MODEL_FAULT -DENVVAL=${f} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_fail.cmake)
            set_tests_properties(list_model_fault_${f} PROPERTIES TIMEOUT 900)
        endforeach()
        # the faults that only the maps with words as keys have: an equal hash taken for an equal text (12), a move of the letters that leaves
        # the old positions in the entries (13). Only the programs of that kind are run.
        foreach(f 12 13)
            add_test(NAME list_model_fault_${f} COMMAND ${CMAKE_COMMAND} -DEXE=${Python3_EXECUTABLE}
                -DARGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/list_model/run_list_model.py\ ${EMBER_TEST_TOOL_DIR}\ 1\ 6\ 300\ text
                -DENVVAR=LIST_MODEL_FAULT -DENVVAL=${f} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_fail.cmake)
            set_tests_properties(list_model_fault_${f} PROPERTIES TIMEOUT 900)
        endforeach()
        # maps with texts as values (kind tval): a clean run, and the faults of the store that they must see: 1 to 3 (the blocks), 17 (the free
        # letters are not reused: list_store_test and list_safety see that one, a model cannot), 18 (a move of the letters leaves the value entries
        # behind). 19 (a text is written over the old letters) shows only in a text that is held: list_safety and list_store_test see that one.
        add_test(NAME list_model_tval COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/list_model/run_list_model.py ${EMBER_TEST_TOOL_DIR} 1 5 200 tval)
        set_tests_properties(list_model_tval PROPERTIES TIMEOUT 900)
        foreach(f 1 2 3 18)
            add_test(NAME list_model_tval_fault_${f} COMMAND ${CMAKE_COMMAND} -DEXE=${Python3_EXECUTABLE}
                -DARGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/list_model/run_list_model.py\ ${EMBER_TEST_TOOL_DIR}\ 1\ 3\ 300\ tval
                -DENVVAR=LIST_MODEL_FAULT -DENVVAL=${f} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_fail.cmake)
            set_tests_properties(list_model_tval_fault_${f} PROPERTIES TIMEOUT 900)
        endforeach()
    endif()

    # tests/backend_conf/run_backend_conf.sh: needs node (exit 77 = skipped without it). Names are for ctest -R backend_conf.
    foreach(mode corpus controls mutants filters)
        add_test(NAME backend_conf_${mode} COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/backend_conf/run_backend_conf.sh ${mode} ${CMAKE_BINARY_DIR})
        set_tests_properties(backend_conf_${mode} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 2700 LABELS "backend_conf")
    endforeach()

    # The differential fuzzer (GA-COMP-06, tools/fuzz/README.md): generated programs on the interpreter, the JIT, the wasm module and
    # the tree-walker. Label backend_conf too, so that only the backend-conf CI job runs them (it builds math_matrix_runner for the
    # tree-walker; without it the fuzzer compares the other back ends only). Exit 77 = skipped without python3 or node.
    # hot, hot_controls: programs in the shape of a game's inner loops, for the interpreter's decoded instructions, and the faults of its decoder.
    # far, far_controls: programs with large structs (fields on both sides of every limit of an address form), and a back end that is wrong only there.
    foreach(mode fixed bits controls shrink hot hot_controls far far_controls)
        add_test(NAME diff_fuzz_${mode} COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools/fuzz/run_fuzz_ci.sh ${mode} ${CMAKE_BINARY_DIR})
        set_tests_properties(diff_fuzz_${mode} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900 LABELS "backend_conf;diff_fuzz")
    endforeach()
endif()

add_executable(ember_cli examples/ember_cli.cpp)
target_link_libraries(ember_cli PRIVATE ember_wasm_build
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math
    ember_ext_sync ember_ext_lifecycle ember_ext_opt ember_ext_obf ember_ext_map
    ember_ext_io ember_ext_coroutine ${EMBER_CALL_RAW_LIB} ember_ext_audio ember_ext_thread ember_ext_gc)

# Self-hosted compiler stages. Each ember test returns 0 on success and a
# stage-specific nonzero code on failure. Use absolute source paths so ctest
# works from any build directory; --ffi grants the array/string/call_raw
# natives used by the compiler implementation and full-pipeline execution.
foreach(stage IN ITEMS lex parse sema codegen thin_ir full_pipeline)
    add_test(NAME self_hosted_${stage}
        COMMAND ember_cli run
                ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/${stage}_test.ember
                --fn main --ffi)
    set_tests_properties(self_hosted_${stage} PROPERTIES TIMEOUT 60)
    # GA-COMP-01/02: the same stage under a long pass list (ssa, sccp, gvn, licm, lsr, ... as -O2 will run them)
    add_test(NAME self_hosted_${stage}_passes
        COMMAND ember_cli run
                ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/${stage}_test.ember
                --fn main --ffi --passes inline,forward,copyprop,sccp,cse,gvn,licm,lsr,bounds-elim,dce,ssa)
    set_tests_properties(self_hosted_${stage}_passes PROPERTIES TIMEOUT 120)
endforeach()
# ... and the biggest one under every profile
foreach(prof IN ITEMS light balanced heavy)
    add_test(NAME self_hosted_full_pipeline_${prof}
        COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/full_pipeline_test.ember
                --fn main --ffi --profile ${prof})
    set_tests_properties(self_hosted_full_pipeline_${prof} PROPERTIES TIMEOUT 120)
endforeach()

# ---- standalone exe bundler (docs/planning/plan_STANDALONE_BUNDLER.md) ----
# The stub: a pre-built runtime that links ember + ember_frontend + the
# standard extensions (the same load path as ember_cli's --load-em, minus
# ember_import — no source imports at runtime). Its main() reads its own
# file, finds a 12-byte footer (EMBD magic + .em length), loads the appended
# .em via load_em_bytes, and calls the entry. The bundler copies this exe
# to <output.exe> + appends the .em + footer.
add_executable(ember_stub_main examples/ember_stub_main.cpp)
target_link_libraries(ember_stub_main PRIVATE
    ember ember_frontend
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math
    ember_ext_sync ember_ext_lifecycle ember_ext_map
    ember_ext_io ember_ext_coroutine ${EMBER_CALL_RAW_LIB} ember_ext_gc)

# Shared bundler implementation. Both `ember bundle` and ember_bundle.exe call
# this one implementation, so compile/validation/footer policy cannot drift.
add_library(ember_bundler STATIC examples/ember_bundle.cpp)
target_compile_definitions(ember_bundler PRIVATE EMBER_BUNDLE_LIBRARY_ONLY)
target_link_libraries(ember_bundler PUBLIC
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math
    ember_ext_sync ember_ext_lifecycle ember_ext_map
    ember_ext_io ember_ext_coroutine ${EMBER_CALL_RAW_LIB} ember_ext_gc)
target_link_libraries(ember_cli PRIVATE ember_bundler)

# Thin compatibility front-end for scripts that invoke ember_bundle directly.
add_executable(ember_bundle examples/ember_bundle.cpp)
target_compile_definitions(ember_bundle PRIVATE EMBER_BUNDLE_MAIN_ONLY)
target_link_libraries(ember_bundle PRIVATE ember_bundler)

# Bundle the Ember-written compiler as a runnable preview artifact. The custom
# command uses the same production bundler/stub as `ember bundle`; FFI is
# explicit because emberc reads a source file and allocates executable memory.
# Built on every non-Apple native host (Windows, Linux x86-64, Linux AArch64);
# self_hosted/codegen.ember picks the target via the call_raw native arch.
# Skipped on macOS (plan_MACOS_ARM64.md Phase 7) and on cross builds that have
# no CMAKE_CROSSCOMPILING_EMULATOR (the bundler would be a foreign ELF).
if(NOT APPLE AND (NOT CMAKE_CROSSCOMPILING OR CMAKE_CROSSCOMPILING_EMULATOR))
set(EMBER_SELFHOST_PREVIEW ${CMAKE_CURRENT_BINARY_DIR}/ember_selfhost_preview.exe)
add_custom_command(
    OUTPUT ${EMBER_SELFHOST_PREVIEW}
    COMMAND ember_bundle
            ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/emberc.ember
            ${EMBER_SELFHOST_PREVIEW}
            --stub $<TARGET_FILE:ember_stub_main>
            --fn main --permissions ffi
    DEPENDS ember_bundle ember_stub_main
            ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/emberc.ember
            ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/full_pipeline.ember
            ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/lex.ember
            ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/parse.ember
            ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/sema.ember
            ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/codegen.ember
            ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/thin_ir.ember
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted
    COMMENT "Bundling ember_selfhost_preview.exe")
add_custom_target(ember_selfhost_preview ALL DEPENDS ${EMBER_SELFHOST_PREVIEW})

# Feed a zero-return subset program to the bundled preview through stdin. This
# exercises bundle loading, io file read, all four self-hosted stages, W^X
# executable creation, and execution of the generated main function.
add_test(NAME self_hosted_preview_smoke
    COMMAND ${CMAKE_COMMAND}
            -DPREVIEW_EXE=${EMBER_SELFHOST_PREVIEW}
            "-DEMULATOR=${EMBER_TEST_EMULATOR}"
            -DINPUT_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/preview_smoke_input.ember
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/selfhost_preview_smoke.cmake)
set_tests_properties(self_hosted_preview_smoke PROPERTIES TIMEOUT 60)
# GA-LANG-01: the self-hosted compiler agrees with the native compilers on a
# same-function throw (cg_compile_throw runs the throwing function's defers).
# Only same_fn: cross-frame semantics deliberately differ in the preview.
add_test(NAME self_hosted_preview_defer_on_throw_same_fn
    COMMAND ${CMAKE_COMMAND}
            -DPREVIEW_EXE=${EMBER_SELFHOST_PREVIEW}
            "-DEMULATOR=${EMBER_TEST_EMULATOR}"
            -DINPUT_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_defer_on_throw_same_fn.ember
            -DEXPECT=15 -DCHECK_BANNER=OFF
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/selfhost_preview_smoke.cmake)
set_tests_properties(self_hosted_preview_defer_on_throw_same_fn PROPERTIES TIMEOUT 60)
# GA-LANG-09: run the in-subset tests/lang/ allowlist through both native
# ember_cli and the bundled self-hosted preview.
add_test(NAME self_hosted_lang_allowlist
    COMMAND "${BASH_EXE}"
            ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/correctness_tests/run_lang_allowlist.sh
            ${EMBER_TEST_CLI}
            ${EMBER_SELFHOST_PREVIEW}
            "${EMBER_TEST_EMULATOR}")
set_tests_properties(self_hosted_lang_allowlist PROPERTIES TIMEOUT 300)
endif()

# End-to-end bundler test: bundle .ember scripts into standalone exes, run
# them, assert exit codes. Covers simple scripts, multi-function, imports,
# globals, natives, and malformed-bundle rejection. Receives the bundler +
# stub exe paths via $<TARGET_FILE:...>.
# bundler_test spawns bundled exes via CreateProcess/WaitForSingleObject — a
# Windows-only harness. plan_MACOS_ARM64.md Phase 7 ports the bundler to macOS
# (executable_path is already portable; the harness needs posix_spawn).
if(WIN32)
add_executable(bundler_test examples/bundler_test.cpp)
add_test(NAME bundler_test COMMAND bundler_test
    $<TARGET_FILE:ember_bundle> $<TARGET_FILE:ember_stub_main> $<TARGET_FILE:ember_cli>)
set_tests_properties(bundler_test PROPERTIES TIMEOUT 60)
endif()

# A bundle's raw code has no stack checks; the stub must turn a stack overflow into a clean trap (exit 70), not a crash.
if(NOT WIN32 AND NOT APPLE)
add_test(NAME bundle_stack_overflow COMMAND ${CMAKE_COMMAND}
    -DBUNDLER=$<TARGET_FILE:ember_bundle> -DSTUB=$<TARGET_FILE:ember_stub_main>
    -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/bundle/deep_recursion.ember -DOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}
    "-DEMULATOR=${EMBER_TEST_EMULATOR}"
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/bundle_stack_overflow.cmake)
set_tests_properties(bundle_stack_overflow PROPERTIES TIMEOUT 60)
endif()

# Family A: `ember test` — native test runner (classify + compile + run/sema-check
# every .ember file in tests/lang/). The CLI's built-in test command replaces
# the bash-only runner for non-bash environments; run_lang_tests.sh stays as
# the fallback (lang_suite ctest still invokes it). Runs from the source dir
# so tests/lang/ resolves + import paths work. --trust-test-flags (RV16):
# the repo's own corpus has fixtures whose `// flags: --ffi` header needs
# PERM_FFI; `ember test` honours such a permission-widening header only on
# this operator opt-in (without it the file fails, unrun).
add_test(NAME ember_test_cli COMMAND ember_cli test ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang
            --trust-test-flags
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
set_tests_properties(ember_test_cli PROPERTIES TIMEOUT 300)
if(EMBER_TEST_EMULATOR)
    set_tests_properties(ember_test_cli PROPERTIES TIMEOUT 1200)  # ~5-6 min solo under qemu-user
endif()
add_test(NAME ember_test_false_green
         COMMAND ${CMAKE_COMMAND} -DEMBER_CLI=${EMBER_TEST_CLI}
                 -DWORK=${CMAKE_CURRENT_BINARY_DIR}/ember_test_false_green
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/ember_test_false_green.cmake)
set_tests_properties(ember_test_false_green PROPERTIES TIMEOUT 60)

# An assert's text is printed once on the CLI trap line (no "(assertion failed)" after it).
add_test(NAME assert_text_once
         COMMAND ${CMAKE_COMMAND} -DEXE=${EMBER_TEST_CLI} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/runtime_trap_assert_text.ember
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/assert_text_once.cmake)
set_tests_properties(assert_text_once PROPERTIES TIMEOUT 60)

# End-to-end H12 regression: invoke the real CLI emit-em path, then load the
# artifact and inspect its nonzero initialized-global bytes.
add_executable(em_cli_emit_test examples/em_cli_emit_test.cpp)
target_link_libraries(em_cli_emit_test PRIVATE ember)
add_test(NAME em_cli_emit COMMAND em_cli_emit_test ${EMBER_TEST_CLI})
set_tests_properties(em_cli_emit PROPERTIES TIMEOUT 30)

# --debug (checked arithmetic) .em header flag + load policy: a module compiled in
# one mode is refused by a host running the other (plain IR and raw-code .em).
add_test(NAME em_debug_flag
    COMMAND "${BASH_EXE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/em_debug_flag_test.sh
            ${EMBER_TEST_CLI} ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang
            ${CMAKE_CURRENT_BINARY_DIR}/em_debug_flag_work)
set_tests_properties(em_debug_flag PROPERTIES TIMEOUT 120)

# ---- IR-backend (--passes) end-to-end execution gate ----
# Reusable driver that shells out to the real ember_cli.exe `run --passes` path
# and compares the process exit code to an expected value. Pins the
# loop-carried accumulator fix in src/thin_emit.cpp (load_int_vreg must reload a
# promoted VReg from its promoted callee-saved register, not its stale frame
# slot) so a regression (e.g. valid_unroll --passes dce returning 26 instead of
# 56, or a runtime-trap exit 70 from an infinite for-loop) is a CTest failure.
# Driver args: <ember_cli> <source.ember> <expected_exit> <passes_spec>.
add_executable(ember_passes_exec_test examples/ember_passes_exec_test.cpp)
target_link_libraries(ember_passes_exec_test PRIVATE ember)

add_executable(diagnostics_test examples/diagnostics_test.cpp)
target_include_directories(diagnostics_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME diagnostics COMMAND diagnostics_test)
add_executable(test_discovery_test examples/test_discovery_test.cpp)
target_link_libraries(test_discovery_test PRIVATE ember)
add_test(NAME test_discovery COMMAND test_discovery_test)
add_executable(budget_flags_test examples/budget_flags_test.cpp)
target_include_directories(budget_flags_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME budget_flags COMMAND budget_flags_test)
add_executable(lsp_framing_test examples/lsp_framing_test.cpp)
target_include_directories(lsp_framing_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME lsp_framing COMMAND lsp_framing_test)
add_executable(native_docs_test examples/native_docs_test.cpp)
target_link_libraries(native_docs_test PRIVATE ember)
add_test(NAME native_docs COMMAND native_docs_test)
add_executable(opt_levels_test examples/opt_levels_test.cpp)
target_include_directories(opt_levels_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_test(NAME opt_levels COMMAND opt_levels_test)
add_test(NAME ember_passes_unroll
    COMMAND ember_passes_exec_test ${EMBER_TEST_CLI}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_unroll.ember 56 dce)
add_test(NAME ember_passes_lsr
    COMMAND ember_passes_exec_test ${EMBER_TEST_CLI}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_lsr.ember 60 lsr)
add_test(NAME ember_passes_sccp
    COMMAND ember_passes_exec_test ${EMBER_TEST_CLI}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_sccp.ember 42 sccp)
set_tests_properties(ember_passes_unroll ember_passes_lsr ember_passes_sccp
    PROPERTIES TIMEOUT 30)

# Security-audit fix round: the tests/lang regressions below only exercise
# their bug with passes enabled (the lang suite runs every file with NO
# --passes, i.e. the tree-walker on Windows and emit_arm64 on macOS, where the
# unfixed code already passes). Each case pins one file + pass spec that
# reached the bug: emit_x64 / run_regalloc (x86ir), the TryCatch walk under
# --passes (x86tw F71), and the IR passes themselves (passes group). The spec
# is appended unquoted after `--passes`, so it may carry extra CLI flags
# (`tailcall --gc-env`, `--profile balanced --pass-seed N`). runtime_trap_*
# cases expect the recoverable-trap exit 70 (bounds-elim must not drop a
# needed check). An optional 5th argument is forwarded to the driver as the
# expected trap reason (FX40): an exit-70 case must then also report a
# RUNTIME TRAP line containing it.
function(ember_passes_case name file expected spec)
    add_test(NAME ember_passes_fix_${name}
        COMMAND ember_passes_exec_test ${EMBER_TEST_CLI}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/${file} ${expected} "${spec}"
                ${ARGN})
    set_tests_properties(ember_passes_fix_${name} PROPERTIES TIMEOUT 60)
endfunction()
# x86tw (F71): for-each / match / defer nested in try/catch under --passes.
ember_passes_case(ssa_dropped_slot_loop_phi valid_fix_ssa_dropped_slot_loop_phi.ember 42 ssa)
ember_passes_case(x86tw_try_nested valid_fix_x86tw_try_nested_constructs.ember 42 cse)
ember_passes_case(x86tw_handle_calls valid_fix_x86tw_handle_calls.ember 42 cse)
# x86ir (F2/F30/F31/F40/F41/F72/F114/F116): emit_x64 + run_regalloc.
foreach(t float_index_load global_narrow_fields global_slice_reassign
          licm_regalloc nan_compare slice_arg_homes try_regalloc)
    ember_passes_case(x86ir_${t} valid_fix_x86ir_${t}.ember 42 licm)
endforeach()
# Register allocation with the operand-aware code of JIT levels 1 and 2: `x = a + x` with x in a register.
foreach(l 0 1 2)
    ember_passes_case(operand_in_target_l${l} valid_fix_operand_in_target_register.ember 62 "constprop,cse,dce --jit-level ${l}")
    ember_passes_case(operand_in_target_full_l${l} valid_fix_operand_in_target_register.ember 62
        "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco --jit-level ${l}")
endforeach()
# A copy into a global carries a direction mark where other instructions name a value: the check after each pass must not read it.
foreach(t "ssa" "inline,ssa,constprop,forward,copyprop,instcombine,cse,gvn,licm,lsr,bounds-elim,boolbranch,dce,dse,simplifycfg,spill_elim,peephole"
          "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
    string(LENGTH "${t}" _ember_n)
    ember_passes_case(global_copy_mark_${_ember_n} valid_fix_array_copied_into_global.ember 62 "${t}")
endforeach()
ember_passes_case(x86ir_float_mod valid_fix_x86ir_float_mod.ember 45 licm)
# GA-LANG-03 (namespaced struct/enum types): full pass pipeline must match the no-pass result.
ember_passes_case(b3_ns_struct_qualified valid_ns_struct_qualified.ember 60 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_ns_struct_gc_qualified valid_ns_struct_gc_qualified.ember 31 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_ns_struct_bare_inside valid_ns_struct_bare_inside.ember 71 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_ns_same_name_two_namespaces valid_ns_same_name_two_namespaces.ember 32 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_len_slices valid_len_slices.ember 216 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_len_shadowing valid_len_shadowing.ember 41 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
# GCV-3: GC indexing under a collecting index/RHS. The Win64 tree-walker roots the owner (tw_gc_rooting ctest).
ember_passes_case(gc_index_call_collect_dce valid_gc_index_call_collect.ember 63 dce)
ember_passes_case(gc_index_call_collect_full valid_gc_index_call_collect.ember 63 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
# ssa must not promote a copy of a call result whose GC-rooted home the lowering zeroes (was a host SIGSEGV).
ember_passes_case(gc_root_ssa_copy_ssa valid_gc_root_ssa_call_result_copy.ember 109 ssa)
ember_passes_case(gc_root_ssa_copy_full valid_gc_root_ssa_call_result_copy.ember 109 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(gc_root_cse valid_gc_root_cse_home_clear.ember 36 cse)
ember_passes_case(gc_root_plain_word_ssa valid_gc_root_plain_word_after_ptr.ember 87 ssa)
ember_passes_case(gc_root_copybytes_field_ssa valid_gc_root_copybytes_field_snapshot.ember 37 ssa)
# Bug: ssa promoted the unrooted __delptr$ save past the GC-root home zeroing, making delete a no-op.
ember_passes_case(gc_delete_global_alias_ssa runtime_trap_gc_delete_global_alias.ember 70 "ssa" "use-after-free")
ember_passes_case(gc_delete_global_alias_scfc runtime_trap_gc_delete_global_alias.ember 70 "ssa,constprop,forward,copyprop" "use-after-free")
ember_passes_case(gc_delete_global_alias_full runtime_trap_gc_delete_global_alias.ember 70 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco" "use-after-free")
ember_passes_case(gc_delete_global_callee_ssa runtime_trap_gc_delete_global_callee.ember 70 "ssa" "use-after-free")
ember_passes_case(gc_delete_global_callee_scfc runtime_trap_gc_delete_global_callee.ember 70 "ssa,constprop,forward,copyprop" "use-after-free")
ember_passes_case(gc_delete_global_callee_full runtime_trap_gc_delete_global_callee.ember 70 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco" "use-after-free")
ember_passes_case(gc_delete_field_alias_ssa runtime_trap_gc_delete_field_alias.ember 70 "ssa" "use-after-free")
ember_passes_case(gc_delete_field_alias_scfc runtime_trap_gc_delete_field_alias.ember 70 "ssa,constprop,forward,copyprop" "use-after-free")
ember_passes_case(gc_delete_field_alias_full runtime_trap_gc_delete_field_alias.ember 70 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco" "use-after-free")
ember_passes_case(ssa_sibling_gc_struct_locals_ssa valid_fix_ssa_sibling_gc_struct_locals.ember 21 "ssa")
ember_passes_case(ssa_sibling_gc_struct_locals_full valid_fix_ssa_sibling_gc_struct_locals.ember 21 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
# delete evaluates its operand once and frees the object it named (index call runs once; collecting index).
ember_passes_case(gc_delete_once_full valid_gc_root_delete_once.ember 47 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_len_global_noncallable valid_len_global_noncallable.ember 15 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_len_user_fn valid_len_user_fn.ember 42 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_len_matchdefer valid_len_matchdefer.ember 73 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_len_const_ctx valid_len_const_ctx.ember 31 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_len_struct_fn_field valid_len_struct_fn_field.ember 47 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_ns_enum_qualified valid_ns_enum_qualified.ember 100 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_enum_guard_try valid_enum_guard_try.ember 63 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_ns_types_import valid_ns_types_import.ember 29 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_ns_types_fstring valid_ns_types_fstring.ember 42 "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
# Namespace-qualified global layout: same-named globals in namespace A / B / top level
# (different types + sizes) each get their own slot under the IR backend too.
foreach(spec dce licm cse,gvn)
    string(REPLACE "," "_" spec_id "${spec}")
    ember_passes_case(ns_globals_distinct_${spec_id} valid_ns_globals_same_name_distinct_types.ember 213 "${spec}")
    ember_passes_case(ns_globals_shadow_${spec_id} valid_ns_globals_shadow_toplevel.ember 77 "${spec}")
    ember_passes_case(ns_globals_k6_${spec_id} valid_ns_globals_k6_size_mismatch.ember 106 "${spec}")
    ember_passes_case(ns_globals_lambda_${spec_id} valid_ns_globals_lambda_bare.ember 62 "${spec}")
    ember_passes_case(ns_globals_const_slices_${spec_id} valid_ns_globals_const_and_slices.ember 147 "${spec}")
endforeach()
# Qualified globals survive the .em (v5 IR) round trip: emit-em, then run --load-em.
foreach(t "valid_ns_globals_same_name_distinct_types;213" "valid_ns_globals_shadow_toplevel;77"
          "valid_ns_globals_k6_size_mismatch;106" "valid_ns_globals_const_and_slices;147")
    list(GET t 0 t_name)
    list(GET t 1 t_exp)
    add_test(NAME ns_globals_em_${t_name}
        COMMAND ${CMAKE_COMMAND} -DEMBER_CLI=${EMBER_TEST_CLI}
                -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/${t_name}.ember
                -DOUT=${CMAKE_CURRENT_BINARY_DIR}/ns_globals_${t_name}.em -DEXPECT=${t_exp}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/ns_globals_em_roundtrip.cmake)
    set_tests_properties(ns_globals_em_${t_name} PROPERTIES TIMEOUT 60)
endforeach()
ember_passes_case(x86ir_tail_gc valid_fix_x86ir_tail_gc.ember 3 "tailcall --gc-env")
ember_passes_case(x86ir_early_return_bounds runtime_trap_fix_x86ir_early_return_bounds.ember 70 licm
    "bounds check")
# x86ir, round 3 (TC43 stack probes for a >1-page frame and a >1-page call
# stash; RV7 empty registered struct passed by value).
ember_passes_case(x86ir_big_frame_stash_probe valid_fix2_x86ir_big_frame_stash_probe.ember 42 licm)
ember_passes_case(x86ir_empty_struct_arg valid_fix3_x86_empty_struct_arg.ember 42 licm)
# LICM destination legality: multi-def ConstInt (&&, ||, ternary, ssa edge
# copies) must not be hoisted into the preheader.
ember_passes_case(licm_multidef valid_fix_licm_multidef_loops.ember 42 licm)
ember_passes_case(licm_multidef_default valid_fix_licm_multidef_loops.ember 42
    "constprop,forward,copyprop,instcombine,dce,licm,dse")
ember_passes_case(licm_multidef_ssa_sccp valid_fix_licm_multidef_loops.ember 42 "ssa,sccp,licm")
ember_passes_case(licm_multidef_full valid_fix_licm_multidef_loops.ember 42
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
# &&/||/ternary loop conditions whose operands the body mutates (arr[i] > 0, ||, ternary into an outer var).
ember_passes_case(licm_loopcond_sc valid_fix_licm_loopcond_sc.ember 42 licm)
ember_passes_case(licm_loopcond_sc_default valid_fix_licm_loopcond_sc.ember 42
    "constprop,forward,copyprop,instcombine,dce,licm,dse")
ember_passes_case(licm_loopcond_sc_ssa_sccp valid_fix_licm_loopcond_sc.ember 42 "ssa,sccp,licm")
ember_passes_case(licm_loopcond_sc_full valid_fix_licm_loopcond_sc.ember 42
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
# Typed-container (bounded list) loop conditions: c.len / pop(c) mutated by the condition and body.
ember_passes_case(licm_list_loops valid_fix_licm_list_loops.ember 42 licm)
ember_passes_case(licm_list_loops_default valid_fix_licm_list_loops.ember 42
    "constprop,forward,copyprop,instcombine,dce,licm,dse")
ember_passes_case(licm_list_loops_ssa_sccp valid_fix_licm_list_loops.ember 42 "ssa,sccp,licm")
ember_passes_case(licm_list_loops_full valid_fix_licm_list_loops.ember 42
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(licm_chain valid_licm_invariant_chain.ember 42 licm)
ember_passes_case(licm_chain_default valid_licm_invariant_chain.ember 42
    "constprop,forward,copyprop,instcombine,dce,licm,dse")
ember_passes_case(licm_chain_full valid_licm_invariant_chain.ember 42
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
# F-struct: struct_by_value benchmark (exact 120, not 1640) + 24B/64B structs
# under the full optimization pipeline via the real ember_cli --passes path.
ember_passes_case(fstruct_by_value valid_fstruct_by_value.ember 120
    "constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,sccp,spill_elim,peephole")
ember_passes_case(fstruct_abi_s24 valid_fstruct_abi_s24.ember 42
    "constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,sccp,spill_elim,peephole")
ember_passes_case(fstruct_abi_s64 valid_fstruct_abi_s64.ember 42
    "constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,sccp,spill_elim,peephole")
# ThinIR --passes parity for slice_bounds and string_decrypt (closing the
# final two Stage A IR-backend benchmark gaps).
ember_passes_case(slice_bounds valid_slice_bounds_passes.ember 42
    "constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,sccp,spill_elim,peephole")
ember_passes_case(string_decrypt valid_string_decrypt_passes.ember 42
    "constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,sccp,spill_elim,peephole")
# GA-LANG-04 sub-slicing (b3): each runnable/trapping fixture under bounds-elim alone and the full spec.
set(EMBER_B3_FULL_SPEC "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(b3_subslice_basic valid_subslice_basic.ember 0 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(b3_subslice_basic_be valid_subslice_basic.ember 0 "bounds-elim")
ember_passes_case(b3_subslice_order valid_subslice_order.ember 0 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(b3_subslice_order_be valid_subslice_order.ember 0 "bounds-elim")
ember_passes_case(b3_subslice_order_leaf valid_subslice_order_leaf.ember 0 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(b3_subslice_order_leaf_be valid_subslice_order_leaf.ember 0 "bounds-elim")
ember_passes_case(b3_subslice_const_bounds valid_subslice_const_bounds.ember 0 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(b3_subslice_const_bounds_be valid_subslice_const_bounds.ember 0 "bounds-elim")
ember_passes_case(b3_subslice_escape_ok valid_subslice_escape_ok.ember 0 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(b3_subslice_escape_ok_be valid_subslice_escape_ok.ember 0 "bounds-elim")
ember_passes_case(b3_subslice_const_read valid_subslice_const_read.ember 59 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(b3_subslice_const_read_be valid_subslice_const_read.ember 59 "bounds-elim")
ember_passes_case(b3_subslice_matchdefer valid_subslice_matchdefer.ember 0 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(b3_subslice_matchdefer_be valid_subslice_matchdefer.ember 0 "bounds-elim")
ember_passes_case(b3_subslice_loop_inrange valid_subslice_loop_inrange.ember 15 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(b3_subslice_loop_inrange_be valid_subslice_loop_inrange.ember 15 "bounds-elim")
ember_passes_case(b3_subslice_loop_hi_inrange valid_subslice_loop_hi_inrange.ember 15 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(b3_subslice_loop_hi_inrange_be valid_subslice_loop_hi_inrange.ember 15 "bounds-elim")
ember_passes_case(b3_subslice_trap_hi runtime_trap_subslice_hi.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(b3_subslice_trap_hi_be runtime_trap_subslice_hi.ember 70 "bounds-elim" "bounds check")
ember_passes_case(b3_subslice_trap_lo_gt_hi runtime_trap_subslice_lo_gt_hi.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(b3_subslice_trap_lo_gt_hi_be runtime_trap_subslice_lo_gt_hi.ember 70 "bounds-elim" "bounds check")
ember_passes_case(b3_subslice_trap_negative runtime_trap_subslice_negative.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(b3_subslice_trap_negative_be runtime_trap_subslice_negative.ember 70 "bounds-elim" "bounds check")
ember_passes_case(b3_subslice_trap_loop runtime_trap_subslice_loop.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(b3_subslice_trap_loop_be runtime_trap_subslice_loop.ember 70 "bounds-elim" "bounds check")
ember_passes_case(b3_subslice_trap_loop_hi runtime_trap_subslice_loop_hi.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(b3_subslice_trap_loop_hi_be runtime_trap_subslice_loop_hi.ember 70 "bounds-elim" "bounds check")
# GA-LANG-16 item 0 (typed containers step 1): zero-default globals and repeat literals under the full pipeline.
ember_passes_case(tc1_zero_global_all_types valid_zero_global_all_types.ember 42 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc1_zero_global_mutate valid_zero_global_mutate.ember 57 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc1_zero_local_loop_reentry valid_zero_local_loop_reentry.ember 0 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc1_repeat_local valid_repeat_local.ember 26 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc1_repeat_loop_reentry valid_repeat_loop_reentry.ember 0 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc1_repeat_global valid_repeat_global.ember 100 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc1_repeat_matchdefer valid_repeat_matchdefer.ember 33 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc1_repeat_constexpr_fn valid_repeat_constexpr_fn.ember 7 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc1_repeat_const_local valid_repeat_const_local.ember 21 "${EMBER_B3_FULL_SPEC}")
# GA-LANG-14 (typed containers step 2): bounded list declarations and initializers.
ember_passes_case(tc2_blist_decl valid_blist_decl.ember 78 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc2_blist_sizeof valid_blist_sizeof.ember 72 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc2_blist_struct_field valid_blist_struct_field.ember 36 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc2_blist_ns valid_blist_ns.ember 18 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc2_blist_const valid_blist_const.ember 2 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc2_blist_local_reentry valid_blist_local_reentry.ember 0 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_index valid_blist_index.ember 156 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_index_compound valid_blist_index_compound.ember 81 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_index_unsigned valid_blist_index_unsigned.ember 66 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_views valid_blist_views.ember 100 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_len_cap valid_blist_len_cap.ember 100 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_len_user_fn valid_blist_len_user_fn.ember 104 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_user_cap_fn valid_blist_user_cap_fn.ember 77 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_global_init valid_blist_global_init.ember 42 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_const_ref_not_folded valid_blist_const_ref_not_folded.ember 40 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_blist_index_matchdefer valid_blist_index_matchdefer.ember 29 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_view_index_fastpath valid_view_index_fastpath.ember 154 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc3_trap_index_past_len runtime_trap_blist_index_past_len.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc3_trap_index_past_len_be runtime_trap_blist_index_past_len.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc3_trap_index_negative runtime_trap_blist_index_negative.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc3_trap_index_negative_be runtime_trap_blist_index_negative.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc3_trap_write_past_len runtime_trap_blist_write_past_len.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc3_trap_write_past_len_be runtime_trap_blist_write_past_len.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc3_trap_view_past_len runtime_trap_blist_view_past_len.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc3_trap_view_past_len_be runtime_trap_blist_view_past_len.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc3_trap_view_index_hi runtime_trap_view_index_hi.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc3_trap_view_index_hi_be runtime_trap_view_index_hi.ember 70 "bounds-elim" "bounds check")
# GA-LANG-14 (typed containers step 4): bounded list builtins push / pop / insert / remove / remove_swap / clear.
ember_passes_case(tc4_blist_push_pop valid_blist_push_pop.ember 94 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_insert_remove valid_blist_insert_remove.ember 1 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_index_types valid_blist_index_types.ember 66 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_elem_shapes valid_blist_elem_shapes.ember 59 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_eval_order valid_blist_eval_order.ember 88 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_pop_struct_positions valid_blist_pop_struct_positions.ember 100 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_user_fn_collisions valid_blist_user_fn_collisions.ember 139 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_handle_field_collisions valid_blist_handle_field_collisions.ember 31 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_callee_pops_in_loop valid_blist_callee_pops_in_loop.ember 21 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_store_from_clearing_call valid_blist_store_from_clearing_call.ember 7 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_gc_box valid_blist_gc_box.ember 25 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_ops_matchdefer valid_blist_ops_matchdefer.ember 86 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_blist_constexpr_pop valid_blist_constexpr_pop.ember 49 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc4_trap_push_full runtime_trap_blist_push_full.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc4_trap_push_full_be runtime_trap_blist_push_full.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc4_trap_pop_empty runtime_trap_blist_pop_empty.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc4_trap_pop_empty_be runtime_trap_blist_pop_empty.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc4_trap_insert_full runtime_trap_blist_insert_full.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc4_trap_insert_full_be runtime_trap_blist_insert_full.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc4_trap_insert_past_len runtime_trap_blist_insert_past_len.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc4_trap_insert_past_len_be runtime_trap_blist_insert_past_len.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc4_trap_remove_oob runtime_trap_blist_remove_oob.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc4_trap_remove_oob_be runtime_trap_blist_remove_oob.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc4_trap_remove_empty runtime_trap_blist_remove_empty.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc4_trap_remove_empty_be runtime_trap_blist_remove_empty.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc4_trap_remove_swap_oob runtime_trap_blist_remove_swap_oob.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc4_trap_remove_swap_oob_be runtime_trap_blist_remove_swap_oob.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc4_trap_remove_negative runtime_trap_blist_remove_negative.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc4_trap_remove_negative_be runtime_trap_blist_remove_negative.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc5_foreach_fixed_array valid_foreach_fixed_array.ember 190 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc5_foreach_blist valid_foreach_blist.ember 98 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc5_foreach_blist_mutate valid_foreach_blist_mutate.ember 61 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc5_foreach_defer_continue valid_foreach_defer_continue.ember 45 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc5_foreach_matchdefer valid_foreach_matchdefer.ember 30 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc5_foreach_blist_coroutine valid_foreach_blist_coroutine.ember 66 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc5_trap_foreach_shrink runtime_trap_foreach_blist_shrink_index.ember 70 "${EMBER_B3_FULL_SPEC}" "bounds check")
ember_passes_case(tc5_trap_foreach_shrink_be runtime_trap_foreach_blist_shrink_index.ember 70 "bounds-elim" "bounds check")
ember_passes_case(tc7_const_capacity valid_const_capacity.ember 42 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc7_const_capacity_ns valid_const_capacity_ns.ember 12 "${EMBER_B3_FULL_SPEC}")
ember_passes_case(tc7_const_repeat_count valid_const_repeat_count.ember 65 "${EMBER_B3_FULL_SPEC}")
# F173 (emit_x64 CallTargetGuard checked a stale rax for a copied handle under
# cse/gvn). Also run on Apple ARM64 since the arm64 standalone-guard fix
# (RC23/RC49: the same program + cse/gvn used to hit a spurious BadCallTarget
# trap there). Linux x86-64 and AArch64 execute JIT code too.
if(WIN32 OR APPLE OR EMBER_LINUX_X64 OR EMBER_LINUX_ARM64)
    ember_passes_case(x86ir_call_target_guard_cse valid_fix_ci_x86ir_call_target_guard.ember 238 cse)
    ember_passes_case(x86ir_call_target_guard_gvn valid_fix_ci_x86ir_call_target_guard.ember 238 gvn)
endif()
# passes (F14, F38/F66, F84, F85, F86, F39/F127, F105, cse/forward fixes).
ember_passes_case(try_catch_scfg valid_fix_passes_try_catch_cfg.ember 117 simplifycfg)
ember_passes_case(try_catch_be valid_fix_passes_try_catch_cfg.ember 117 simplifycfg,bounds-elim)
ember_passes_case(try_catch_opt valid_fix_passes_try_catch_cfg.ember 117
    simplifycfg,constprop,forward,copyprop,instcombine,cse,dce,dse)
ember_passes_case(array_dce valid_fix_passes_array_literal_reads.ember 160 dce)
ember_passes_case(array_constprop valid_fix_passes_array_literal_reads.ember 160 constprop)
ember_passes_case(array_fcd valid_fix_passes_array_literal_reads.ember 160 forward,copyprop,dce)
ember_passes_case(gvn valid_fix_passes_gvn_joins.ember 123 gvn)
ember_passes_case(sccp valid_fix_passes_sccp_joins.ember 117 sccp)
ember_passes_case(instcombine valid_fix_passes_instcombine_imm.ember 164 instcombine)
ember_passes_case(instcombine_fci valid_fix_passes_instcombine_imm.ember 164 forward,copyprop,instcombine)
ember_passes_case(instcombine_fcid valid_fix_passes_instcombine_imm.ember 164 forward,copyprop,instcombine,dce)
foreach(seed 0 1 2 3 4 5 6 7)
    ember_passes_case(obf_balanced_${seed} valid_fix_passes_obf_split_address.ember 28
        "simplifycfg,constprop,forward,copyprop,instcombine,cse,dce,dse,str_encrypt,const_encode,block_split,opaque_pred,deadcode,mba_expand --profile balanced --pass-seed ${seed}")
endforeach()
ember_passes_case(oob_store_be runtime_trap_fix_passes_oob_store.ember 70 simplifycfg,bounds-elim)
foreach(t bound_too_big le iv_written negative_start)
    ember_passes_case(bounds_elim_${t} runtime_trap_fix_passes_bounds_elim_${t}.ember 70 bounds-elim)
    ember_passes_case(bounds_elim_lsr_${t} runtime_trap_fix_passes_bounds_elim_${t}.ember 70 lsr,unroll,bounds-elim)
endforeach()
ember_passes_case(lsr_after_forward_min valid_lsr_after_forward.ember 42 forward,lsr)
ember_passes_case(lsr_after_forward_d7 valid_lsr_after_forward.ember 42 "constprop,forward,copyprop,instcombine,dce,licm,dse,lsr")
# Counted-loop range facts: lsr rewrites signed `iv % 2^k` to `iv & (2^k-1)`
# only for a proven non-negative IV; every other Mod keeps trapping/behaving.
set(_ember_lsr_mod_specs
    "lsr"
    "ssa,lsr"
    "constprop,forward,copyprop,instcombine,dce,licm,dse,lsr"
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
set(_ember_lsr_mod_n 0)
foreach(spec IN LISTS _ember_lsr_mod_specs)
    ember_passes_case(lsr_mod_pow2_${_ember_lsr_mod_n} valid_lsr_mod_pow2.ember 42 "${spec}")
    foreach(t mod_negative mod_too_big unsigned_mod_too_big)
        ember_passes_case(lsr_mod_${t}_${_ember_lsr_mod_n} runtime_trap_fix_passes_bounds_elim_${t}.ember 70 "${spec}"
            "bounds check")
    endforeach()
    math(EXPR _ember_lsr_mod_n "${_ember_lsr_mod_n} + 1")
endforeach()
# bounds-elim rule R1 (counted-loop range proof, additive to the legacy matcher):
# every bounds-elim trap fixture must still trap under every spec, and the
# proven forms must still compute 42.
set(_ember_be_specs
    "bounds-elim"
    "ssa,bounds-elim"
    "lsr,unroll,bounds-elim"
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
file(GLOB _ember_be_traps RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/runtime_trap_fix_passes_bounds_elim_*.ember)
set(_ember_be_n 0)
foreach(spec IN LISTS _ember_be_specs)
    foreach(file IN LISTS _ember_be_traps)
        string(REGEX REPLACE "^runtime_trap_fix_passes_bounds_elim_(.*)\\.ember$" "\\1" _t "${file}")
        ember_passes_case(be_r1_${_t}_${_ember_be_n} ${file} 70 "${spec}" "bounds check")
    endforeach()
    math(EXPR _ember_be_n "${_ember_be_n} + 1")
endforeach()
set(_ember_be_valid_specs
    "bounds-elim"
    "ssa,bounds-elim"
    "licm,bounds-elim"
    "constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim"
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
set(_ember_be_n 0)
foreach(spec IN LISTS _ember_be_valid_specs)
    ember_passes_case(be_r1_forms_${_ember_be_n} valid_bounds_elim_forms.ember 42 "${spec}")
    math(EXPR _ember_be_n "${_ember_be_n} + 1")
endforeach()
# as-casts lower to Cast (not Move): a width-truncated IV must not be treated as range-proven for Mod->And.
foreach(spec "lsr" "ssa,bounds-elim,lsr" "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
    string(MD5 _h "${spec}")
    string(SUBSTRING "${_h}" 0 6 _h)
    ember_passes_case(lsr_mod_cast_${_h} valid_lsr_mod_cast_not_move.ember 120 "${spec}")
endforeach()
ember_passes_case(slice_bounds_full valid_slice_bounds_passes.ember 42
    "ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco")
ember_passes_case(cse_crossblock valid_defer_lifo.ember 0 cse)
ember_passes_case(cse_pair valid_lambda_no_capture.ember 84
    simplifycfg,constprop,forward,copyprop,instcombine,cse)
ember_passes_case(forward_narrow valid_fix_lower_foreach_struct.ember 42 forward)
# passes, second fix round: the final frame cap (THIN_MAX_FRAME_BYTES) after
# forward / obfuscation, chunked aggregate reads seen by dce/dse/constprop/
# cse/gvn, logical-shift folds, gvn over slice loops, forward's frame homes.
ember_passes_case(frame_cap_forward valid_fix2_passes_frame_cap.ember 241 forward)
ember_passes_case(frame_cap_obf valid_fix2_passes_frame_cap.ember 241
    "forward,copyprop,dce,subst,mba_expand,const_encode,opaque_pred,deadcode --profile balanced")
foreach(p dce dse constprop cse gvn)
    ember_passes_case(chunk_reads_${p} valid_fix_passes_chunk_reads.ember 42 ${p})
endforeach()
ember_passes_case(shr_fold_constprop valid_fix_passes_shr_fold.ember 42 constprop)
ember_passes_case(shr_fold_sccp valid_fix_passes_shr_fold.ember 42 sccp)
ember_passes_case(gvn_slice_loops valid_fix_passes_gvn_slice_loops.ember 42 gvn)
ember_passes_case(forward_home valid_fix_passes_forward_home.ember 42 forward)
# passes, round 3: R3/RV13 (forward/copyprop must not extend a value past a
# write of its own home; block_split charges the F121 private homes it creates
# to the frame budget, near THIN_MAX_FRAME_BYTES) and R2-1 (a guarded fn-handle
# call whose argument holds lambda calls behind folded control flow).
set(_ember_r3_obf_passes
    "simplifycfg,constprop,forward,copyprop,instcombine,cse,dce,dse,str_encrypt,const_encode,block_split,opaque_pred,deadcode,mba_expand")
ember_passes_case(forward_home_budget_forward valid_fix3_passes_forward_home_budget.ember 151 forward)
ember_passes_case(forward_home_budget_fcp valid_fix3_passes_forward_home_budget.ember 151 forward,copyprop)
ember_passes_case(forward_home_budget_light valid_fix3_passes_forward_home_budget.ember 151
    "constprop,forward,copyprop,instcombine,dce,dse,const_encode,mba_expand --profile light")
ember_passes_case(forward_home_budget_balanced valid_fix3_passes_forward_home_budget.ember 151
    "${_ember_r3_obf_passes} --profile balanced")
ember_passes_case(forward_home_budget_heavy valid_fix3_passes_forward_home_budget.ember 151
    "${_ember_r3_obf_passes} --profile heavy")
ember_passes_case(split_home_budget_balanced valid_fix3_passes_split_home_budget.ember 144
    "${_ember_r3_obf_passes} --profile balanced")
# split_home_budget_heavy is a NO-REGRESSION run, not RV13 coverage: on the
# pre-RV13 tree the heavy profile never overflowed the frame on this workload
# (this file at the default seed and --pass-seed 0..17; a gen_split_home.py
# K x L grid up to the no-pass frame cap at the default seed; the four
# closest-to-cap grid files at --pass-seed 0..9), while balanced did.
# split_home_budget_balanced above is the end-to-end RV13 split-cost test.
ember_passes_case(split_home_budget_heavy valid_fix3_passes_split_home_budget.ember 144
    "${_ember_r3_obf_passes} --profile heavy")
ember_passes_case(guard_lambda_balanced valid_fix2_passes_guard_lambda_arg.ember 55
    "${_ember_r3_obf_passes} --profile balanced")
ember_passes_case(guard_lambda_constprop_scfg valid_fix2_passes_guard_lambda_arg.ember 55 constprop,simplifycfg)
ember_passes_case(guard_lambda_sccp_scfg valid_fix2_passes_guard_lambda_arg.ember 55 sccp,simplifycfg)
# Stage 2/3 N1: leaf inlining (`inline`) end-to-end CLI gates.
ember_passes_case(inline_leaf valid_inline_leaf.ember 173 inline)
ember_passes_case(inline_leaf_opt valid_inline_leaf.ember 173
    inline,constprop,forward,copyprop,instcombine,dce,simplifycfg,peephole)
ember_passes_case(inline_compose valid_inline_compose.ember 199
    inline,constprop,forward,copyprop,instcombine,dce,simplifycfg,peephole)
ember_passes_case(inline_recursion_skip valid_inline_recursion_skip.ember 142
    inline,simplifycfg,dce)
ember_passes_case(inline_opt_validation optimization_validation.ember 177
    inline,constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,bounds-elim,sccp,unroll,spill_elim,peephole,lsr)
# GA-LANG-01: throw runs pending defers, under the optimizer (passes decline or
# serialize around the unwind pads). The lang suite runs with no passes.
foreach(t "same_fn;15" "cross_frame;215" "nested;42" "loop;33" "defer_throws;9" "depth;200")
    list(GET t 0 t_name)
    list(GET t 1 t_exp)
    ember_passes_case(defer_on_throw_${t_name}_ci valid_defer_on_throw_${t_name}.ember ${t_exp}
        "constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,bounds-elim,sccp,unroll,spill_elim,peephole,lsr")
    ember_passes_case(defer_on_throw_${t_name}_cse valid_defer_on_throw_${t_name}.ember ${t_exp} "cse,gvn,tailcall")
endforeach()
ember_passes_case(defer_on_throw_unhandled_ci runtime_trap_defer_on_throw_unhandled.ember 70
    "constprop,forward,dse,simplifycfg,sccp" "divide by zero")
# GA-LANG-01: the .em v5 round trip (validate_catch_balance + landing validators
# accept the unwind pads; the loaded module behaves like the source).
foreach(t "valid_defer_on_throw_same_fn;15" "valid_defer_on_throw_cross_frame;215"
          "valid_defer_on_throw_nested;42" "valid_defer_on_throw_loop;33"
          "valid_defer_on_throw_defer_throws;9")
    list(GET t 0 t_name)
    list(GET t 1 t_exp)
    add_test(NAME defer_on_throw_em_${t_name}
        COMMAND ${CMAKE_COMMAND} -DEMBER_CLI=${EMBER_TEST_CLI}
                -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/${t_name}.ember
                -DOUT=${CMAKE_CURRENT_BINARY_DIR}/${t_name}.em -DEXPECT=${t_exp}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/ns_globals_em_roundtrip.cmake)
endforeach()
# Stage 2/3 ThinIR optimizer completion: SSA-lite (ssa/mem2reg) + inlining
# (inline) + self-recursive tail-call optimization (tco) composed with the
# full optimization pipeline.
ember_passes_case(stage3_ssa_tco valid_ssa_tco_pipeline.ember 177
    ssa,tco,constprop,forward,copyprop,instcombine,dce,simplifycfg,sccp,peephole)
ember_passes_case(stage3_opt_validation optimization_validation.ember 177
    ssa,inline,tco,constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,bounds-elim,sccp,unroll,spill_elim,peephole,lsr)
# RC-19 (round 3b): R3-1 / RV12 guarded fn-handle call through a copied handle
# (forward + block-local copyprop renamed the CallTargetGuard but not the
# CallIndirect; checked execution rejected the value-correct IR, rc 2). The
# lang suite runs the fixture without passes only; these run the recipes.
ember_passes_case(guard_copied_handle_fcp valid_fix3_passes_guard_copied_handle.ember 84 forward,copyprop)
# GA-COMP-02: sccp must keep the Move that is a call handle (it used to make a ConstInt the guard no longer named)
ember_passes_case(guard_copied_handle_fcs valid_fix3_passes_guard_copied_handle.ember 84 forward,copyprop,sccp)
ember_passes_case(guard_copied_handle_sccp valid_fix3_passes_guard_copied_handle.ember 84 sccp)
ember_passes_case(guard_copied_handle_light valid_fix3_passes_guard_copied_handle.ember 84
    "constprop,forward,copyprop,instcombine,dce,dse,const_encode,mba_expand --profile light")
ember_passes_case(guard_copied_handle_balanced valid_fix3_passes_guard_copied_handle.ember 84
    "${_ember_r3_obf_passes} --profile balanced")
ember_passes_case(guard_copied_handle_heavy valid_fix3_passes_guard_copied_handle.ember 84
    "${_ember_r3_obf_passes} --profile heavy")
set_tests_properties(
    ember_passes_fix_x86ir_big_frame_stash_probe ember_passes_fix_x86ir_empty_struct_arg
    ember_passes_fix_forward_home_budget_forward ember_passes_fix_forward_home_budget_fcp
    ember_passes_fix_forward_home_budget_light ember_passes_fix_forward_home_budget_balanced
    ember_passes_fix_forward_home_budget_heavy ember_passes_fix_split_home_budget_balanced
    ember_passes_fix_split_home_budget_heavy ember_passes_fix_guard_lambda_balanced
    ember_passes_fix_guard_lambda_constprop_scfg ember_passes_fix_guard_lambda_sccp_scfg
    ember_passes_fix_guard_copied_handle_fcp ember_passes_fix_guard_copied_handle_light
    ember_passes_fix_guard_copied_handle_balanced ember_passes_fix_guard_copied_handle_heavy
    PROPERTIES TIMEOUT 120)

# ---- Family C: ember pipe + ember live CLI regression ----
# End-to-end test harness for the two Family C CLI subcommands (docs/ROADMAP.md
# Family C) added in examples/ember_cli.cpp. Invokes the real ember_cli.exe as
# a subprocess and verifies the exit code + stdout of: pipe 2-stage (exit 60),
# pipe 3-stage (exit 810), pipe empty stream (exit 0), pipe missing module
# module (exit 2), pipe through a .em-bundled stage (exercises the bundler),
# live tick loop (tick 1:11/2:12/3:13), and live file-change (v1->overwrite v2
# mid-run -> stdout has both + a reload marker). The test .ember scripts +
# pipe configs live in tests/features/ (not tests/lang/, so `ember test` does
# not scan them). The harness takes <ember_cli> <source_dir> so it can resolve
# tests/features/ paths.
# ember_cli_pipe_live_test drives the CLI as a subprocess via CreateProcess — a
# Windows-only harness. plan_MACOS_ARM64.md: port to posix_spawn/popen later.
if(WIN32)
add_executable(ember_cli_pipe_live_test examples/ember_cli_pipe_live_test.cpp)
add_test(NAME ember_cli_pipe_live COMMAND ember_cli_pipe_live_test
    $<TARGET_FILE:ember_cli> ${CMAKE_CURRENT_SOURCE_DIR})
set_tests_properties(ember_cli_pipe_live PROPERTIES TIMEOUT 60)
endif()

# ---- binding ABI correctness suite (BINDING_API.md Sec 4) ----
# Pins the script->native Win64 call ABI (struct-by-value arg <=8B,
# struct-by-value return >8B hidden-pointer, >4-arg stack spill, f32 in xmm
# slot-parallel, slice as ptr+len two words, mixed int+float slot-parallel)
# so a future tree-walker->SSA-IR refactor cannot silently break it. The
# codegen is already correct; this is the regression net. Registers FRESH
# host fns via BindingBuilder (src/binding_builder.hpp) + links the six core
# ember_ext_* (the vec extension's vec3_new handle-return is exercised as a
# struct-return-path comparison in test [2b], and the math extension's sqrt
# as a second f32 pin in test [4b]). Independent of the parallel extension
# refactor: ABI-under-test natives are registered here, not in extension .cpp.
# binding_abi_test pins the script->native Win64 call ABI via MinGW GNU-asm x64
# thunks + aligned_trap — Windows-only. plan_MACOS_ARM64.md: an AAPCS64 binding
# ABI proof test is a later parity task (Phase 2/6).
if(WIN32)
add_executable(binding_abi_test examples/binding_abi_test.cpp)
target_link_libraries(binding_abi_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
add_test(NAME binding_abi COMMAND binding_abi_test)
endif()
# No add_test here: a smoke test needs a script asset, coordinated separately
# (the lang_suite worker owns the script-driven tests). The target building
# cleanly + `ember_cli run <file> --fn main` working IS the validation gate
# (see examples/ember_cli.cpp header for the run contract).

# Windows: ember's jit_memory uses VirtualAlloc/FlushInstructionCache.
# MinGW links kernel32 by default; MSVC pulls it via the default UCRT libs.
# Be explicit for portability when consumed by other projects.
if(WIN32)
    target_link_libraries(ember PUBLIC kernel32)
endif()

# ---- v0.6 benchmark harness: ember (native JIT) vs AngelScript (bytecode interpreter) ----
# Fetches/builds the AngelScript SDK (thirdparty/sdk/, fetched separately), compiles its
# 41 source files into a static lib, then links the bench harness that runs the same
# workload in both and reports the ratio. The categorical difference under test:
# ember compiles to native x86-64 (no dispatch-decode loop), AngelScript interprets
# bytecode. SSA-lite IR + linear-scan allocation remain a benchmark-gated future refactor.
if(WIN32 AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sdk/angelscript/source/as_atomic.cpp)
    file(GLOB AS_SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sdk/angelscript/source/*.cpp)
    add_library(angelscript STATIC ${AS_SOURCES})
    target_include_directories(angelscript PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sdk/angelscript/include
        ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/sdk/angelscript/source)
    if(MSVC)
        target_compile_options(angelscript PRIVATE /wd4100 /wd4456 /wd4244 /wd4267)
    else()
        target_compile_options(angelscript PRIVATE -w)
    endif()

    add_executable(bench_ember_vs_as examples/bench_ember_vs_as.cpp)
    target_link_libraries(bench_ember_vs_as PRIVATE
        ember ember_frontend ember_import
        ember_ext_vec ember_ext_math
        angelscript)
    if(WIN32)
        target_link_libraries(bench_ember_vs_as PRIVATE kernel32)
    endif()
    add_test(NAME bench_ember_vs_as COMMAND bench_ember_vs_as)
    set_tests_properties(bench_ember_vs_as PROPERTIES TIMEOUT 300)

endif()

# ---- per-path codegen bench harness (docs/spec/BENCHMARK_SYSTEM_DESIGN.md) ----
# The evidence-gathering infra the codegen-optimization gate is gated on
# (docs/planning/DESIGN.md §9: "no speculative optimization before the bench
# proves it matters"; docs/spec/COMPILER_PIPELINE.md §5 defers SSA-lite IR +
# linear-scan regalloc until "stronger benchmarks show where Ember is slow").
# A CONSUMER of the existing JIT (no src/ changes), the v0_4_hardening_test /
# bench_ember_vs_as shape: compiles each path fn in BOTH safety-off and safety-on
# modes, times warmup+N-iters (fresh checkpoint per iter, min/median/p99 stats),
# and times a g++ -O2 baseline DLL doing the SAME work, reporting the ember/g++-O2
# ratio per path. The g++ -O2 baseline (bench/baseline_paths.cpp) is compiled to a
# DLL at BUILD time by the custom command below (ctest path) OR at runtime by
# bench/run_bench.sh (ad-hoc path) — either way, stale-probe discipline: from
# source each build/run, never a checked-in binary.
# PASS = ran + wrote results (the bench_ember_vs_as shape), NEVER an assertion on
# a ratio — fails only on a compile/run/IO error. TIMEOUT 600 covers the g++ -O2
# baseline compile + the 24 timed cells. See bench/run_bench.sh.
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/bench/bench_codegen_paths.cpp)
    # bench_codegen_paths: Windows (LoadLibrary) and Linux (dlopen). macOS is
    # excluded (plan_MACOS_ARM64.md: bench parity on macOS is a later task).
    if(WIN32 OR (UNIX AND NOT APPLE))
    if(WIN32)
        set(EMBER_BENCH_BASELINE_EXT dll)
    else()
        set(EMBER_BENCH_BASELINE_EXT so)
    endif()
    set(EMBER_BENCH_BASELINE_LIB ${CMAKE_CURRENT_BINARY_DIR}/baseline_paths.${EMBER_BENCH_BASELINE_EXT})
    add_executable(bench_codegen_paths bench/bench_codegen_paths.cpp)
    target_include_directories(bench_codegen_paths PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/bench)  # bench_output_names.hpp (deterministic results naming)
    target_link_libraries(bench_codegen_paths PRIVATE
        ember ember_frontend ember_import
        ember_ext_vec ember_ext_quat ember_ext_mat
        ember_ext_string ember_ext_array ember_ext_math ember_ext_opt)
    if(WIN32)
        target_link_libraries(bench_codegen_paths PRIVATE kernel32)
    else()
        target_link_libraries(bench_codegen_paths PRIVATE ${CMAKE_DL_LIBS})
    endif()
    endif()
    # Build the g++ -O2 baseline DLL from source at BUILD time (stale-probe
    # discipline: recompiled each build, never a checked-in binary). Uses the
    # same MinGW g++ CMake selected as CMAKE_CXX_COMPILER, with the anti-fold
    # flags (-fno-tree-vectorize / -fno-tree-loop-distribute-patterns) so the
    # baseline measures the scalar codegen path, not vectorization.
    # Windows/MinGW (.dll) and Linux/GCC (.so) only; on macOS/clang (.dylib, no
    # -fno-tree-loop-distribute-patterns) the baseline is not built
    # (plan_MACOS_ARM64.md: bench parity is a later task).
    if(WIN32 OR (UNIX AND NOT APPLE))
    add_custom_command(
        OUTPUT ${EMBER_BENCH_BASELINE_LIB}
        COMMAND ${CMAKE_CXX_COMPILER} -O2 -std=c++17 -shared -fPIC
                -fno-tree-vectorize -fno-tree-loop-distribute-patterns
                ${CMAKE_CURRENT_SOURCE_DIR}/bench/baseline_paths.cpp
                -o ${EMBER_BENCH_BASELINE_LIB}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/bench/baseline_paths.cpp
        COMMENT "g++ -O2 baseline DLL for per-path bench"
        VERBATIM)
    add_custom_target(bench_baseline_dll
        DEPENDS ${EMBER_BENCH_BASELINE_LIB})
    add_dependencies(bench_codegen_paths bench_baseline_dll)
    # PASS = ran + wrote results (the bench_ember_vs_as shape), NEVER an assertion
    # on a ratio — fails only on a compile/run/IO error. Run in the build dir so
    # the DLL path resolves + results_*.csv/.md land in the build dir (gitignored).
    add_test(NAME bench_codegen_paths COMMAND bench_codegen_paths
        "${EMBER_BENCH_BASELINE_LIB}")
    set_tests_properties(bench_codegen_paths PROPERTIES TIMEOUT 600
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    endif()
endif()

# bench_codegen_paths_selftest — focused CTest for the F-irsafe-contradiction
# contract: make_paths() must mark all 10 benchmark paths (including
# slice_bounds, string_decrypt, and struct_by_value) ir_safe=true. Runs
# bench_codegen_paths --selftest, which calls make_paths() and asserts the
# flags WITHOUT loading the baseline DLL or timing anything.
# bench_codegen_paths_selftest reuses the bench_codegen_paths executable, which is
# gated above (Windows + Linux), so the selftest matches. macOS excluded.
# plan_MACOS_ARM64.md: bench parity on macOS is a later task.
if(WIN32 OR (UNIX AND NOT APPLE))
add_test(NAME bench_codegen_paths_selftest COMMAND bench_codegen_paths --selftest)
set_tests_properties(bench_codegen_paths_selftest PROPERTIES TIMEOUT 30)
endif()

# bench_output_names_test — focused coverage for the benchmark results-artifact
# naming fix (bench/bench_output_names.hpp). A manual --passes run and the
# CTest-registered no-passes run previously clobbered each other's CWD-relative
# results_codegen_paths.csv/.md. The helper makes the names deterministic and
# distinct on passes_flag; this test pins that invariant without running the
# 60-second harness (header-only, links no ember libs).
add_executable(bench_output_names_test examples/bench_output_names_test.cpp)
add_test(NAME bench_output_names COMMAND bench_output_names_test)
set_tests_properties(bench_output_names PROPERTIES TIMEOUT 30)

# These correctness/integration tests do not use AngelScript. Keep only the
# actual comparison benchmark conditional on SDK availability.
add_executable(v0_6_lifecycle_test examples/v0_6_lifecycle_test.cpp)
target_link_libraries(v0_6_lifecycle_test PRIVATE
    ember ember_frontend ember_import ember_ext_vec ember_ext_math)
if(WIN32)
    target_link_libraries(v0_6_lifecycle_test PRIVATE kernel32)
endif()
add_test(NAME v0_6_lifecycle COMMAND v0_6_lifecycle_test)

add_executable(v0_6_hot_reload_test examples/v0_6_hot_reload_test.cpp)
target_link_libraries(v0_6_hot_reload_test PRIVATE
    ember ember_frontend ember_import ember_ext_vec ember_ext_math)
if(WIN32)
    target_link_libraries(v0_6_hot_reload_test PRIVATE kernel32)
endif()
add_test(NAME v0_6_hot_reload COMMAND v0_6_hot_reload_test)

# frontend_robustness_test: crash vectors reachable from script source —
# native-stack exhaustion in sema/lowering (8 MB and 512 KB thread stacks),
# recursive AST teardown, import scanning inside raw strings/comments and
# non-regular import targets, per-function frame budget, reload_function
# rollback on a throwing sema, else-if chains, locale-independent floats.
add_executable(frontend_robustness_test tests/frontend_robustness_test.cpp)
target_link_libraries(frontend_robustness_test PRIVATE
    ember ember_frontend ember_import ember_ext_string)
if(WIN32)
    target_link_libraries(frontend_robustness_test PRIVATE kernel32)
endif()
add_test(NAME frontend_robustness COMMAND frontend_robustness_test)
# The small parts a load was made faster with, each against a plain model: operator levels, keywords, the compact vectors, tokens, one mapping for many functions.
add_executable(load_speed_parts_test tests/load_speed_parts_test.cpp)
target_link_libraries(load_speed_parts_test PRIVATE ember ember_frontend)
add_test(NAME load_speed_parts COMMAND load_speed_parts_test)
set_tests_properties(frontend_robustness PROPERTIES TIMEOUT 120)
# no_memory_test: the tree of a program is taken down, and lists and maps refuse to grow, while operator new fails.
add_executable(no_memory_test tests/no_memory_test.cpp)
target_link_libraries(no_memory_test PRIVATE ember ember_frontend Threads::Threads)
add_test(NAME no_memory COMMAND no_memory_test)
set_tests_properties(no_memory PROPERTIES TIMEOUT 60)

# ---- Security-audit fix round: C++ regression gates ----
# Each pins fixes that a single tests/lang script cannot express (host-built
# tables, hand-built IR, lowering-only refusals, host CLIs as subprocesses).
# Portable unless noted; the tests gate their own arch-specific sections.
#   sema_fix               F19, F4, F48, F99, F47 stride, K2, K6 (sema/layout/
#                          initializer level, no JIT)
#   fix_lower_failclosed   F57/K6 (no index*8 global fallback), F78, F97
#   peephole_smartimm_boundary  F87 (SmartImm only at real imm64 sites)
#   passes_fix_regression  F14, F38, F39, F66, F88, F127, F143, F144 (IR level)
#   x86tw_native_abi       F34, F73, F74, F194 (x86-64 only; SKIPs elsewhere)
#   fix_engine_keyed       F29, F58, F69, F130, F139, F150, F180-F182, F185
add_executable(sema_fix_test tests/sema_fix_test.cpp)
target_link_libraries(sema_fix_test PRIVATE ember ember_frontend)
add_test(NAME sema_fix COMMAND sema_fix_test)

# Broken container programs (nested has, get, index, len, pop and wrong names):
# run a small fixed generated set through tokenize + parse + sema in one process,
# asserting zero crashes and zero internal hidden-global (`__tc$L`) leaks.
add_executable(broken_run tests/hostile/broken_run.cpp)
target_link_libraries(broken_run PRIVATE
    ember ember_frontend
    ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string ember_ext_array ember_ext_math
    ember_ext_io ember_ext_gc ember_ext_coroutine ember_ext_thread)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME hostile_broken_gen
             COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/hostile/gen_broken.py
                     --seed 1 --count 400 --out ${CMAKE_CURRENT_BINARY_DIR}/hostile_broken.txt)
    set_tests_properties(hostile_broken_gen PROPERTIES FIXTURES_SETUP hostile_broken)
    add_test(NAME hostile_broken
             COMMAND broken_run --quiet ${CMAKE_CURRENT_BINARY_DIR}/hostile_broken.txt)
    set_tests_properties(hostile_broken PROPERTIES FIXTURES_REQUIRED hostile_broken TIMEOUT 120)
endif()

# GA-LANG-07 stage 1: the missing-variant warning reaches the CLI user (exit 42 = the
# fixture's own result; the match is non-exhaustive but still compiles and runs)
add_test(NAME match_missing_variant_warning
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_match_missing_variant_warns.ember)
set_tests_properties(match_missing_variant_warning PROPERTIES
    PASS_REGULAR_EXPRESSION ":[0-9]+:[0-9]+: match on enum 'Color' is not exhaustive: missing variant\\(s\\) Blue")

# A parse error inside nested braces is one message: the rest of the broken statement (its `else`, the lines after it) is skipped.
add_test(NAME parse_recovery_one_message
         COMMAND ${CMAKE_COMMAND} -DEXE=${EMBER_TEST_TOOL_DIR}/sema_check -DWANT=1
                 -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/invalid_parse_recovery_nested_else.ember
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/count_messages.cmake)
set_tests_properties(parse_recovery_one_message PROPERTIES TIMEOUT 60)

# A loop that removes from the list or map it walks warns; another list in the loop, or this one after it, does not.
add_test(NAME foreach_remove_warning
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_foreach_remove_while_walking.ember)
set_tests_properties(foreach_remove_warning PROPERTIES
    PASS_REGULAR_EXPRESSION ":6:23: this loop walks 'xs' and `remove` changes it while it is walked: the loop skips an element or stops early; collect what to remove first and remove after the loop, or walk with a `while` loop and an index")
add_test(NAME foreach_remove_map_warning
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_foreach_remove_while_walking_map.ember)
set_tests_properties(foreach_remove_map_warning PROPERTIES
    PASS_REGULAR_EXPRESSION ":7:23: this loop walks 'm' and `remove` changes it while it is walked")
add_test(NAME foreach_remove_no_warning
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_foreach_remove_after_walk.ember)
set_tests_properties(foreach_remove_no_warning PROPERTIES FAIL_REGULAR_EXPRESSION "this loop walks")
add_test(NAME foreach_remove_leave_no_warning
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_foreach_remove_then_leave.ember)
set_tests_properties(foreach_remove_leave_no_warning PROPERTIES FAIL_REGULAR_EXPRESSION "this loop walks")
add_test(NAME foreach_resize_warning
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_foreach_resize_while_walking.ember)
set_tests_properties(foreach_resize_warning PROPERTIES PASS_REGULAR_EXPRESSION "this loop walks 'xs' and `resize` changes it")
add_test(NAME condition_assign_warning
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_condition_assign_bool.ember)
set_tests_properties(condition_assign_warning PROPERTIES PASS_REGULAR_EXPRESSION "this if condition sets a variable with `=`, so it is always the same: write `==` to compare")

# Phase 1 follow-up: a bare array/list/repeat size name that resolves to a global/namespace const
# while a local or parameter of the same name is in scope warns (non-fatal) instead of staying silent.
add_test(NAME size_name_shadow_warning
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_size_name_shadow_warns.ember)
set_tests_properties(size_name_shadow_warning PROPERTIES
    PASS_REGULAR_EXPRESSION ":9:16: size 'N' resolves to global const 'N' \\(4\\), not the local or parameter 'N' in scope")
add_test(NAME size_name_no_shadow
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/valid_size_name_no_shadow.ember)
set_tests_properties(size_name_no_shadow PROPERTIES FAIL_REGULAR_EXPRESSION "resolves to global const")

# GA-DIAG: inside a namespace `f()` means M::f first; the warning names both (the fixture's result is the exit code 111)
add_test(NAME ns_inner_function_first_warning
         COMMAND ember_cli run ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang/runtime_ns_inner_function_first.ember)
set_tests_properties(ns_inner_function_first_warning PROPERTIES
    PASS_REGULAR_EXPRESSION "inside namespace 'M', 'f\\(\\)' now means 'M::f\\(\\)' \\(before, the top-level 'f\\(\\)' won\\)")

# slice-of-stack-local escape safety Stage 2 (C3 native `retains` metadata + C5
# inter-procedural borrow/retain analysis, fn-handle + cross-module fail-closed)
add_executable(slice_escape_stage2_test tests/slice_escape_stage2_test.cpp)
target_link_libraries(slice_escape_stage2_test PRIVATE ember ember_frontend)
add_test(NAME slice_escape_stage2 COMMAND slice_escape_stage2_test)

add_executable(fix_lower_failclosed_test tests/fix_lower_failclosed_test.cpp)
target_link_libraries(fix_lower_failclosed_test PRIVATE ember ember_frontend ember_ed25519)
add_test(NAME fix_lower_failclosed COMMAND fix_lower_failclosed_test)
add_executable(list_frame_test tests/list_frame_test.cpp)
target_link_libraries(list_frame_test PRIVATE ember ember_frontend ember_ed25519)
add_test(NAME list_frame COMMAND list_frame_test)

add_executable(peephole_smartimm_boundary_test tests/peephole_smartimm_boundary_test.cpp)
target_link_libraries(peephole_smartimm_boundary_test PRIVATE ember ember_frontend)
add_test(NAME peephole_smartimm_boundary COMMAND peephole_smartimm_boundary_test)

add_executable(num_convert_test tests/num_convert_test.cpp)
add_test(NAME num_convert COMMAND num_convert_test)

add_executable(passes_fix_regression_test tests/passes_fix_regression_test.cpp)
target_link_libraries(passes_fix_regression_test PRIVATE
    ember ember_frontend ember_ext_opt ember_ext_obf)
target_compile_definitions(passes_fix_regression_test PRIVATE
    EMBER_LANG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/lang")
add_test(NAME passes_fix_regression COMMAND passes_fix_regression_test)

# the gvn pass on a function of thousands of ifs: bounded memory (no copy of its tables for every block of the dominator chain)
add_executable(gvn_size_test tests/gvn_size_test.cpp)
target_link_libraries(gvn_size_test PRIVATE ember ember_frontend ember_ext_opt)
add_test(NAME gvn_size COMMAND gvn_size_test)
set_tests_properties(gvn_size PROPERTIES TIMEOUT 300)

add_executable(x86tw_native_abi_test tests/x86tw_native_abi_test.cpp)
target_link_libraries(x86tw_native_abi_test PRIVATE ember ember_frontend ember_import)
add_test(NAME x86tw_native_abi COMMAND x86tw_native_abi_test)

add_executable(fix_engine_keyed_test tests/fix_engine_keyed_test.cpp)
target_link_libraries(fix_engine_keyed_test PRIVATE
    ember ember_frontend ember_import ember_ext_gc)
add_test(NAME fix_engine_keyed COMMAND fix_engine_keyed_test)
# fix2_interp_lifecycle_tick (interp, second round): Part A (TickResult
# accounting when nothing is entered) on every target. Part B (a real keyed
# tick) compiles only for GNU x86-64 non-Linux and has never been executed, so
# it is compiled out (FIX2_SKIP_PART_B) until a Win64 run confirms it.
add_executable(fix2_interp_lifecycle_tick_test tests/fix2_interp_lifecycle_tick_test.cpp)
target_link_libraries(fix2_interp_lifecycle_tick_test PRIVATE ember ember_frontend ember_ext_lifecycle)
target_compile_definitions(fix2_interp_lifecycle_tick_test PRIVATE FIX2_SKIP_PART_B)
add_test(NAME fix2_interp_lifecycle_tick COMMAND fix2_interp_lifecycle_tick_test)
set_tests_properties(fix2_interp_lifecycle_tick PROPERTIES TIMEOUT 60)
# Repair-pass gates:
#   x86tw_repair           x86 tree-walker repair items (portable; [2d], [3], [6] x86-only)
#   regalloc_save_slot     x86ir R7 (host-independent)
#   x86ir_emit_repair      x86ir R2/R3/R5/R6/R8 (emit-only, never executes x86 bytes)
add_executable(x86tw_repair_test tests/x86tw_repair_test.cpp)
target_link_libraries(x86tw_repair_test PRIVATE ember ember_frontend ember_ed25519)
target_compile_definitions(x86tw_repair_test PRIVATE EMBER_LANG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/lang")
add_test(NAME x86tw_repair COMMAND x86tw_repair_test)

add_executable(regalloc_save_slot_test tests/regalloc_save_slot_test.cpp)
target_link_libraries(regalloc_save_slot_test PRIVATE ember ember_frontend)
add_test(NAME regalloc_save_slot COMMAND regalloc_save_slot_test)

add_executable(x86ir_emit_repair_test tests/x86ir_emit_repair_test.cpp)
target_link_libraries(x86ir_emit_repair_test PRIVATE ember ember_frontend)
add_test(NAME x86ir_emit_repair COMMAND x86ir_emit_repair_test)
set_tests_properties(sema_fix fix_lower_failclosed peephole_smartimm_boundary
    passes_fix_regression x86tw_native_abi fix_engine_keyed
    x86tw_repair regalloc_save_slot x86ir_emit_repair PROPERTIES TIMEOUT 120)

# fix_hosts_cli (POSIX: fork/execv/waitpid): K5 host_signature_ok, K6 host
# globals layout, and F0/F42/F120/F15/F145/F147/F118/F90/F140/F160/F89/F148
# end to end through the real ember_cli and the bundler stub.
if(NOT WIN32)
    add_executable(fix_hosts_cli_test tests/fix_hosts_cli_test.cpp)
    target_link_libraries(fix_hosts_cli_test PRIVATE ember ember_frontend)
    # vst_dsp_harness / game_host: its RC13 and FX17 checks run those binaries
    # (they failed or were skipped when only ember_cli/ember_stub_main had
    # been built).
    add_dependencies(fix_hosts_cli_test ember_cli ember_stub_main vst_dsp_harness game_host)
    add_test(NAME fix_hosts_cli COMMAND fix_hosts_cli_test
             ${EMBER_TEST_CLI} $<TARGET_FILE:ember_stub_main>)
    set_tests_properties(fix_hosts_cli PROPERTIES TIMEOUT 300)
    # The code blocks of the first guide page and of the README are run (docs/guide/01-getting-started.md).
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME guide_blocks COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/guide_blocks_test.py
                 ${EMBER_TEST_CLI} ${CMAKE_CURRENT_SOURCE_DIR})
        add_test(NAME guide_blocks_broken_block COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/guide_blocks_test.py
                 ${EMBER_TEST_CLI} ${CMAKE_CURRENT_SOURCE_DIR} --break)
        # control: verifies the broken first block fails specifically with a printlnx error while the other blocks pass
        set_tests_properties(guide_blocks guide_blocks_broken_block PROPERTIES TIMEOUT 120)
        add_test(NAME cli_helpers_e2e COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_helpers_e2e_test.py
                 ${EMBER_TEST_CLI} "${EMBER_TEST_TOOL_DIR}/sema_check" ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(cli_helpers_e2e PROPERTIES TIMEOUT 120)
    endif()
    if(EMBER_TEST_EMULATOR)
        # Bundled exes are foreign ELFs: the test prefixes them with this.
        set_tests_properties(fix_hosts_cli PROPERTIES
            ENVIRONMENT "EMBER_TEST_EMULATOR=${EMBER_TEST_EMULATOR}" TIMEOUT 900)
    endif()
endif()

# Native JIT hosts with POSIX coroutines (the configurations these were verified on):
#  - conc_fix_regression: GcHeap/ext_gc fail-safes, HotReloadDomain pins and
#    the --gc-env script regressions (F35-F37, F44-F46, F49, F59, F60, F62,
#    F68, F81 collection count) run through ember_cli; the lang runner never
#    passes --gc-env, so this is their only gate.
#  - self_hosted_correctness: native vs self-hosted (emberc.ember) differential
#    corpus + subset/struct-param rejections (F153).
if(EMBER_APPLE_ARM64 OR EMBER_LINUX_X64 OR EMBER_LINUX_ARM64)
    add_executable(conc_fix_regression_test tests/conc_fix_regression_test.cpp)
    target_link_libraries(conc_fix_regression_test PRIVATE
        ember_ext_gc ember_ext_coroutine ember_ext_thread ember_frontend ember ember_ed25519)
    add_dependencies(conc_fix_regression_test ember_cli)
    add_test(NAME conc_fix_regression COMMAND conc_fix_regression_test ${EMBER_TEST_CLI})
    set_tests_properties(conc_fix_regression PROPERTIES TIMEOUT 300)

    add_test(NAME self_hosted_correctness
        COMMAND "${BASH_EXE}" ${CMAKE_CURRENT_SOURCE_DIR}/self_hosted/correctness_tests/run_correctness.sh
                ${EMBER_TEST_CLI})
    set_tests_properties(self_hosted_correctness PROPERTIES TIMEOUT 600)
endif()

add_executable(game_host examples/game_host.cpp)
target_link_libraries(game_host PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(game_host PRIVATE kernel32)
else()
    # R3-1: game_host runs on a pthread with a big stack (pthread_attr_setstacksize).
    find_package(Threads REQUIRED)
    target_link_libraries(game_host PRIVATE Threads::Threads)
endif()
add_test(NAME game_host_integration COMMAND game_host
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/scripts/game_logic.ember")

add_executable(float_global_regression examples/float_global_regression.cpp)
target_link_libraries(float_global_regression PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(float_global_regression PRIVATE kernel32)
endif()
add_test(NAME float_global_regression COMMAND float_global_regression)

# array_lit_test - pins array-literal expressions (chunk c2): fixed-array
# construction `let arr: i64[3] = [1,2,3];` and slice construction
# `let s: i64[] = [1,2,3];`. Compiles tiny .ember probes through the full
# pipeline and reads the i64 return directly via C (a non-circular direct-
# value probe - NOT an in-language comparison). A reverted LetStmt-init /
# eval() slice / sema type-bake fix turns this red. Pure language features
# (no native calls), so links only the core libs (independent of the
# extension refactor). Mirrors float_global_regression's link shape.
add_executable(array_lit_test examples/array_lit_test.cpp)
target_link_libraries(array_lit_test PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(array_lit_test PRIVATE kernel32)
endif()
add_test(NAME array_lit COMMAND array_lit_test)

# field_of_index_test - pins the C1 fix: `arr[i].field` on a struct array /
# slice (FieldExpr { base: IndexExpr { arr, i }, field }). Before the fix,
# both backends only handled a bare-Ident base for struct field reads; the
# tree-walker emitted nothing and the thin IR returned VReg 0, so
# `arr[0].a` silently returned 0/garbage. This probe compiles tiny .ember
# sources through the full tree-walker pipeline and reads the i64/f64
# return directly via C (non-circular direct-value probe, matching
# array_lit_test's shape). Pure language features (no native calls), so
# links only the core libs. Covers fixed-array + slice bases, zero and
# non-zero indices, zero and non-zero field offsets, and the f64 movsd
# load path.
add_executable(field_of_index_test examples/field_of_index_test.cpp)
target_link_libraries(field_of_index_test PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(field_of_index_test PRIVATE kernel32)
endif()
add_test(NAME field_of_index COMMAND field_of_index_test)

# constexpr_test - Tier 1 constexpr fn evaluation. A `constexpr fn` called
# with all-constant args is const-evaluated at sema time; the call site is
# rewritten to an IntLit before codegen. Covers basic fold, recursion (fib),
# constexpr in expressions / global inits, while/for loops + mutation inside
# constexpr fns, runtime fallback (non-const arg), nested constexpr calls,
# compound assignment, and `priv constexpr fn`. Pure language features (no
# natives), so links only the core libs — matching field_of_index_test's shape.
add_executable(constexpr_test examples/constexpr_test.cpp)
target_link_libraries(constexpr_test PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(constexpr_test PRIVATE kernel32)
endif()
add_test(NAME constexpr COMMAND constexpr_test)

# static_assert_test - Tier 1 compile-time assertion (static_assert(cond, msg)).
# A passing assertion (cond folds to true at sema time) is ELIDED (no codegen);
# a failing one (folds to false) is a sema compile error carrying msg; a
# non-constant condition is a sema compile error. Covers top-level + in-body
# positions, constexpr-fn conditions (the cross-feature fold), logical
# operators (&&/||/!) over compile-time comparisons, and non-bool / non-const
# rejections. Pure language features (no natives), so links only the core
# libs — matching constexpr_test's shape.
add_executable(static_assert_test examples/static_assert_test.cpp)
target_link_libraries(static_assert_test PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(static_assert_test PRIVATE kernel32)
endif()
add_test(NAME static_assert COMMAND static_assert_test)

# typed_enum_test - Tier 1 typed enums (enum E : T) + enum-from-constexpr-expr.
# `enum Color : i32 { ... }` makes Color a real type backed by i32: a
# Color-typed binding accepts Color::Variant values, rejects raw ints (int->
# enum), and widens to a backing int (enum->int, return c from an i64 fn). A
# variant's explicit value may be a constexpr fn call (resolve_enums folds it
# before the const-check). Covers typed-enum let/match/param/global, u8 + i64
# backings, enum->int implicit + explicit (as) widening, enum-from-constexpr
# (zero-arg + with-args), and the three sema rejections (int->enum, enum
# mismatch, non-integer backing). Pure language features (no natives), so
# links only the core libs — matching constexpr_test's shape.
add_executable(typed_enum_test examples/typed_enum_test.cpp)
target_link_libraries(typed_enum_test PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(typed_enum_test PRIVATE kernel32)
endif()
add_test(NAME typed_enum COMMAND typed_enum_test)

# type_stress_test - auto type-detection stress suite. A programmatic
# companion to tests/lang/valid_type_stress.ember + sema_invalid_type_narrow.ember
# / sema_invalid_type_edge.ember: compiles small probes through the full
# parse->sema->codegen->finalize->call pipeline and asserts either the i64
# return (positive probe) or sema REJECTION (negative probe). Covers every
# integer width/signedness, typed enums, floats, and the constexpr-fold
# interaction across the full usage chain (decl -> assign -> binop -> arg ->
# return -> cast -> index -> match -> native). Also pins the three bugs the
# suite was built to find: [B1] f32->f64 implicit widening (was rejected),
# [B2] typed-enum variant literal narrowing/signedness (was silently
# accepted), [B3] binary bitwise on floats (was silently accepted). Pure
# language features (no natives), so links only the core libs.
add_executable(type_stress_test examples/type_stress_test.cpp)
target_link_libraries(type_stress_test PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(type_stress_test PRIVATE kernel32)
endif()
add_test(NAME type_stress COMMAND type_stress_test)

# codegen_opt_test - pins the Stage 1 codegen-optimization peephole + local
# regalloc rewrites' VALUE EQUIVALENCE (docs/spec/CODEGEN_OPTIMIZATION_DESIGN.md §4.7).
# For each rewrite, compiles the SAME source with the Stage-1 flags OFF and ON,
# calls both, asserts identical return values. The rewritten bytes differ but
# the computed value is identical. Also pins flags-OFF = byte-identical (the
# gate's "no flag-day rewrite" discipline) and flags-ON = bytes differ where a
# rewrite applies (the flag is not a silent no-op). Links only the core libs
# (the probes are pure int arithmetic, no natives) — independent of the
# extension refactor and of F2's em-signed work.
add_executable(codegen_opt_test examples/codegen_opt_test.cpp)
target_link_libraries(codegen_opt_test PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(codegen_opt_test PRIVATE kernel32)
endif()
add_test(NAME codegen_opt COMMAND codegen_opt_test)

# thin_ir_test - Stage A c5 (IL-.em): the IR-backend CORRECTNESS GATE. Models
# the Stage 1 gate (codegen_opt_test): a compile(src, ir_on, ...) helper that
# runs the full pipeline with CodeGenCtx::enable_ir_backend set, captures
# main's pre-finalize bytes, finalizes, installs the dispatch table; a
# call0_i64 / call_i64_i64_i64 caller; the ck() assertion macro. Three
# assertion classes: (1) flags-OFF = byte-identical (the flag is inert when
# off — the default tree-walker path is unchanged); (2) flags-ON =
# value-equivalent (compile each corpus source both ways, call main, assert
# identical i64 returns — covers int arith/overflow, comparisons, short-
# circuit, control flow, break/continue, recursion, script + native calls,
# slices, structs, strings, defer, cast, ternary); (3) the flag actually runs
# (ir-on bytes differ from off; lower_function produces a non-empty
# ThinFunction). Links the SIX standard extensions (vec quat mat string array
# math) so the corpus can use array/string/math natives, matching sema_check's
# link line. The flag is default-off everywhere (ember_cli + engine helpers do
# NOT set it), so the lang suite is unaffected and stays 268/0/0.
add_executable(thin_ir_test examples/thin_ir_test.cpp)
target_link_libraries(thin_ir_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string ember_ext_array ember_ext_math)
if(WIN32)
    target_link_libraries(thin_ir_test PRIVATE kernel32)
endif()
add_test(NAME thin_ir COMMAND thin_ir_test WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# thin_ir_struct_test - Stage A c1 (IL-.em): pins the thin three-address IR
# data-structure CONTRACT that the lowering (c2) and the emit (c3) will
# independently implement against. Builds a small fib-shaped ThinFunction BY
# HAND (no parser/sema/lowering) and asserts the invariants c2 produces and
# c3 consumes: blocks non-empty + blocks[0] entry + every block terminated +
# VReg 0 sentinel + dump() non-empty and names the fn. Links only the core
# `ember` lib (thin_ir.cpp / dump() live there; no frontend symbols used) so
# it is independent of the extension refactor and of F2 — a pure data-struct
# pin, disjoint from c2/c3's new files (thin_lower / thin_emit).
add_executable(thin_ir_struct_test examples/thin_ir_struct_test.cpp)
target_link_libraries(thin_ir_struct_test PRIVATE ember)
add_test(NAME thin_ir_struct COMMAND thin_ir_struct_test)

# thin_ir_struct_abi_test - F-struct: cross-ABI struct-by-value end-to-end gate
# (0B..64B structs, int/float/mixed/odd/nested, struct_by_value==120, full
# --passes optimization pipeline + regalloc, .em v5 IR blob v4 roundtrip, and
# fail-closed v5 security validation incl. StructLitInit combined-offset check).
add_executable(thin_ir_struct_abi_test examples/thin_ir_struct_abi_test.cpp)
target_link_libraries(thin_ir_struct_abi_test PRIVATE
    ember ember_frontend
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math
    ember_ext_opt)
if(WIN32)
    target_link_libraries(thin_ir_struct_abi_test PRIVATE kernel32)
endif()
add_test(NAME thin_ir_struct_abi COMMAND thin_ir_struct_abi_test)
set_tests_properties(thin_ir_struct_abi PROPERTIES TIMEOUT 60)

# thin_ir_slice_string_test - ThinIR --passes parity for slice_bounds and
# string_decrypt across no-passes, 7-pass bench pipeline + regalloc, full
# Stage 3 pipeline + regalloc, .em v5 IR roundtrip, and OOB trap preservation.
add_executable(thin_ir_slice_string_test examples/thin_ir_slice_string_test.cpp)
target_link_libraries(thin_ir_slice_string_test PRIVATE
    ember ember_frontend
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math
    ember_ext_opt)
if(WIN32)
    target_link_libraries(thin_ir_slice_string_test PRIVATE kernel32)
endif()
add_test(NAME thin_ir_slice_string COMMAND thin_ir_slice_string_test)
set_tests_properties(thin_ir_slice_string PROPERTIES TIMEOUT 60)

# keyed_dispatch_math - Red 1 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
# §14.3): the versioned reference affine dispatch permutation's property/
# bijection/bounds/domain-separation/wrong-key gate. Pins determinism,
# exhaustive bijection+bounds for every domain size 2..KEYED_DISPATCH_MAX_DOMAIN_SIZE,
# route words 0 and UINT64_MAX, first/last ordinals, multiple keys/salts/
# strategy versions, domain-separated pinned vectors, many wrong keys,
# hard-coded golden vectors, distinct build/runtime wrapper parity, and
# structured ExtensionResult/ExtensionError rejection of invalid sizes/
# ordinals. Cross-checks the production helper against an INDEPENDENT
# reimplementation of the spec written in the test (two implementations of
# one spec, exhaustively cross-checked). Links only the core `ember` lib
# (keyed_dispatch.* lives there, same self-contained discipline as thin_ir.cpp
# / thin_ir_ser.cpp). Registered with ctest below.
#
# (These keyed-dispatch Red gates used to be built WITHOUT add_test "so the
# filtered suite count stays 67"; nothing - not CI, not ctest - then ran them.
# Now: the portable ones are registered everywhere; the ones that EXECUTE keyed
# code only where keyed execution exists, Win64 x86-64 (engine.cpp keyed
# thunks; em_loader.cpp EMBER_LOADER_KEYED_CALLS).)
add_executable(keyed_dispatch_math examples/keyed_dispatch_math_test.cpp)
target_link_libraries(keyed_dispatch_math PRIVATE ember)
add_test(NAME keyed_dispatch_math COMMAND keyed_dispatch_math)
set_tests_properties(keyed_dispatch_math PROPERTIES TIMEOUT 120)

# module_layout_test - Red 3 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
# §5, §9.2, §14.3): the logical/physical module-layout planner gate. Pins
# canonical-classifier fingerprints (Red 2), domain grouping by module/
# visibility/calling-mode/ABI-fingerprint/label, golden logical-to-physical
# placements under two pinned target route words (cross-checked against an
# independent salt/route-word oracle + the Red 1 permute helper), deterministic
# repeat builds, different keyed layouts, dense logical identity, exact
# ABI/visibility/label isolation, one ABI-compatible padding entry per keyed
# domain, singleton-real-function domains with physical count two, wrong-key
# per-domain in-range + same-metadata safety (NOT a global-range assertion),
# strict negatives (duplicate/non-dense slots, missing routes, overlapping/OOB
# placements, missing/duplicate padding, inconsistent counts, cross-ABI/
# cross-visibility membership, oversized domains, empty modules), disabled
# identity layout (slot i -> physical i, counts match, no padding), and the
# configured KeyedDispatchRegistry (implicit-keyed-v1) with structured
# diagnostics. Links ember (keyed_dispatch.* — Red 1 helper) + ember_frontend
# (dispatch_abi.* — Red 2 classifier, module_layout.* — Red 3 planner). Registered with ctest below.
add_executable(module_layout_test examples/module_layout_test.cpp)
target_link_libraries(module_layout_test PRIVATE ember ember_frontend)
add_test(NAME module_layout COMMAND module_layout_test)
set_tests_properties(module_layout PROPERTIES TIMEOUT 120)

# keyed_dispatch_runtime - Red 4 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
# §2.4, §5.5, §7.3, §10, §14.2, §14.3, §14.5, §14.6): the runtime resolver +
# immutable module dispatch record gate. Pins correct-key pinned physical-index
# vectors, many wrong keys (including 0 and UINT64_MAX) with per-domain in-range
# + same-ABI/visibility/mode/label membership (NOT a global-range assertion),
# alternate/padding selection, malformed-record null/OOB safety with no OOB
# read, null/unfinalized entry rejection + strict publish_keyed, strict
# whole-record validation, identity-mode legacy behavior preservation,
# TrapReason::KeyedDispatchPadding + its stable string, and the §14.6 no-key-
# storage schema assertion (no expected key / fingerprint / digest / verifier /
# predecoded permutation in the record). Cross-checks the production resolver
# against an INDEPENDENT resolution oracle. Links ember (keyed_dispatch.* —
# Red 1 helper, context.hpp — TrapReason, dispatch_table.hpp —
# KeyedDispatchStorage) + ember_frontend (module_layout.* — Red 3 planner, Red
# 4 record/resolver/C-ABI helper). Registered with ctest below.
add_executable(keyed_dispatch_runtime examples/keyed_dispatch_runtime_test.cpp)
target_link_libraries(keyed_dispatch_runtime PRIVATE ember ember_frontend)
add_test(NAME keyed_dispatch_runtime COMMAND keyed_dispatch_runtime)
set_tests_properties(keyed_dispatch_runtime PROPERTIES TIMEOUT 120)

# keyed_dispatch_outer_thunk - Red 5 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
# §6, §9.8, §10.3, §14.2, §14.3): the keyed outer thunk / provider boundary /
# ModuleInstance / safe keyed host-call API gate. Pins the §6 key lifecycle and
# the §9.8 / §14.2 mandatory buckets: the provider is invoked exactly once per
# outer call and never for recursive/nested script edges; provider failure
# prevents entry; r14 contains the supplied context_t*; r15 contains the
# transient route word throughout direct recursion and native re-entry; the
# caller's original r14/r15 are restored; transient r15 is cleared before
# restoring the caller value on normal and trapped exits; route words 0 and
# UINT64_MAX work; try/throw/catch preserves the keyed r15 invariant (slot 5
# restore); and two concurrent callers using different providers do not share
# route state. Links ember (keyed_dispatch.* — Red 1, context.hpp, engine.* —
# Red 5 thunks, dispatch_table.hpp, key_provider.* — Red 5 provider/adapter)
# + ember_frontend (module_layout.* — Red 3/4, module_instance.hpp — Red 5,
# codegen.* — the keyed CodeGenCtx, regalloc.* — r15 exclusion, the standard
# six-extension harness for native registration). Registered with ctest below.
add_executable(keyed_dispatch_outer_thunk examples/keyed_dispatch_outer_thunk_test.cpp)
target_link_libraries(keyed_dispatch_outer_thunk PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math)
# It EXECUTES keyed calls through the keyed outer/re-entry thunks, which exist
# only on Win64 x86-64 (elsewhere they throw "not supported on this target" and
# the harness aborts), so it is a ctest entry on WIN32 only.
if(WIN32 OR EMBER_TARGET_IS_LINUX_X64)
    if(WIN32)
        target_link_libraries(keyed_dispatch_outer_thunk PRIVATE kernel32)
    endif()
    add_test(NAME keyed_dispatch_outer_thunk COMMAND keyed_dispatch_outer_thunk)
    set_tests_properties(keyed_dispatch_outer_thunk PROPERTIES TIMEOUT 120)
endif()

# keyed_dispatch_codegen - Red 6 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
# §9.4, §14.3, §14.2): the same-module keyed call lowering gate for BOTH the
# tree-walker backend and the Thin IR backend. Pins direct calls, recursive
# calls, indirect function handles, and lambda calls through both backends;
# mixed GP/XMM argument cases; depth accounting (balanced, no leak); correct-
# key routing; safe wrong-key alternate/padding routing (no crash, in-domain,
# KeyedDispatchPadding trap); logical handle stability (handle is a logical
# slot, never a physical slot); edge route words 0 and UINT64_MAX; and
# identity-layout behavior/bytes when CodeGenCtx::keyed_dispatch is null (the
# disabled path is byte-identical to legacy, no resolver address in the
# bytes). Links ember (keyed_dispatch.* — Red 1, context.hpp, engine.* — Red 5
# thunks, dispatch_table.hpp) + ember_frontend (module_layout.* — Red 3/4,
# codegen.* — the keyed CodeGenCtx, thin_lower.*, thin_emit.*, dispatch_abi.*).
# Registered with ctest below.
# keyed_dispatch_codegen_test uses Win32 SEH (AddVectoredExceptionHandler) for
# crash-detection — Windows-only harness. plan_MACOS_ARM64.md Phase 5/8: port to
# sigaction (SIGSEGV/SIGBUS) when keyed dispatch runs on arm64.
if(WIN32)
add_executable(keyed_dispatch_codegen examples/keyed_dispatch_codegen_test.cpp)
target_link_libraries(keyed_dispatch_codegen PRIVATE ember ember_frontend ember_import)
    target_link_libraries(keyed_dispatch_codegen PRIVATE kernel32)
    add_test(NAME keyed_dispatch_codegen COMMAND keyed_dispatch_codegen)
    set_tests_properties(keyed_dispatch_codegen PROPERTIES TIMEOUT 120)
endif()

# keyed_dispatch_modules - Red 7 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
# §9.7, §10, §14.2, §14.3): the module registry + cross-module call gate for
# keyed dispatch. Pins atomic ModuleDispatchRecord publication (one
# release/acquire pointer update), stable module IDs across same-name reload,
# separate logical/physical slot counts, keyed→keyed + keyed→identity +
# legacy→identity direct cross-module calls, legacy→keyed rejection at
# codegen, correct/wrong route words with same-ABI/padding safety, cross-module
# handles retaining (module_id, logical_slot) identity, concurrent readers
# observing coherent generations only, unsupported strategy/mode rejection,
# logical/physical count mismatch rejection, and legacy identity byte/behavior
# preservation. Links ember (keyed_dispatch.* — Red 1, context.hpp, engine.* —
# Red 5 thunks, dispatch_table.hpp, module_registry.* — Red 7 atomic
# publication) + ember_frontend (module_layout.* — Red 3/4, module_instance.hpp
# — Red 5, codegen.* — the keyed CodeGenCtx + cross-module lowering,
# thin_lower.*, thin_emit.*, dispatch_abi.*, module_linker.hpp). Registered with ctest below.
# keyed_dispatch_modules_test uses Win32 SEH for crash-detection — Windows-only
# harness (see keyed_dispatch_codegen above). plan_MACOS_ARM64.md Phase 5/8.
if(WIN32)
add_executable(keyed_dispatch_modules examples/keyed_dispatch_modules_test.cpp)
target_link_libraries(keyed_dispatch_modules PRIVATE ember ember_frontend ember_import)
    target_link_libraries(keyed_dispatch_modules PRIVATE kernel32)
    add_test(NAME keyed_dispatch_modules COMMAND keyed_dispatch_modules)
    set_tests_properties(keyed_dispatch_modules PROPERTIES TIMEOUT 120)
endif()

# thin_ir_ser_test - Stage B c1b (IL-.em): the IR SERIALIZER round-trip gate.
# Hand-builds a ThinFunction + uses the real lower_function path (fib) to
# prove serialize->deserialize->validate->re-emit->execute works end-to-end,
# then malformed-blob rejection (bad magic, truncated, invalid ThinOp, OOB
# target, no terminator, empty blob). Links ember (thin_ir_ser/em_type_codec/
# thin_ir) + ember_frontend (lower_function/emit_x64/sema).
add_executable(thin_ir_ser_test examples/thin_ir_ser_test.cpp)
target_link_libraries(thin_ir_ser_test PRIVATE ember ember_frontend)
if(WIN32)
    target_link_libraries(thin_ir_ser_test PRIVATE kernel32)
endif()
add_test(NAME thin_ir_ser COMMAND thin_ir_ser_test)

# em_redteam_audit_test - regression tests for the .em format red-team audit
# (docs/audit/EM_FORMAT_RED_TEAM_2026-07-11.md). Tests FIX 2 (PERM_FFI
# load-side enforcement, both v3 raw-x86 + v5 IR paths) and FIX 3 (raw-x86
# v1-v4 rejected by default, v5 accepted). FIX 1 (frame_size=0) is tested in
# thin_ir_ser_test.cpp. Links ember + ember_frontend (loader + writer + v5
# IR re-emit path + lowering).
add_executable(em_redteam_audit_test examples/em_redteam_audit_test.cpp)
target_link_libraries(em_redteam_audit_test PRIVATE ember ember_frontend)
if(WIN32)
    target_link_libraries(em_redteam_audit_test PRIVATE kernel32)
endif()
add_test(NAME em_redteam_audit COMMAND em_redteam_audit_test)

# em_v5_ir_test - Stage B c3 (IL-.em): the v5 IR .em end-to-end integration
# test. Compiles a function via the IR path (lower_function), serializes to a
# v5 .em (write_em_file_v5), loads it (load_em_file deserializes + validates +
# re-emits + exec page), and asserts value-equivalence. Then malformed-blob
# rejection: bad magic, truncated, empty, unknown native name -> load returns
# false with NO exec page. Links ember + ember_frontend (the loader's v5 IR
# re-emit path is in ember_frontend).
add_executable(em_v5_ir_test examples/em_v5_ir_test.cpp)
target_link_libraries(em_v5_ir_test PRIVATE ember ember_frontend)
if(WIN32)
    target_link_libraries(em_v5_ir_test PRIVATE kernel32)
endif()
add_test(NAME em_v5_ir COMMAND em_v5_ir_test)

# ember_pass_test - Stage C: the composable pass system infrastructure test.
# Pins the pass manager, registry, pipeline parser, instrumentation,
# PreservedAnalyses, is_required, run_to_fixpoint, and the Red 5 checked
# execution path (snapshots, validation, rollback, structured reports, and
# the compile_func_checked boundary). Links ember + ember_frontend + the opt
# extension so the checked-compile vectors can drive the real pass pipeline.
add_executable(ember_pass_test examples/ember_pass_test.cpp)
target_link_libraries(ember_pass_test PRIVATE ember ember_frontend ember_ext_opt ember_ext_obf)
add_test(NAME ember_pass COMMAND ember_pass_test)

# polymorphic_pass_test - Red 9 (plan_POLYMORPHIC_CODE_ENGINE.md §9.3
# Red 9): the configured polymorphic obfuscation pass test + the non-tautological
# polymorphic integration gate. Pins options validation, configured factory
# registration, no-op/changed preservation, same-seed serialized Thin IR equality,
# two-pinned-seed structural variation, baseline differential execution,
# serialize/deserialize round-trip, stale-regalloc invalidation, and exact growth
# boundaries + stop-before-site atomicity for the six migrated transforms
# (subst, mba_expand, const_encode, opaque_pred, deadcode, block_split) plus the
# full str_encrypt matrix (the Red 9 overlap gate: repeated + partial-overlap
# rodata ranges get PRIVATE non-overlapping encrypted regions with the original
# plaintext scrubbed). PLUS the Red 9 integration gate: a genuine multi-function
# module (real lex/parse/sema/lower) driven through compile_func_checked with an
# optimization prefix + all seven configured obfuscators, source/reverse order,
# serialize/deserialize/execute (regalloc off + on) of the deserialized Thin
# functions, byte-identical serialized Thin IR across order changes + repeated
# fresh construction, seed-0 vs UINT64_MAX variation with observable
# preservation, all seven legacy names EXECUTED through configured factories,
# structured lifecycle evidence (stale-regalloc, regalloc-once, corrupting-pass
# rollback, validation-failure-prevents-publication), and the real compile /
# publication boundary (compile_func_checked, reject TreeWalker, private staged
# ownership, rollback on failure, no partial record). Registered with ctest
# (WIN32 only, see below). Links ember + ember_frontend +
# ember_ext_obf (the configured obf factories) + ember_ext_opt (the optimization
# prefix) + ember_ext_string (string_length for the module's string site).
# polymorphic_pass_test uses Win32 CreateProcess + SEH for child-process
# crash-detection — Windows-only harness. plan_MACOS_ARM64.md Phase 6/8: port
# to posix_spawn + sigaction when polymorphic passes run on arm64.
if(WIN32)
add_executable(polymorphic_pass_test examples/polymorphic_pass_test.cpp)
target_link_libraries(polymorphic_pass_test PRIVATE ember ember_frontend ember_ext_obf ember_ext_opt ember_ext_string)
    target_link_libraries(polymorphic_pass_test PRIVATE kernel32)
    add_test(NAME polymorphic_pass COMMAND polymorphic_pass_test)
    set_tests_properties(polymorphic_pass PROPERTIES TIMEOUT 300)
endif()

# polymorphic_cli_test - Red 8 (plan_POLYMORPHIC_CODE_ENGINE.md §9.3 Red 8):
# the ordinary pipeline profile CLI regression harness. Shells out to the real
# ember_cli.exe as a subprocess and verifies --profile light|balanced|heavy,
# --pass-seed (decimal/hex/0/UINT64_MAX + malformed/overflow rejection),
# --passes-replaces-profile, and no-profile behavior preservation. Registered
# with ctest (WIN32 only); args: <ember_cli exe> <source dir> (the harness runs
# <source dir>/tests/features/profile_target.ember). Does NOT link ember — it only invokes the CLI as a subprocess, like
# ember_cli_pipe_live_test / em_cli_emit_test.
# polymorphic_cli_test drives ember_cli as a subprocess via CreateProcess —
# Windows-only harness. plan_MACOS_ARM64.md Phase 6/8: port to posix_spawn.
if(WIN32)
add_executable(polymorphic_cli_test examples/polymorphic_cli_test.cpp)
    # No ember linkage: the harness only invokes ember_cli as a subprocess
    # (CreateProcess + std::filesystem). It needs only the C++ stdlib + the
    # Windows API, both available by default on MinGW/MSVC.
    add_test(NAME polymorphic_cli
        COMMAND polymorphic_cli_test $<TARGET_FILE:ember_cli> ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(polymorphic_cli PROPERTIES TIMEOUT 300)
endif()

# host_struct_test - proof-of-concept: host C++ struct types as first-class
# by-value script arguments (register_struct + C++-compatible layout).
add_executable(host_struct_test examples/host_struct_test.cpp)
target_link_libraries(host_struct_test PRIVATE ember ember_frontend)
if(WIN32)
    target_link_libraries(host_struct_test PRIVATE kernel32)
endif()
add_test(NAME host_struct COMMAND host_struct_test)

# ir_passes_test - Stage C: the IR optimization passes value-preservation +
# instr-count-reduction gate. Compiles the four IR-pass workloads, lowers each
# to ThinFunction, runs each pass (constprop/dce/cse) via the registry,
# emit_x64's, calls main, and asserts (a) value-preserving + (b) instr-count
# reduction on the pass's target workload. Links ember_ext_opt + six std exts.
add_executable(ir_passes_test examples/ir_passes_test.cpp)
target_link_libraries(ir_passes_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math
    ember_ext_opt ember_ext_obf)
if(WIN32)
    target_link_libraries(ir_passes_test PRIVATE kernel32)
endif()
add_test(NAME ir_passes COMMAND ir_passes_test)

# ir_stage3_opt_test - Stage 2/3 ThinIR optimizer gate: SSA-lite phi-driven
# scalar promotion (ssa/mem2reg) + CFG-aware regalloc + self-recursive tail-call
# optimization (tco), value-preserving across JIT, regalloc, thin_interp & .em.
add_executable(ir_stage3_opt_test examples/ir_stage3_opt_test.cpp)
target_link_libraries(ir_stage3_opt_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math
    ember_ext_opt ember_ext_obf)
if(WIN32)
    target_link_libraries(ir_stage3_opt_test PRIVATE kernel32)
endif()
add_test(NAME ir_stage3_opt COMMAND ir_stage3_opt_test)

# ir_inline_test - Stage 2/3 N1: safe small-leaf script-fn inlining (`inline`)
# pass unit, checked-pipeline, hot-reload contract, and .em round-trip gate.
add_executable(ir_inline_test examples/ir_inline_test.cpp)
target_link_libraries(ir_inline_test PRIVATE
    ember ember_frontend ember_import
    ember_ext_vec ember_ext_quat ember_ext_mat
    ember_ext_string ember_ext_array ember_ext_math
    ember_ext_opt ember_ext_obf)
if(WIN32)
    target_link_libraries(ir_inline_test PRIVATE kernel32)
endif()
add_test(NAME ir_inline COMMAND ir_inline_test)

# regalloc_test - Stage 3: the linear-scan register allocation value-preservation
# + register-assignment gate. Compiles register-heavy workloads (recursion,
# loops, register pressure) WITH and WITHOUT run_regalloc, asserts identical
# i64 returns, and verifies the regalloc actually assigned VRegs to callee-saved
# registers. Links ember + ember_frontend (lower_function/emit_x64/run_regalloc).
add_executable(regalloc_test examples/regalloc_test.cpp)
target_link_libraries(regalloc_test PRIVATE
    ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(regalloc_test PRIVATE kernel32)
endif()
add_test(NAME regalloc COMMAND regalloc_test)

# aggregate_global_test - pins aggregate globals (chunk c3): struct globals
# `global cfg : Config = Config{...};`, fixed-array globals `global arr : i64[3]
# = [10,20,30];`, slice globals `global s : i64[] = [1,2,3];`. Compiles tiny
# .ember probes through the full pipeline and reads the i64 return directly
# via C (a non-circular direct-value probe - NOT an in-language comparison).
# A reverted fix (typed globals-block layout removed, StructLit/ArrayLit
# const-fold removed, FieldExpr/IndexExpr global-base path removed) -> a wrong
# exit code -> this test records FAIL. Also exercises the c1 interactions
# (struct global by-value arg + by-value return fall back to the global
# base) and the H12 .em round-trip for struct/array/slice globals (the slice
# global's relative-ptr makes its .em round-trip work without a loader change).
add_executable(aggregate_global_test examples/aggregate_global_test.cpp)
target_link_libraries(aggregate_global_test PRIVATE ember ember_frontend ember_import)
if(WIN32)
    target_link_libraries(aggregate_global_test PRIVATE kernel32)
endif()
add_test(NAME aggregate_global COMMAND aggregate_global_test)

# em_v5_mixed_test - D8: v5 mixed-mode (.em with IR + raw-x86 functions in one
# module) + the v5 secure-default raw-x86 rejection. Builds a 2-function v5
# module: `add` (is_ir=1, IR blob) + `double` (is_ir=0, raw-x86). Asserts the
# SECURE DEFAULT (no EmLoadPolicy) rejects the mixed module (raw-x86-bearing)
# before any exec allocation with a clear 'allow_raw_x86' error, that the
# secure default accepts an all-IR v5 module, and that explicit
# EmLoadPolicy{allow_raw_x86=true} accepts the mixed module with both
# functions value-equivalent. Covers the mixed is_ir format + the secure-
# default gate (audit finding D8 + MAINTENANCE_LOG 2026-07-12 candidate #1).
add_executable(em_v5_mixed_test examples/em_v5_mixed_test.cpp)
target_link_libraries(em_v5_mixed_test PRIVATE ember ember_frontend)
if(WIN32)
    target_link_libraries(em_v5_mixed_test PRIVATE kernel32)
endif()
add_test(NAME em_v5_mixed COMMAND em_v5_mixed_test)

# em_v6_keyed - Red 9: V6 .em write/load/run under keyed dispatch PLUS the V6
# loader's fail-closed negatives (malformed/truncated descriptors, duplicate
# placement, ABI mismatch, capability matrix, blob-v1). Part 1 loads and RUNS a
# keyed module, which only Win64 x86-64 supports. Since the loader group's
# second fix round (TC88) the loader-only parts run on every target, keyed
# execution is gated to Win64 x86-64 and direct calls into loaded code to
# Win64 x86-64 + AArch64, so it is also a ctest entry on Apple (verified there:
# 70/70). Linux x86-64 (SysV) has compiled it but never run it; add it there
# after one confirming run.
add_executable(em_v6_keyed examples/em_v6_keyed_test.cpp)
target_link_libraries(em_v6_keyed PRIVATE ember ember_frontend)
if(WIN32)
    target_link_libraries(em_v6_keyed PRIVATE kernel32)
endif()
if(WIN32 OR APPLE OR EMBER_LINUX_X64 OR EMBER_LINUX_ARM64)
    add_test(NAME em_v6_keyed COMMAND em_v6_keyed)
    set_tests_properties(em_v6_keyed PROPERTIES TIMEOUT 120)
endif()

# keyed_dispatch_extensions - Red 8 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
# §6.5-§6.7, §9.8, §10.3, §12.4, §14.2, §14.3 Red 8): the host / lifecycle /
# thread / coroutine integration gate for keyed dispatch. Registered with ctest below.
add_executable(keyed_dispatch_extensions examples/keyed_dispatch_extensions_test.cpp)
target_link_libraries(keyed_dispatch_extensions PRIVATE
    ember ember_frontend ember_import
    ember_ext_lifecycle ember_ext_thread ember_ext_coroutine)
# It executes keyed calls through the keyed re-entry thunks (Win64 x86-64 only;
# elsewhere they throw and the harness aborts), so it is a ctest entry on WIN32
# only.
if(WIN32 OR EMBER_TARGET_IS_LINUX_X64)
    if(WIN32)
        target_link_libraries(keyed_dispatch_extensions PRIVATE kernel32)
    endif()
    add_test(NAME keyed_dispatch_extensions COMMAND keyed_dispatch_extensions)
    set_tests_properties(keyed_dispatch_extensions PROPERTIES TIMEOUT 120)
endif()

# keyed_dispatch_hot_reload - Red 10 (plan_IMPLICIT_ENVIRONMENTAL_KEYED_DISPATCH.md
# §12, §10, §14.2, §14.3 Red 10): the keyed single-function hot-reload +
# whole-generation replacement gate. Pins physical-slot replacement at the
# keyed domain slot (P(K, domain, ordinal), NOT the raw logical index — a HARD
# assertion under a deterministic topology/seed), logical handle stability,
# ABI/visibility/calling-mode/dispatch-domain preservation, provider/compile/
# validation failure safety (publish nothing, epoch unchanged), wrong build-
# provider bounded non-null same-domain safety, guard-pins-old-page, whole-
# generation replacement under a stable module ID with a fresh immutable
# ModuleDispatchRecord + possibly changed topology (readers see only
# coherent old or new records, old backing alive under guard), disabled-keyed
# identity-layout reload_function preservation, and topology-rejection
# (single-fn reload rejects domain/topology changes, directing them to
# whole-generation replacement). Registered with ctest below.
# keyed_dispatch_hot_reload_test uses Win32 SEH for crash-detection — Windows-only
# harness (see keyed_dispatch_codegen above). plan_MACOS_ARM64.md Phase 5/8.
if(WIN32)
add_executable(keyed_dispatch_hot_reload examples/keyed_dispatch_hot_reload_test.cpp)
target_link_libraries(keyed_dispatch_hot_reload PRIVATE
    ember ember_frontend ember_import)
    target_link_libraries(keyed_dispatch_hot_reload PRIVATE kernel32)
    add_test(NAME keyed_dispatch_hot_reload COMMAND keyed_dispatch_hot_reload)
    set_tests_properties(keyed_dispatch_hot_reload PROPERTIES TIMEOUT 120)
endif()

set_tests_properties(em_roundtrip em_loader_hardening import_roundtrip
    v0_6_lifecycle v0_6_hot_reload game_host_integration float_global_regression
    array_lit aggregate_global em_signed codegen_opt thin_ir_struct thin_ir
    thin_ir_ser em_redteam_audit em_v5_ir em_v5_mixed ember_pass ir_passes ir_stage3_opt ir_inline ext_map ext_bounds
    regalloc
    PROPERTIES TIMEOUT 30)
# binding_abi is Windows-only (Win64 GNU-asm ABI proof); gated above. Apply its
# TIMEOUT only where the test exists.
if(WIN32)
    set_tests_properties(binding_abi PROPERTIES TIMEOUT 30)
endif()

# ---- Fuzz harnesses (Phase 4 audit tooling) ----
# libFuzzer harnesses for the untrusted-input surfaces: the .em loader (#1
# security surface: header, function records, V5/V6 metadata, IR blob
# deserialization + re-emit), the lexer+parser (fuzz_lexer), and the whole
# compiler with NO execution (fuzz_compile: sema, host globals layout,
# lowering and the host backend's emitter, on a small-stack thread). On
# Linux/CI these build with -fsanitize=fuzzer for coverage-guided fuzzing (the
# libraries are instrumented by the ENABLE_FUZZERS block near the top of this
# file). Each harness has a uniquely named entry point (tests/fuzz/
# fuzz_harnesses.hpp) behind a thin LLVMFuzzerTestOneInput wrapper, and
# fuzz_batch_driver links the SAME harness sources (wrappers compiled out), so
# the ctest replay and the fuzzers cannot drift apart (TC90/F106).
# See docs/planning/plan_AUDIT_TOOLING.md + tests/fuzz/.
set(EMBER_FUZZ_HARNESS_SOURCES
    tests/fuzz/fuzz_em_loader.cpp
    tests/fuzz/fuzz_lexer.cpp
    tests/fuzz/fuzz_compile.cpp)
set(EMBER_FUZZ_LINK_LIBS
    ember_frontend ember_import ember ember_ed25519
    ember_ext_string ember_ext_array ember_ext_math)

# Batch driver (every OS): feeds every file of each corpus dir to every
# harness, reports crashes. No coverage guidance — a seed / crash-repro replay.
add_executable(fuzz_batch_driver tests/fuzz/fuzz_batch_driver.cpp ${EMBER_FUZZ_HARNESS_SOURCES})
target_compile_definitions(fuzz_batch_driver PRIVATE EMBER_FUZZ_NO_LIBFUZZER_ENTRY)
target_link_libraries(fuzz_batch_driver PRIVATE ${EMBER_FUZZ_LINK_LIBS})
if(WIN32)
    target_link_libraries(fuzz_batch_driver PRIVATE psapi kernel32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(fuzz_batch_driver PRIVATE Threads::Threads)
endif()

# libFuzzer harnesses (Linux only — -fsanitize=fuzzer is unsupported on
# Windows/MinGW). Enabled with -DENABLE_FUZZERS=ON. The CI `fuzzer` job
# builds + runs these on Linux with coverage-guided mutation.
if(ENABLE_FUZZERS)  # option() is declared before the libraries (top of file)
    foreach(h em_loader lexer compile)
        add_executable(fuzz_${h} tests/fuzz/fuzz_${h}.cpp)
        target_compile_options(fuzz_${h} PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer)
        target_link_options(fuzz_${h} PRIVATE -fsanitize=fuzzer,address,undefined)
        target_link_libraries(fuzz_${h} PRIVATE ${EMBER_FUZZ_LINK_LIBS})
    endforeach()
    find_package(Threads REQUIRED)
    target_link_libraries(fuzz_compile PRIVATE Threads::Threads)
endif()

# ctest: replay the lang corpus, the historical seed snapshot in
# tests/fuzz/corpus (plus any crash reproducers added there), and .em modules
# generated by THIS build (a committed .em is rejected at the header: every
# module carries a toolchain-specific build id + ABI hash) through every
# harness. fuzz_em_seeds writes the v5 all-IR + mixed modules first.
# --min-emitted: the compile harness runs the host configuration (qualified
# slots, context register, safe_defaults, trap stub, fn allowlist; RV25/RV26),
# which emits ~917 functions over this corpus on ARM64 and on both x86
# emitters (emit-only scan); the old bare configuration emitted 856 (no
# namespaced or try/catch program reached the emitter). 880 keeps that gain
# gated with headroom; the corpus only grows.
add_test(NAME fuzz_em_seeds
    COMMAND em_v5_mixed_test --write-seeds ${CMAKE_CURRENT_BINARY_DIR}/fuzz_em_seeds)
set_tests_properties(fuzz_em_seeds PROPERTIES FIXTURES_SETUP fuzz_em_seeds TIMEOUT 60)
add_test(NAME fuzz_batch
    COMMAND fuzz_batch_driver --min-files 500 --min-emitted 880
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/lang
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fuzz/corpus
            ${CMAKE_CURRENT_BINARY_DIR}/fuzz_em_seeds)
set_tests_properties(fuzz_batch PROPERTIES FIXTURES_REQUIRED fuzz_em_seeds TIMEOUT 120)
# GA-IOS-01: build-level proof that an EMBER_NO_JIT libember archive carries no
# exec-memory, W^X, icache, or JIT-thunk symbol references.
if(EMBER_NO_JIT AND NOT EMBER_WASM_INTERP AND UNIX)
    add_test(NAME no_jit_symbols
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tools/ci/check_no_jit.sh $<TARGET_FILE:ember>)
endif()
if(EMBER_TEST_EMULATOR)
    set_tests_properties(fuzz_batch PROPERTIES TIMEOUT 900)  # ~5-6 min under qemu-user
endif()

endif() # NOT EMBER_WASM_INTERP (native VST3 + test/exec targets)

# ===========================================================================
# ---- WASM W1: the Emscripten ThinIR-interpreter CLI (plan_WASM.md) --------
# ===========================================================================
# Built ONLY under EMBER_WASM_INTERP (the Emscripten target). The backend is
# the ThinIR interpreter (src/thin_interp.cpp): the CLI lexes/parses/semas/
# lowers a .ember to ThinFunction, builds an InterpDispatch (ThinFunction*
# table), and runs the entry fn via interpret_thin_i64 — NO emit_x64/
# emit_arm64/alloc_executable/JIT. See examples/ember_wasm.cpp.
#
# Build:
#   emcmake cmake -G Ninja -DCMAKE_CXX_COMPILER=em++ -DEMBER_WASM_INTERP=ON -B buildwasm ..
#   cmake --build buildwasm
#   node buildwasm/ember_wasm.js tests/lang/valid_arith.ember
#
# The EMBER_WASM_INTERP macro is defined on these targets ONLY (not global) so
# the native build is byte-identical (the #ifdef branches in platform.cpp /
# engine.cpp / jit_memory.cpp are inactive natively). Exceptions are ENABLED
# (-fexceptions) so the interpreter's InterpTrap + the frontend's compile-error
# throws work (the audit's Shape-B-on-Emscripten recommendation; avoids the
# -fno-exceptions frontend refactor). ALLOW_MEMORY_GROWTH + the node environment
# + NODERAWFS let the CLI read files via plain fopen/fread.
if(EMBER_WASM_INTERP)
    if(EMBER_WASM_EH STREQUAL "wasm")
        set(EMBER_WASM_EH_COMPILE -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=1)
        set(EMBER_WASM_EH_LINK    -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=1)
    elseif(EMBER_WASM_EH STREQUAL "js")
        set(EMBER_WASM_EH_COMPILE -fexceptions)
        set(EMBER_WASM_EH_LINK    -fexceptions "-sEXCEPTION_CATCHING_ALLOWED=['*']")
    else()
        message(FATAL_ERROR "EMBER_WASM_EH must be js or wasm")
    endif()
    if(EMBER_CONSOLE_WASM2JS AND NOT EMBER_WASM_EH STREQUAL "js")
        message(FATAL_ERROR "EMBER_CONSOLE_WASM2JS needs EMBER_WASM_EH=js")
    endif()
    # The macro is defined on the core libs + the arch-neutral extensions + the
    # CLI so every TU sees the WASM stubs (platform/engine/jit_memory).
    target_compile_definitions(ember PUBLIC EMBER_WASM_INTERP)
    target_compile_definitions(ember_frontend PUBLIC EMBER_WASM_INTERP)
    if(EMBER_CONSOLE_WASM2JS)
        target_compile_definitions(ember_frontend PRIVATE EMBER_WASM2JS=1)   # (thin_interp.cpp: aligned words are loaded as such)
    endif()
    target_compile_definitions(ember_import PUBLIC EMBER_WASM_INTERP)
    target_compile_definitions(ember_ed25519 PUBLIC EMBER_WASM_INTERP)
    foreach(ext vec quat mat string array math map sync lifecycle io gc opt obf audio)
        if(TARGET ember_ext_${ext})
            target_compile_definitions(ember_ext_${ext} PUBLIC EMBER_WASM_INTERP)
        endif()
    endforeach()
    # Enable C++ exceptions on every TU under WASM: the interpreter (thin_interp)
    # throws InterpTrap for traps + catches it in interpret_thin_i64_safe / the
    # CallScript propagation; the frontend (sema/parser/lexer/lower) throws
    # compile errors. Emscripten defaults to -fno-exceptions, so enable it
    # explicitly on the libs + the CLI (the audit's Shape-B-on-Emscripten
    # recommendation — avoids the -fno-exceptions frontend refactor).
    target_compile_options(ember PRIVATE ${EMBER_WASM_EH_COMPILE})
    target_compile_options(ember_frontend PRIVATE ${EMBER_WASM_EH_COMPILE})
    target_compile_options(ember_import PRIVATE ${EMBER_WASM_EH_COMPILE})
    foreach(ext vec quat mat string array math map sync lifecycle io gc opt obf audio)
        if(TARGET ember_ext_${ext})
            target_compile_options(ember_ext_${ext} PRIVATE ${EMBER_WASM_EH_COMPILE})
        endif()
    endforeach()

    add_executable(ember_wasm examples/ember_wasm.cpp)
    target_compile_definitions(ember_wasm PRIVATE EMBER_WASM_INTERP)
    target_link_libraries(ember_wasm PRIVATE
        ember ember_frontend ember_import ember_ed25519
        ember_ext_vec ember_ext_quat ember_ext_mat ember_ext_string
        ember_ext_array ember_ext_math ember_ext_map ember_ext_sync
        ember_ext_lifecycle ember_ext_io ember_ext_gc)
    # Emscripten link flags: a node-targeted WASM module that runs the CLI.
    #   - sENVIRONMENT=node            -> node.js host (the CLI reads argv + files)
    #   - sALLOW_MEMORY_GROWTH=1       -> grow the heap as the interpreter allocs
    #   - sNODERAWFS=1                 -> node fs backing for fopen/fread (the CLI
    #                                    reads the .ember via plain C stdio)
    #   - fexceptions                  -> the interpreter's InterpTrap + the
    #                                    frontend's compile-error throws work
    #   - sEXCEPTION_CATCHING_ALLOWED=['*'] -> Emscripten strips catch handlers
    #        by default even with -fexceptions; this enables catching EVERYWHERE
    #        so interpret_thin_i64_safe's catch(InterpTrap) + the in-language
    #        try/catch propagation (CallScript's catch) actually catch. Without
    #        it an InterpTrap escapes -> wasm trap -> node promise rejection.
    #   - sEXIT_RUNTIME=1              -> the CLI's return code reaches node
    #   - sSTACK_SIZE=8MB              -> the interpreter recurses on the C++
    #        stack once per script call; give the wasm shadow stack ample room
    #        so the driver's max_call_depth guard (not the 64KB default stack)
    #        is the limit. sSTACK_OVERFLOW_CHECK=1 turns any residual overflow
    #        into a clean abort instead of silent linear-memory corruption.
    # The output is ember_wasm.js (+ ember_wasm.wasm); node runs the .js glue.
    target_link_options(ember_wasm PRIVATE
        "-sENVIRONMENT=node"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sNODERAWFS=1"
        "-sEXIT_RUNTIME=1"
        "-sSTACK_SIZE=8MB"
        "-sSTACK_OVERFLOW_CHECK=1"
        ${EMBER_WASM_EH_LINK}
        "-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','callMain']"
    )
    target_compile_options(ember_wasm PRIVATE ${EMBER_WASM_EH_COMPILE})

    # WASM W1 acceptance: run a curated set of .ember scripts through the
    # interpreter CLI + assert correct results (tests/run_wasm_tests.sh).
    # enable_testing() lives in the native-only block above, so enable it here
    # too so the WASM CTest target registers. The test runner is bash (run on
    # the HOST, not in WASM); /bin/bash is universal on the macOS/Linux hosts
    # where ctest runs (the Emscripten cross-compile's find_program(bash) can
    # miss it via sysroot search, so inline the absolute path). The node path
    # comes from CMAKE_CROSSCOMPILING_EMULATOR (emcmake sets it).
    enable_testing()
    add_test(NAME wasm_interp_acceptance
        COMMAND "/bin/bash"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_wasm_tests.sh"
                "${CMAKE_CURRENT_BINARY_DIR}"
                "${CMAKE_CROSSCOMPILING_EMULATOR}")
    set_tests_properties(wasm_interp_acceptance PROPERTIES TIMEOUT 120)

    # The C++ store of growable lists and maps as 32-bit code (pointers and size_t of four bytes, as in the web console): its whole unit test, the same
    # test with each of the store's built-in faults (every one must be seen here too), and the list and map programs of tests/lang through ember_wasm.
    foreach(_t list_store_test list_store_faults_test)
        if(_t STREQUAL "list_store_faults_test")
            add_executable(${_t} tests/list_store_test.cpp src/list_store.cpp)
            target_compile_definitions(${_t} PRIVATE EMBER_LIST_STORE_FAULTS=1)
        else()
            add_executable(${_t} tests/list_store_test.cpp)
        endif()
        target_link_libraries(${_t} PRIVATE ember ember_frontend)
        target_compile_options(${_t} PRIVATE ${EMBER_WASM_EH_COMPILE})
        target_link_options(${_t} PRIVATE "-sENVIRONMENT=node" "-sALLOW_MEMORY_GROWTH=1" "-sEXIT_RUNTIME=1" "-sSTACK_SIZE=1MB" "-sSTACK_OVERFLOW_CHECK=1"
            "-sNODE_HOST_ENV=1" ${EMBER_WASM_EH_LINK})
    endforeach()
    add_test(NAME wasm_lists COMMAND "/bin/bash" "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_wasm_lists.sh" "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CROSSCOMPILING_EMULATOR}")
    set_tests_properties(wasm_lists PROPERTIES TIMEOUT 300)
endif() # EMBER_WASM_INTERP (the WASM CLI)

# ===========================================================================
# ---- Ember Pocket retro console (docs/planning/plan_RETRO_CONSOLE.md) -----
# ===========================================================================
# The console runs carts through the ThinIR interpreter, which is validated
# natively on Apple, Linux x86-64, and Linux AArch64 (thin_interp_test above). Other
# native platforms build none of this, because the Windows MinGW CI job builds
# every target and runs every ctest not on its exclude list. The WASM build
# always has it; console_run is native-only.
option(EMBER_BUILD_POCKET_NATIVE "Build the native Ember Pocket runtime (ember_pocket_native)" OFF)
# console/kern/kern.hpp: the byte-row routines have a NEON version on AArch64. ON builds the plain C++ twin there as well (comparison, fallback).
option(EMBER_KERN_PLAIN "Build console/kern/kern.hpp without NEON (the plain twins) on AArch64" OFF)
if(EMBER_KERN_PLAIN)
    add_compile_definitions(EMBER_KERN_PLAIN=1)
endif()
option(EMBER_POCKET_HEADLESS_ONLY "Build ember_pocket_native without SDL2 even if SDL2 is installed" OFF)
option(EMBER_BUILD_LINUX_CONSOLE "Deprecated alias of EMBER_BUILD_POCKET_NATIVE" OFF)
option(EMBER_LINUX_HEADLESS_ONLY "Deprecated alias of EMBER_POCKET_HEADLESS_ONLY" OFF)
# Old-firmware aarch64 handhelds (glibc 2.28): console/linux/toolchain-aarch64-rk3326-oldglibc.cmake sets this ON. It compiles
# console/linux/glibc_compat.c (__libc_single_threaded, arc4random*) as plain OBJECT sources of the Pocket executables so the
# static libstdc++.a's references resolve inside the executable. OFF everywhere else: no target changes.
option(EMBER_GLIBC_COMPAT "Link console/linux/glibc_compat.c into the Pocket executables (old-glibc aarch64 builds)" OFF)
set(EMBER_GLIBC_COMPAT_SRC "")
if(EMBER_GLIBC_COMPAT)
    set(EMBER_GLIBC_COMPAT_SRC ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/glibc_compat.c)
    # Run on the old glibc (QEMU + the buster sysroot, or the device): exceptions through the gcc 8 unwinder, threads, timed waits, the shims.
    add_executable(oldglibc_selftest console/linux/oldglibc_selftest.cpp ${EMBER_GLIBC_COMPAT_SRC})
endif()
set(EMBER_POCKET_NATIVE_ON OFF)
if(EMBER_BUILD_POCKET_NATIVE OR EMBER_BUILD_LINUX_CONSOLE)
    set(EMBER_POCKET_NATIVE_ON ON)
endif()
set(EMBER_POCKET_HEADLESS_ONLY_ON OFF)
if(EMBER_POCKET_HEADLESS_ONLY OR EMBER_LINUX_HEADLESS_ONLY)
    set(EMBER_POCKET_HEADLESS_ONLY_ON ON)
endif()
enable_testing()
if(NOT (EMBER_WASM_INTERP OR APPLE OR EMBER_POCKET_NATIVE_ON))
    # A plain build has many console tests fewer: say so once, with the switch (tools/ci/test_console_hint.sh checks this line).
    message(STATUS "Ember Pocket console tests are NOT built: configure with -DEMBER_BUILD_POCKET_NATIVE=ON (the older name -DEMBER_BUILD_LINUX_CONSOLE=ON works too) to build and run them")
endif()
if(EMBER_WASM_INTERP OR APPLE OR EMBER_POCKET_NATIVE_ON)
    add_library(ember_console_core STATIC
        console/core/console_catalog.cpp
        console/core/console_leaderboard.cpp
        console/core/console_market.cpp
        console/core/console_device.cpp
        console/core/console_vox.cpp
        console/core/console_vox_light.cpp
        console/core/console_vox_pack.cpp
        console/core/console_vox_flow.cpp
        console/core/console_vox_region.cpp
        console/core/console_vox_gpu.cpp
        console/core/console_vox_body.cpp
        console/core/console_vox_path.cpp
        console/core/console_vox_window.cpp
        console/core/console_vox_far.cpp
        console/core/console_vox_sun.cpp
        console/core/cart_image.cpp
        console/core/console_land.cpp
        console/core/console_body.cpp
        console/core/console_blob.cpp
        console/core/console_jit.cpp
        console/core/console_wasm.cpp
        console/core/console_runtime.cpp
        console/core/console_shader.cpp
        console/core/shader_glsl.cpp
        console/core/shader_prep.cpp
        console/core/shader_text.cpp)
    # Console JIT (docs/planning/plan_CONSOLE_JIT.md 4.4): the interpreter and the emitters must agree bit for bit on
    # floats. Neither emitter contains a fused multiply-add, and GCC's GNU-mode default (-ffp-contract=fast) could
    # fuse a*b+c inside the console core or the interpreter on AArch64, so contraction is off for both.
    target_compile_options(ember_console_core PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/thin_interp.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/extensions/math/ext_math.cpp
        PROPERTIES COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>")
    target_include_directories(ember_console_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
    target_include_directories(ember_console_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/kern)
    target_link_libraries(ember_console_core PUBLIC ember ember_frontend ember_ext_math)
    if(NOT EMBER_WASM_INTERP)
        find_package(Threads REQUIRED)
        target_link_libraries(ember_console_core PUBLIC Threads::Threads)   # load_workers.hpp: the functions of a cart are lowered and emitted on a few threads
    endif()
    if(EMBER_WASM_INTERP)
        target_compile_definitions(ember_console_core PUBLIC EMBER_WASM_INTERP)
        target_compile_options(ember_console_core PRIVATE ${EMBER_WASM_EH_COMPILE})
        # The web module is downloaded before the first picture, and a browser compiles each of its functions when it is called first, on the page's own thread: what runs
        # once for a game (reading, checking and lowering its text, its shaders' GLSL, the Market) is built small; what runs in every tick (the interpreter, lists, the console's
        # drawing, the block world) stays fast. docs/planning/plan_WEB_RUNTIME.md, 5.
        foreach(_f console_catalog console_leaderboard console_market console_shader shader_glsl shader_prep shader_text console_land console_wasm console_runtime console_blob)
            set_property(SOURCE ${CMAKE_CURRENT_SOURCE_DIR}/console/core/${_f}.cpp APPEND PROPERTY COMPILE_OPTIONS -Oz)
        endforeach()
        foreach(_l ember ember_frontend)
            get_target_property(_src ${_l} SOURCES)
            foreach(_f IN LISTS _src)
                if(_f MATCHES "\\.cpp$" AND NOT _f MATCHES "(thin_interp|list_store|gc|context|trap_locs)\\.cpp$")
                    set_property(SOURCE ${_f} APPEND PROPERTY COMPILE_OPTIONS -Oz)
                endif()
            endforeach()
        endforeach()
        if(EMBER_CONSOLE_WASM2JS)
            # the pure-JavaScript page has no browser compiler to hand a module to: carts stay on the interpreter there
            target_compile_definitions(ember_console_core PUBLIC EMBER_CONSOLE_NO_WASM_CARTS)
        endif()
    endif()

    set(EMBER_CONSOLE_CARTS
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/last_ember.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/hello.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/homefire.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/warmlings.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/ridge_run.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/mosskeep.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/iron_crater.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/ember_pong.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/cinder_run.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/ember_pinball.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/blaze_maze.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/steamworks.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/tidewatch.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/sunward.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/updraft.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/cairnlight.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/glasskey_hall.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/lantern_wall.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/spire_flight.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/romis_castle.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/wyrm_grid.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/lantern_cross.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/kiln_stack.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/drift_rock.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/prism_break.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/room_404.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/wildfire_karts.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/ember_brawl.ember
        ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/launcher.ember)
    set(EMBER_CONSOLE_CARTS_CPP ${CMAKE_CURRENT_BINARY_DIR}/console_carts.cpp)
    string(REPLACE ";" "|" EMBER_CONSOLE_CARTS_ARG "${EMBER_CONSOLE_CARTS}")
    # the icons are embedded too (console/embed_carts.cmake): a changed icon.bmp must rebuild the table
    set(EMBER_CONSOLE_CART_ICONS "")
    foreach(_cart ${EMBER_CONSOLE_CARTS})
        get_filename_component(_cart_dir "${_cart}" DIRECTORY)
        get_filename_component(_cart_stem "${_cart}" NAME_WE)
        if(EXISTS "${_cart_dir}/${_cart_stem}/icon.bmp")
            list(APPEND EMBER_CONSOLE_CART_ICONS "${_cart_dir}/${_cart_stem}/icon.bmp")
        elseif(EXISTS "${_cart_dir}/${_cart_stem}.bmp")
            list(APPEND EMBER_CONSOLE_CART_ICONS "${_cart_dir}/${_cart_stem}.bmp")
        endif()
    endforeach()
    add_custom_command(OUTPUT ${EMBER_CONSOLE_CARTS_CPP}
        COMMAND ${CMAKE_COMMAND} -DCARTS=${EMBER_CONSOLE_CARTS_ARG} -DOUT=${EMBER_CONSOLE_CARTS_CPP}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/console/embed_carts.cmake
        DEPENDS ${EMBER_CONSOLE_CARTS} ${EMBER_CONSOLE_CART_ICONS} ${CMAKE_CURRENT_SOURCE_DIR}/console/embed_carts.cmake
        VERBATIM)
    add_library(ember_console_carts STATIC ${EMBER_CONSOLE_CARTS_CPP})
    target_include_directories(ember_console_carts PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)

    add_executable(console_headless_test
        console/tests/console_headless_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
    target_link_libraries(console_headless_test PRIVATE ember_console_core ember_console_carts)
    target_include_directories(console_headless_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/tools)
    add_test(NAME console_headless COMMAND console_headless_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
    if(CMAKE_CROSSCOMPILING_EMULATOR)
        # qemu-user is about 13x slower than real hardware: scale the suite's wall-clock limits (wallclock_scale()).
        set_tests_properties(console_headless PROPERTIES ENVIRONMENT "EMBER_WALLCLOCK_SCALE=15")
    endif()
    set_tests_properties(console_headless PROPERTIES TIMEOUT 1500)

    # No source writes context_t::pending_trap directly (the flag JIT code reads must stay in step).
    add_test(NAME pending_trap_writers
        COMMAND ${CMAKE_COMMAND} -DREPO=${CMAKE_CURRENT_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/lint/pending_trap_writers.cmake)

    if(NOT EMBER_WASM_INTERP)
        # Native, so Apple (the gate above): the cart-runner CLI for tests and tuning.
        add_executable(console_run console/tools/console_run.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_link_libraries(console_run PRIVATE ember_console_core ember_console_carts)
        target_include_directories(console_run PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/tools)

        if(TARGET x86tw_repair_test)
            target_sources(x86tw_repair_test PRIVATE console/core/console_abi.cpp)
            target_link_libraries(x86tw_repair_test PRIVATE ember_console_core ember_console_carts)
            target_compile_definitions(x86tw_repair_test PRIVATE
                EMBER_HAVE_CONSOLE_NATIVES=1
                EMBER_CONSOLE_CARTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/console/carts")
        endif()

        # Hostile programs (plan_ARM_SPEED.md 4.3): the interpreter and the JIT levels on generated nasty programs, in one process.
        add_executable(hostile_run tests/hostile/hostile_run.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_link_libraries(hostile_run PRIVATE ember_console_core ember_console_carts)
        target_include_directories(hostile_run PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)

        # The console JIT (docs/planning/plan_CONSOLE_JIT.md): Linux x86-64 and AArch64, Apple AArch64. Elsewhere the core
        # is built without it and ec_stat(16) is always 0.
        set(EMBER_CONSOLE_JIT_HOST OFF)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
            set(EMBER_CONSOLE_JIT_HOST ON)
        elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$" AND (CMAKE_SYSTEM_NAME STREQUAL "Linux" OR APPLE))
            set(EMBER_CONSOLE_JIT_HOST ON)
        endif()
        if(EMBER_CONSOLE_JIT_HOST)
            # The same suite with every load on the JIT: each load must also END on the JIT unless the case is listed
            # (the 1,023-struct ladder, the stack-rule cases).
            add_test(NAME console_headless_jit COMMAND console_headless_test --repo ${CMAKE_CURRENT_SOURCE_DIR} --backend jit)
            set_tests_properties(console_headless_jit PROPERTIES TIMEOUT 1500)
            if(CMAKE_CROSSCOMPILING_EMULATOR)
                set_tests_properties(console_headless_jit PROPERTIES ENVIRONMENT "EMBER_WALLCLOCK_SCALE=15")
            endif()
        endif()
        find_program(EMBER_PYTHON3 python3)
        if(EMBER_PYTHON3)
            # tools/perf/prof_symbolize.py keeps names that contain "(" (anonymous namespace, operator()).
            add_test(NAME prof_symbolize_names
                COMMAND ${EMBER_PYTHON3} -I -B ${CMAKE_CURRENT_SOURCE_DIR}/tools/perf/test_prof_symbolize.py
                        ${CMAKE_CURRENT_SOURCE_DIR}/tools/perf/prof_symbolize.py)
        endif()
        if(EMBER_PYTHON3)
            # A fixed set of generated hostile programs (seed 1), interpreter against JIT levels 0 and 2 (native) or the same under the
            # emulator (a smaller set: qemu runs about two programs a second).
            if(CMAKE_CROSSCOMPILING)
                set(EMBER_HOSTILE_COUNT 60)
            else()
                set(EMBER_HOSTILE_COUNT 400)
            endif()
            add_test(NAME hostile_programs_gen COMMAND ${EMBER_PYTHON3} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/hostile/gen_hostile.py
                     --seed 1 --count ${EMBER_HOSTILE_COUNT} --out ${CMAKE_CURRENT_BINARY_DIR}/hostile_fixed.txt)
            set_tests_properties(hostile_programs_gen PROPERTIES FIXTURES_SETUP hostile_fixed)
            set(EMBER_HOSTILE_ARGS --strict --quiet)
            if(EMBER_CONSOLE_JIT_HOST)
                list(APPEND EMBER_HOSTILE_ARGS --min-jit 80)
            endif()
            add_test(NAME hostile_programs COMMAND hostile_run ${EMBER_HOSTILE_ARGS} ${CMAKE_CURRENT_BINARY_DIR}/hostile_fixed.txt)
            set_tests_properties(hostile_programs PROPERTIES FIXTURES_REQUIRED hostile_fixed TIMEOUT 600)
            # Maps whose values are texts (the scenario tval): the same comparison on programs made only of it.
            add_test(NAME hostile_programs_tval_gen COMMAND ${EMBER_PYTHON3} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/hostile/gen_hostile.py
                     --seed 3 --count ${EMBER_HOSTILE_COUNT} --only tval --out ${CMAKE_CURRENT_BINARY_DIR}/hostile_tval.txt)
            set_tests_properties(hostile_programs_tval_gen PROPERTIES FIXTURES_SETUP hostile_tval)
            add_test(NAME hostile_programs_tval COMMAND hostile_run ${EMBER_HOSTILE_ARGS} ${CMAKE_CURRENT_BINARY_DIR}/hostile_tval.txt)
            set_tests_properties(hostile_programs_tval PROPERTIES FIXTURES_REQUIRED hostile_tval TIMEOUT 600)
            # Fields far inside the elements of an array, on both sides of every limit of an address form (the scenario far).
            add_test(NAME hostile_programs_far_gen COMMAND ${EMBER_PYTHON3} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/hostile/gen_hostile.py
                     --seed 4 --count ${EMBER_HOSTILE_COUNT} --only far --out ${CMAKE_CURRENT_BINARY_DIR}/hostile_far.txt)
            set_tests_properties(hostile_programs_far_gen PROPERTIES FIXTURES_SETUP hostile_far)
            add_test(NAME hostile_programs_far COMMAND hostile_run ${EMBER_HOSTILE_ARGS} ${CMAKE_CURRENT_BINARY_DIR}/hostile_far.txt)
            set_tests_properties(hostile_programs_far PROPERTIES FIXTURES_REQUIRED hostile_far TIMEOUT 600)
            # Programs beyond the reach of the short forms of an instruction: far globals, more than 4,095 functions, large frames, long branches.
            add_test(NAME hostile_programs_limits_gen COMMAND ${EMBER_PYTHON3} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/hostile/gen_limits.py
                     --out ${CMAKE_CURRENT_BINARY_DIR}/hostile_limits.txt)
            set_tests_properties(hostile_programs_limits_gen PROPERTIES FIXTURES_SETUP hostile_limits)
            add_test(NAME hostile_programs_limits COMMAND hostile_run ${EMBER_HOSTILE_ARGS} ${CMAKE_CURRENT_BINARY_DIR}/hostile_limits.txt)
            set_tests_properties(hostile_programs_limits PROPERTIES FIXTURES_REQUIRED hostile_limits TIMEOUT 600)
            # The hand-written programs (call-depth chains at small limits, a recursion that must still trap, KNOWN-1).
            add_test(NAME hostile_programs_fixed COMMAND hostile_run --strict --quiet ${CMAKE_CURRENT_SOURCE_DIR}/tests/hostile/fixed.txt)
            # The statement scopes of list and map code (src/thin_lower.hpp): generated programs that crowd walks, pushes, puts, copies
            # and views into few functions, with the sharing of frame bytes on against off (result, trap and units), with the bytes of
            # a closed scope written over (poison) and through the second lowering (retry). The deliberate fault must be found.
            if(CMAKE_CROSSCOMPILING)
                set(EMBER_SCOPES_COUNT 30)
            else()
                set(EMBER_SCOPES_COUNT 80)
            endif()
            if(EMBER_CONSOLE_JIT_HOST)
                set(EMBER_SCOPES_MODES "i,ns:i,0,ns:0,2,ns:2,poison:i,poison:2,retry:0")
                set(EMBER_SCOPES_FAULT_MODES "ns:i,fault1:i,fault1:0,fault1:2")
            else()
                set(EMBER_SCOPES_MODES "i,ns:i,poison:i,retry:i")
                set(EMBER_SCOPES_FAULT_MODES "ns:i,fault1:i")
            endif()
            add_test(NAME hostile_scopes_gen COMMAND ${EMBER_PYTHON3} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/hostile/gen_scope.py
                     --seed 1 --count ${EMBER_SCOPES_COUNT} --out ${CMAKE_CURRENT_BINARY_DIR}/hostile_scopes.txt)
            set_tests_properties(hostile_scopes_gen PROPERTIES FIXTURES_SETUP hostile_scopes)
            add_test(NAME hostile_scopes COMMAND hostile_run --strict --quiet --need-shared --modes ${EMBER_SCOPES_MODES} ${CMAKE_CURRENT_BINARY_DIR}/hostile_scopes.txt)
            add_test(NAME hostile_scopes_fault COMMAND hostile_run --quiet --modes ${EMBER_SCOPES_FAULT_MODES} ${CMAKE_CURRENT_BINARY_DIR}/hostile_scopes.txt)
            set_tests_properties(hostile_scopes hostile_scopes_fault PROPERTIES FIXTURES_REQUIRED hostile_scopes TIMEOUT 900)
            set_tests_properties(hostile_scopes_fault PROPERTIES WILL_FAIL TRUE)
        endif()
        find_program(EMBER_BASH bash)
        if(EMBER_BASH)
            # cart_cmp.sh against a fake runner (a DIFF or an unlisted fallback must exit non-zero; the allowlist is empty).
            add_test(NAME console_cart_cmp_script COMMAND ${EMBER_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/tools/perf/test_cart_cmp.sh)
            # The census of the WebAssembly emitter on every bundled and market cart (plan_WASM_BACKEND.md 12.3): each must compile to an
            # imported-memory module that node's engine accepts. 77 = no node.
            add_test(NAME console_cart_wasm_check COMMAND ${EMBER_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/tools/perf/test_cart_wasm_check.sh
                     $<TARGET_FILE:console_run> ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(console_cart_wasm_check PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
            if(EMBER_CONSOLE_JIT_HOST AND NOT CMAKE_CROSSCOMPILING)
                # every cart on the interpreter: its decoder's output audited, and every tick as on the machine code
                add_test(NAME console_cart_interp COMMAND ${EMBER_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/tools/perf/test_cart_interp.sh
                         $<TARGET_FILE:console_run> ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_cart_interp PROPERTIES TIMEOUT 900)
                add_test(NAME console_run_backend COMMAND ${EMBER_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/tools/perf/test_console_run_backend.sh
                         $<TARGET_FILE:console_run> ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_run_backend PROPERTIES TIMEOUT 300)
            endif()
        endif()

        # The code generation levels of the JIT (plan_ARM_SPEED.md section 4): the switch, and level 0 = today's code byte for byte
        # (the machine code of every bundled cart, both emitters, against a digest recorded before the levels existed).
        add_executable(jit_level_test
            console/tests/jit_level_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_link_libraries(jit_level_test PRIVATE ember_console_core ember_console_carts)
        target_compile_definitions(jit_level_test PRIVATE
            EMBER_JIT_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/console/tests/jit_level0_golden.txt"
            EMBER_JIT_LEVEL_DEFAULT_FOR_TEST=${EMBER_JIT_LEVEL_DEFAULT})
        # The JIT checks the layout of an indirect call like the interpreter's K1 (FnLayoutTable, src/call_layout.hpp).
        add_executable(jit_call_layout_test
            console/tests/jit_call_layout_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_link_libraries(jit_call_layout_test PRIVATE ember_console_core ember_console_carts)
        add_test(NAME jit_call_layout COMMAND jit_call_layout_test)
        set_tests_properties(jit_call_layout PROPERTIES TIMEOUT 300)
        # Loading on several threads: the same program, code, messages and run as on one (console/core/load_workers.hpp).
        add_executable(load_threads_test
            console/tests/load_threads_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_link_libraries(load_threads_test PRIVATE ember_console_core ember_console_carts)
        add_test(NAME load_threads COMMAND load_threads_test)
        set_tests_properties(load_threads PROPERTIES TIMEOUT 600)
        # A game's text without the spaces its lines begin with (the bundles of console/carts) is the same program as with them.
        add_executable(slim_program_test
            console/tests/slim_program_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_include_directories(slim_program_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/native)
        target_link_libraries(slim_program_test PRIVATE ember_console_core ember_console_carts)
        add_test(NAME slim_program COMMAND slim_program_test ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(slim_program PROPERTIES TIMEOUT 900)
        # A cart started from its image (cart_image.hpp, cart_store.hpp): the same messages, program, machine code and run as from its text, for every bundled cart; damaged and foreign files are not used.
        add_executable(cart_image_test console/tests/cart_image_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_include_directories(cart_image_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core ${CMAKE_CURRENT_SOURCE_DIR}/console/native ${CMAKE_CURRENT_SOURCE_DIR}/console/display)
        target_link_libraries(cart_image_test PRIVATE ember_console_core ember_console_carts)
        add_test(NAME cart_image COMMAND cart_image_test)
        set_tests_properties(cart_image PROPERTIES TIMEOUT 900)
        # for_each_on when a helper thread cannot be started (its own operator new: no other test's code in it).
        add_executable(load_workers_test console/tests/load_workers_test.cpp)
        target_include_directories(load_workers_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
        target_link_libraries(load_workers_test PRIVATE Threads::Threads)
        add_test(NAME load_workers COMMAND load_workers_test)
        set_tests_properties(load_workers PROPERTIES TIMEOUT 120)
        add_test(NAME jit_level COMMAND jit_level_test)
        set_tests_properties(jit_level PROPERTIES TIMEOUT 600)
        if(CMAKE_CROSSCOMPILING_EMULATOR)
            set_tests_properties(jit_level PROPERTIES TIMEOUT 3000)
        endif()

        add_executable(console_bootloader_test
            console/tests/console_bootloader_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_link_libraries(console_bootloader_test PRIVATE ember_console_core ember_console_carts ${CMAKE_DL_LIBS})
        add_test(NAME console_bootloader COMMAND console_bootloader_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(console_bootloader PROPERTIES TIMEOUT 120)

        # SDL-free test of the native tick-timed audio scheduler (console/native/pocket_audio.hpp).
        add_executable(pocket_audio_test console/tests/pocket_audio_test.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_include_directories(pocket_audio_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/native)
        target_link_libraries(pocket_audio_test PRIVATE Threads::Threads)   # the M9 test holds the scheduler's lock from a second thread
        # The sound code is part of the "no fused operation" rule (plan_ARM_SPEED.md rule 3): GCC's GNU-mode default fuses a*b+c on AArch64.
        target_compile_options(pocket_audio_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
        add_test(NAME pocket_audio COMMAND pocket_audio_test)
        set_tests_properties(pocket_audio PROPERTIES TIMEOUT 120)

        # The synth's own way to ALSA (console/native/alsa_out.hpp) against a sound card made of numbers: sleep, wake, pause, a lost device.
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_executable(alsa_out_test console/tests/alsa_out_test.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_include_directories(alsa_out_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/native)
            target_link_libraries(alsa_out_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
            target_compile_options(alsa_out_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME alsa_out COMMAND alsa_out_test)
            set_tests_properties(alsa_out PROPERTIES TIMEOUT 120)
        endif()
        # The halo on the processor (console/display/halo_cpu.hpp): NEON against its plain twin and both against the first version. The halo's loops are written
        # for the compiler to vectorise: -fno-math-errno makes the square roots plain instructions, -ffp-contract=off keeps vector and scalar code equal.
        add_executable(halo_cpu_test console/tests/halo_cpu_test.cpp console/display/display_core.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_include_directories(halo_cpu_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/display)
        target_compile_options(halo_cpu_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off -fno-math-errno>)
        add_test(NAME halo_cpu COMMAND halo_cpu_test)
        set_tests_properties(halo_cpu PROPERTIES TIMEOUT 300)

        # The byte-row routines (console/kern/kern.hpp): the NEON versions against their plain twins and an independent reference.
        add_executable(kern_test console/tests/kern_test.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_include_directories(kern_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/kern)
        target_compile_options(kern_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
        add_test(NAME kern COMMAND kern_test)
        set_tests_properties(kern PROPERTIES TIMEOUT 120)
        if(EMBER_BASH)
            # The check that finds a fused multiply-add in an AArch64 object file (tools/check_no_fma.sh): proves itself on a function built
            # with and without -ffp-contract=off. 77 = no AArch64 compiler here.
            add_test(NAME kern_no_fma_selftest COMMAND ${EMBER_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_no_fma.sh --selftest)
            set_tests_properties(kern_no_fma_selftest PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
        endif()

        # The fresh-seed policy of the windowed native host (console/native/cart_seed.hpp).
        add_executable(cart_seed_test console/tests/cart_seed_test.cpp ${EMBER_GLIBC_COMPAT_SRC})
        target_include_directories(cart_seed_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/native)
        add_test(NAME cart_seed COMMAND cart_seed_test)
        set_tests_properties(cart_seed PROPERTIES TIMEOUT 30)

        if(EMBER_POCKET_NATIVE_ON)
            # The console music's lane filters: the Ember filter scripts (examples/filters) made into machine code at build time by
            # ember_aot (examples/filter_plugin/aot), so nothing is compiled when the console starts (console/native/pocket_filters.hpp).
            if(NOT TARGET fp_aot)
                add_subdirectory(examples/filter_plugin/aot)
            endif()
            add_library(ember_pocket_filters STATIC console/native/pocket_filters.cpp)
            target_include_directories(ember_pocket_filters PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/console/native)
            target_include_directories(ember_pocket_filters PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/examples/vst3_wrapper)
            target_link_libraries(ember_pocket_filters PUBLIC fp_aot ember ember_ext_audio ember_ext_math)

            # Lane filters under the scheduler: the Ember scripts through the real scheduler (console/tests/pocket_filters_test.cpp).
            add_executable(pocket_filters_test console/tests/pocket_filters_test.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(pocket_filters_test PRIVATE ember_pocket_filters Threads::Threads)
            # The audio callback's cost with the lane filters, headless (the handheld run: console/tools/pocket_filter_timing.cpp).
            add_executable(pocket_filter_timing console/tools/pocket_filter_timing.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(pocket_filter_timing PRIVATE ember_pocket_filters Threads::Threads)
            # What the sound of a real game costs, part by part, and the sound itself as a file (console/tools/pocket_sound_cost.cpp).
            add_executable(pocket_sound_cost console/tools/pocket_sound_cost.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(pocket_sound_cost PRIVATE ember_pocket_filters Threads::Threads)
            target_compile_options(pocket_sound_cost PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            # Two renderings of one tune, the same to an ear? (console/tools/sound_compare.cpp; its controls are the test)
            add_executable(sound_compare console/tools/sound_compare.cpp ${EMBER_GLIBC_COMPAT_SRC})
            add_test(NAME sound_compare COMMAND sound_compare --selftest)
            set_tests_properties(sound_compare PROPERTIES TIMEOUT 120)
            # The offline renderer of the audio parity tools, with the lane filters (docs/planning/plan_NATIVE_AUDIO_PARITY.md).
            add_executable(pocket_audio_render console/tools/pocket_audio_render.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_compile_definitions(pocket_audio_render PRIVATE POCKET_RENDER_FILTERS)
            target_include_directories(pocket_audio_render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/tests
                ${CMAKE_CURRENT_SOURCE_DIR}/console/tools/audio_parity)
            target_link_libraries(pocket_audio_render PRIVATE ember_pocket_filters Threads::Threads)
            add_executable(pocket_filter_ref console/tests/pocket_filter_ref.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(pocket_filter_ref PRIVATE ember_pocket_filters Threads::Threads)
            add_test(NAME pocket_filters COMMAND pocket_filters_test)
            find_program(EMBER_NODE_FILTERS node)
            find_program(EMBER_BASH_FILTERS bash)
            if(EMBER_NODE_FILTERS AND EMBER_BASH_FILTERS)
                # The web lane filter (filter_worklet.js on the committed filter_modules.js) against the native one, same input and settings.
                add_test(NAME filter_lane COMMAND ${EMBER_BASH_FILTERS} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/filter_lane_test.sh
                         $<TARGET_FILE:pocket_filter_ref> ${EMBER_NODE_FILTERS} ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(filter_lane PROPERTIES TIMEOUT 300)
                # The worklet processors of the shared reverb, the glue and the lane (the audit's repairs of the mix) on the real scripts, and
                # audio.js's mix wiring against a recording fake context.
                add_test(NAME filter_mix_worklet COMMAND ${EMBER_NODE_FILTERS} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/filter_mix_worklet_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                add_test(NAME audio_mix_fix COMMAND ${EMBER_NODE_FILTERS} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/audio_mix_fix_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(filter_mix_worklet audio_mix_fix PROPERTIES TIMEOUT 120)
                # filter_modules.js is the four scripts as wasm: regenerate and compare.
                add_test(NAME filter_modules_current COMMAND ${EMBER_BASH_FILTERS} ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_filter_modules.sh --check $<TARGET_FILE:ember_cli>)
                set_tests_properties(filter_modules_current PROPERTIES TIMEOUT 120 ENVIRONMENT "PATH=${CMAKE_CURRENT_BINARY_DIR}:$ENV{PATH}")
            endif()
            set_tests_properties(pocket_filters PROPERTIES TIMEOUT 300)

        endif()

        if(EMBER_POCKET_NATIVE_ON)
            add_executable(ember_pocket_native
                console/linux/main.cpp console/native/pocket_host.cpp console/native/pocket_backend.cpp
                console/native/pocket_jit_guard.cpp console/native/pocket_message.cpp console/native/pocket_stop.cpp
                console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(ember_pocket_native PRIVATE ember_console_core ember_console_carts ember_pocket_filters)
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")   # the program's own number: the images of unchanged carts are bound to it (console/native/cart_store.hpp); without one there are none
                target_link_options(ember_pocket_native PRIVATE "LINKER:--build-id=sha1")
            endif()
            # Sound and screen code of the program: no fused multiply-add (plan_ARM_SPEED.md rule 3, F5); the ARM sound code had some.
            target_compile_options(ember_pocket_native PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            target_include_directories(ember_pocket_native PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/kern ${CMAKE_CURRENT_SOURCE_DIR}/console/tools
                ${CMAKE_CURRENT_SOURCE_DIR}/console/native ${CMAKE_CURRENT_SOURCE_DIR}/console/shell)
            find_package(Threads REQUIRED)
            target_link_libraries(ember_pocket_native PRIVATE Threads::Threads ${CMAKE_DL_LIBS})      # (dlopen: alsa_out.hpp takes libasound at run time)
            if(NOT EMBER_POCKET_HEADLESS_ONLY_ON)
                find_package(SDL2 QUIET)
                if(SDL2_FOUND)
                    target_sources(ember_pocket_native PRIVATE console/native/pocket_sdl.cpp console/native/pocket_sdl_gl.cpp)
                    target_compile_definitions(ember_pocket_native PRIVATE EMBER_POCKET_SDL2)
                    if(TARGET SDL2::SDL2)
                        target_link_libraries(ember_pocket_native PRIVATE SDL2::SDL2)
                    else()
                        target_include_directories(ember_pocket_native PRIVATE ${SDL2_INCLUDE_DIRS})
                        target_link_libraries(ember_pocket_native PRIVATE ${SDL2_LIBRARIES})
                    endif()
                endif()
            endif()
            add_test(NAME linux_console_headless
                COMMAND /bin/bash
                        ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_headless.sh
                        $<TARGET_FILE:ember_pocket_native>)
            set_tests_properties(linux_console_headless PROPERTIES TIMEOUT 120)
            # The values pinned in console/linux/test_qemu_oldglibc.sh (twelve games' frame hashes after a launch, the 720x720 window, the
            # launcher's order), rehearsed on this build without QEMU: the weekly old-glibc run must not be the first to see a stale one.
            if(SDL2_FOUND AND NOT EMBER_POCKET_HEADLESS_ONLY_ON AND NOT CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
                add_test(NAME oldglibc_pins_host
                    COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_qemu_oldglibc.sh --host --build-dir ${CMAKE_BINARY_DIR})
                set_tests_properties(oldglibc_pins_host PROPERTIES TIMEOUT 300)
            endif()

            add_executable(linux_save_format_test console/tests/linux_save_format_test.cpp)
            add_test(NAME linux_save_format COMMAND linux_save_format_test)
            set_tests_properties(linux_save_format PROPERTIES TIMEOUT 30)

            add_executable(blob_store_test console/tests/blob_store_test.cpp)
            add_test(NAME blob_store COMMAND blob_store_test)
            set_tests_properties(blob_store PROPERTIES TIMEOUT 120)
            # a world erased while the game's folder cannot be written, the program killed at every moment of it: land built afterwards is never taken
            add_executable(region_places_test console/tests/region_places_test.cpp)
            add_test(NAME region_places COMMAND region_places_test)
            set_tests_properties(region_places PROPERTIES TIMEOUT 120)

            # The helpers that take a test's scratch folders away when it passes (tools/test_tmp/).
            add_executable(tidy_test tools/test_tmp/tidy_test.cpp)
            add_test(NAME tidy_cpp COMMAND tidy_test)
            set_tests_properties(tidy_cpp PROPERTIES TIMEOUT 60)
            add_test(NAME tidy_sh COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_tmp/tidy_test.sh)
            set_tests_properties(tidy_sh PROPERTIES TIMEOUT 60)
            add_test(NAME tidy_sh_posix COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_tmp/tidy_test.sh)   # (the tests run by sh use it, too)
            set_tests_properties(tidy_sh_posix PROPERTIES TIMEOUT 60)
            find_program(EMBER_TIDY_NODE node)
            if(EMBER_TIDY_NODE)
                add_test(NAME tidy_cjs COMMAND ${EMBER_TIDY_NODE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_tmp/tidy_test.cjs)
                set_tests_properties(tidy_cjs PROPERTIES TIMEOUT 60)
            endif()

            # Scripted stick input (plan_CONSOLE_STICKS 7, 9.5): console_run and the headless runner, with the stick probe cart.
            if(TARGET console_run)
                find_program(EMBER_BASH_STICKS bash)
                if(EMBER_BASH_STICKS)
                    add_test(NAME console_run_sticks COMMAND ${EMBER_BASH_STICKS} ${CMAKE_CURRENT_SOURCE_DIR}/tools/perf/test_console_run_sticks.sh
                             $<TARGET_FILE:console_run> ${CMAKE_CURRENT_SOURCE_DIR} $<TARGET_FILE:ember_pocket_native>)
                    set_tests_properties(console_run_sticks PROPERTIES TIMEOUT 120)
                    # --watch with lists and maps (plan_MAP_STRING_KEYS.md section 4)
                    add_test(NAME console_run_watch COMMAND ${EMBER_BASH_STICKS} ${CMAKE_CURRENT_SOURCE_DIR}/tools/perf/test_console_run_watch.sh
                             $<TARGET_FILE:console_run> ${CMAKE_CURRENT_SOURCE_DIR})
                    set_tests_properties(console_run_watch PROPERTIES TIMEOUT 120)
                endif()
            endif()

            add_test(NAME linux_market_live
                COMMAND /bin/bash
                        ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_market_live.sh
                        $<TARGET_FILE:ember_pocket_native>)
            set_tests_properties(linux_market_live PROPERTIES TIMEOUT 120)

            # The message screens (stop, pause, any other message): text, layout, the pad, with no SDL and no game.
            add_executable(pocket_message_test console/tests/pocket_message_test.cpp console/native/pocket_message.cpp console/native/pocket_stop.cpp)
            target_include_directories(pocket_message_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/native ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME pocket_message COMMAND pocket_message_test)
            set_tests_properties(pocket_message PROPERTIES TIMEOUT 60)

            # The stored choices (settings.txt): a round trip, a damaged file, unknown lines, the order of power, a cut between write and rename.
            add_executable(pocket_settings_test console/tests/pocket_settings_test.cpp)
            target_include_directories(pocket_settings_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/native)
            add_test(NAME pocket_settings COMMAND pocket_settings_test)
            set_tests_properties(pocket_settings PROPERTIES TIMEOUT 60)

            add_executable(pocket_shell_test console/tests/pocket_shell_test.cpp)
            target_include_directories(pocket_shell_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/shell
                ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME pocket_shell COMMAND pocket_shell_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(pocket_shell PROPERTIES TIMEOUT 120)

            # The SDL-free pad mapping, the stick deadzone vectors and the L1+R1 look chord, with a fake controller (plan_CONSOLE_STICKS 9.4).
            add_executable(pocket_pad_test console/tests/pocket_pad_test.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_include_directories(pocket_pad_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/tests)
            add_test(NAME pocket_pad COMMAND pocket_pad_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(pocket_pad PROPERTIES TIMEOUT 60)
            # The real windowed loop (SDL dummy driver) with scripted axes and buttons 8..13 (plan_CONSOLE_STICKS 9.4). Exit 77 = SKIP.
            find_program(EMBER_BASH_STICKS bash)
            if(EMBER_BASH_STICKS)
                add_test(NAME pocket_pad_window COMMAND ${EMBER_BASH_STICKS} ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_pocket_pad_window.sh
                         $<TARGET_FILE:ember_pocket_native> ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(pocket_pad_window PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
                # A windowed start loads its first cart on a thread of its own: the cart must get the backend the main thread gives it,
                # also when the stack limit is "unlimited" (a default-size thread stack is too small for a large game's machine code).
                add_test(NAME pocket_start_thread COMMAND ${EMBER_BASH_STICKS} ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_start_thread.sh
                         $<TARGET_FILE:ember_pocket_native> ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(pocket_start_thread PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
            endif()

            # The GL-free display core (looks, the integer LUT, blur weights, cell gap, ladder levels, pass plan). The shader
            # sources and the preset table are generated from tools/display (gen_native_display.cjs) into console/display/*.inc.
            add_library(ember_pocket_display STATIC console/display/display_core.cpp console/display/display_gl.cpp console/display/shader_gl.cpp)
            target_include_directories(ember_pocket_display PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/console/display)
            target_compile_options(ember_pocket_display PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off -fno-math-errno>)   # no-math-errno: the halo's square roots vectorise
            target_link_libraries(ember_pocket_native PRIVATE ember_pocket_display)

            # The backend choice (D1(b)), the JIT quarantine marker and the PERF lines: SDL-free C++ tests that also run under QEMU.
            foreach(_pt pocket_backend pocket_jit_guard market_words record_file save_start)
                add_executable(${_pt}_test console/tests/${_pt}_test.cpp
                    console/native/pocket_host.cpp console/native/pocket_backend.cpp console/native/pocket_jit_guard.cpp
                    console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
                target_link_libraries(${_pt}_test PRIVATE ember_console_core ember_console_carts ember_pocket_display ember_pocket_filters Threads::Threads)
                target_include_directories(${_pt}_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/tools
                    ${CMAKE_CURRENT_SOURCE_DIR}/console/native ${CMAKE_CURRENT_SOURCE_DIR}/console/shell)
                add_test(NAME ${_pt} COMMAND ${_pt}_test)
                set_tests_properties(${_pt} PROPERTIES TIMEOUT 120)
                if(CMAKE_CROSSCOMPILING_EMULATOR)
                    set_tests_properties(${_pt} PROPERTIES TIMEOUT 600)
                endif()
            endforeach()
            # the second signature of a Market release on the native client: node makes the catalog (a key made on the spot) and the test reads it; without node the test says it is skipped
            find_program(EMBER_NODE_EXE node)
            if(EMBER_NODE_EXE)
                set_tests_properties(market_words PROPERTIES ENVIRONMENT "MARKET_WORDS_NODE=${EMBER_NODE_EXE};MARKET_WORDS_REPO=${CMAKE_CURRENT_SOURCE_DIR}")
            endif()
            add_executable(pocket_perf_test console/tests/pocket_perf_test.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_include_directories(pocket_perf_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/native)
            add_test(NAME pocket_perf COMMAND pocket_perf_test)
            set_tests_properties(pocket_perf PROPERTIES TIMEOUT 60)
            add_executable(pocket_overlap_test console/tests/pocket_overlap_test.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_include_directories(pocket_overlap_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/native)
            add_test(NAME pocket_overlap COMMAND pocket_overlap_test)
            set_tests_properties(pocket_overlap PROPERTIES TIMEOUT 60)
            add_executable(shader_pace_test console/tests/shader_pace_test.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_include_directories(shader_pace_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/display)
            add_test(NAME shader_pace COMMAND shader_pace_test)
            set_tests_properties(shader_pace PROPERTIES TIMEOUT 60)
            add_executable(pocket_display_test console/tests/pocket_display_test.cpp)
            target_include_directories(pocket_display_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/tests ${CMAKE_CURRENT_SOURCE_DIR}/console/shell)
            target_link_libraries(pocket_display_test PRIVATE ember_pocket_display)
            target_compile_options(pocket_display_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME pocket_display COMMAND pocket_display_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(pocket_display PROPERTIES TIMEOUT 120)
            # DisplayGl on a real GLES2 context (EGL surfaceless, Mesa llvmpipe), compared with the ref.py images in
            # console/tests/display_expected (tools/display/make_native_expected.py). Exit 77 (SKIP) when no GL context can be made.
            add_executable(pocket_display_gl_test console/tests/pocket_display_gl_test.cpp)
            target_include_directories(pocket_display_gl_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/tests ${CMAKE_CURRENT_SOURCE_DIR}/console/shell
                ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            target_link_libraries(pocket_display_gl_test PRIVATE ember_pocket_display ${CMAKE_DL_LIBS})
            target_compile_options(pocket_display_gl_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME pocket_display_gl COMMAND pocket_display_gl_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(pocket_display_gl PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77
                ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
            # the same with the halo on the processor (EMBER_HALO=cpu; opt-in until the look gate of plan_ARM_SPEED.md step 2 has the user's yes)
            add_test(NAME pocket_display_gl_cpu COMMAND pocket_display_gl_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(pocket_display_gl_cpu PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77
                ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;EMBER_HALO=cpu")
            # how a start finds its way to draw and what the next one learns from it, a hang at every call: a made-up driver, no GL
            add_executable(display_way_test console/tests/display_way_test.cpp)
            target_include_directories(display_way_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/tests)
            target_link_libraries(display_way_test PRIVATE ember_pocket_display Threads::Threads)
            target_compile_options(display_way_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME display_way COMMAND display_way_test)
            set_tests_properties(display_way PROPERTIES TIMEOUT 600)
            # @shader and shade() in the core, no GL: every rule broken once, CPU pictures, the game seeing nothing (plan_GPU_SHADERS 3.5, 5, 7).
            add_executable(shader_core_test console/tests/shader_core_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(shader_core_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(shader_core_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME shader_core COMMAND shader_core_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            # a long sum or deep brackets in a @shader, loaded on a 1 MB stack, never crash the host (each size in a child process)
            add_executable(shader_depth_test console/tests/shader_depth_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(shader_depth_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(shader_depth_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME shader_depth COMMAND shader_depth_test)
            # the saved GPU programs: own folder and files only, no link followed, the driver's name inside the checked part (no GL needed)
            add_executable(program_cache_test console/tests/program_cache_test.cpp)
            target_include_directories(program_cache_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/display)
            add_test(NAME program_cache COMMAND program_cache_test)
            set_tests_properties(program_cache PROPERTIES TIMEOUT 60)
            set_tests_properties(shader_depth PROPERTIES TIMEOUT 300)
            set_tests_properties(shader_core PROPERTIES TIMEOUT 600)   # (three times that under the emulator, where it needs 890 s)
            # The generated GLSL of every bundled shader is pinned by hash (plan_GPU_SHADERS 10, rule 1).
            add_executable(shader_pins_test console/tests/shader_pins_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(shader_pins_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(shader_pins_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME shader_pins COMMAND shader_pins_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(shader_pins PROPERTIES TIMEOUT 300)
            # the short text of a shader (shader_text.cpp) is the same program: trees compared by a parser of the test's own
            add_executable(shader_text_test console/tests/shader_text_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(shader_text_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(shader_text_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME shader_text COMMAND shader_text_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(shader_text PROPERTIES TIMEOUT 300)
            # the endless block world: wide places, the moving window, @land; every rule with a control that must fail (block worlds plan steps 4 to 6)
            add_executable(vox_endless_test console/tests/vox_endless_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_endless_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_endless_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME vox_endless COMMAND vox_endless_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(vox_endless PROPERTIES TIMEOUT 900)
            # the regions of an endless block world: changes kept by region of 512 x 512 blocks in files of two copies (console/native/region_store.hpp); every rule with a control that must fail
            add_executable(vox_region_test console/tests/vox_region_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_region_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_region_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME vox_region COMMAND vox_region_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(vox_region PROPERTIES TIMEOUT 1500)
            # 200 kills (SIGKILL) at random moments and inside the store's writes: the region holds the last saved step or the one being saved; a one-copy in-place store is the control
            add_executable(vox_region_kill_test console/tests/vox_region_kill_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_region_kill_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_region_kill_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME vox_region_kill COMMAND vox_region_kill_test)
            set_tests_properties(vox_region_kill PROPERTIES TIMEOUT 1500)
            # leaving a game on the handheld host: the blocks of an endless world and the satchel of a game that has not saved yet in this run are stored together (console/native/blob_store.hpp)
            add_executable(native_leave_test console/tests/native_leave_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(native_leave_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(native_leave_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME native_leave COMMAND native_leave_test)
            set_tests_properties(native_leave PROPERTIES TIMEOUT 300)
            # closing a game never takes a stored save away: closed in its menu, after CONTINUE, a new game over an old save; killed at every point of every write; with the rules from before as the control
            add_executable(native_leave_saves_test console/tests/native_leave_saves_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(native_leave_saves_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(native_leave_saves_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME native_leave_saves COMMAND native_leave_saves_test)
            set_tests_properties(native_leave_saves PROPERTIES TIMEOUT 300)
            # the far map of an endless world (@far): the fill, the heights against the real land, one step, the controls
            add_executable(vox_far_test console/tests/vox_far_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_far_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_far_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME vox_far COMMAND vox_far_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(vox_far PROPERTIES TIMEOUT 900)
            # a ride over Cairnlight's endless land at the carts' top speed: the land and the horizon are made ahead of it, counted in units (no clock)
            add_executable(vox_ride_test console/tests/vox_ride_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_ride_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_ride_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME vox_ride COMMAND vox_ride_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(vox_ride PROPERTIES TIMEOUT 900)
            # the sun map (vox_sun, vox_sunlit): the shade against an exact ray, the ticks a sweep takes, digging, a day of the light, and the controls that must fail
            add_executable(vox_sun_test console/tests/vox_sun_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_sun_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_sun_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            target_compile_options(vox_sun_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME vox_sun COMMAND vox_sun_test)
            set_tests_properties(vox_sun PROPERTIES TIMEOUT 900)
            # bodies made of boxes (vox_model, vox_body): the words, an exact walk of every pixel's ray, the eye's plane, land in front, a pinned picture, the units, and the controls that must fail
            add_executable(vox_body_test console/tests/vox_body_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_body_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_body_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            target_compile_options(vox_body_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME vox_body COMMAND vox_body_test)
            set_tests_properties(vox_body PROPERTIES TIMEOUT 900)
            # liquids that run (console_vox_flow.cpp) against a plain model of the same rule, in a bounded and in an endless world
            add_executable(vox_flow_test console/tests/vox_flow_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_flow_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_flow_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            target_compile_options(vox_flow_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME vox_flow COMMAND vox_flow_test --quick)   # fixed seeds, a few seconds; the nightly run of many seeds: vox_flow_test --seeds COUNT FIRST (.github/workflows/flow-nightly.yml)
            set_tests_properties(vox_flow PROPERTIES TIMEOUT 900)
            # an endless block world as a shader sees it on the processor: the reads of the walk, the light and the heights against a bounded world of the same cells, the same picture at any place
            add_executable(shader_endless_test console/tests/shader_endless_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(shader_endless_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(shader_endless_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            target_compile_options(shader_endless_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME shader_endless COMMAND shader_endless_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            add_executable(vox_walk_bench console/tests/vox_walk_bench.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_walk_bench PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_walk_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            set_tests_properties(shader_endless PROPERTIES TIMEOUT 900)
            add_executable(shader_core_vox_test console/tests/shader_core_vox_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(shader_core_vox_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(shader_core_vox_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            # The tests' own reference arithmetic (vox_light's corner shade, the noise twin) must not be fused to multiply-adds when the compiler may use
            # FMA (-march=native, GCC 15 on a newer chip): the engine is built with -ffp-contract=off, so the references are too (TODO gap 7: it was the test).
            target_compile_options(shader_core_vox_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            target_compile_options(shader_core_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME shader_core_vox COMMAND shader_core_vox_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(shader_core_vox PROPERTIES TIMEOUT 600)
            # Blocks that are not cubes against simple references: bodies, light, walks, the pick (plan_BLOCK_SHAPES.md); with controls that must fail.
            add_executable(vox_shapes_test console/tests/vox_shapes_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_shapes_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_shapes_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            target_compile_options(vox_shapes_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            add_test(NAME vox_shapes COMMAND vox_shapes_test 100000)
            # vox_draw reads no cell before the world's first (the cells sit behind a protected page); the control must be stopped by that page.
            add_executable(vox_draw_edge_test console/tests/vox_draw_edge_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_link_libraries(vox_draw_edge_test PRIVATE ember_console_core ember_console_carts)
            target_include_directories(vox_draw_edge_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            add_test(NAME vox_draw_edge COMMAND vox_draw_edge_test)
            add_test(NAME vox_draw_edge_control COMMAND vox_draw_edge_test --control)
            set_tests_properties(vox_draw_edge_control PROPERTIES WILL_FAIL FALSE PASS_REGULAR_EXPRESSION "stopped by the guard page|control skipped")
            set_tests_properties(vox_shapes PROPERTIES TIMEOUT 900)
            # The @shader carts drawn on the CPU and on a real OpenGL ES 3.0 context (Mesa llvmpipe), compared (plan_GPU_SHADERS 5.4, 7).
            add_executable(shader_gl_test console/tests/shader_gl_test.cpp console/core/console_abi.cpp ${EMBER_GLIBC_COMPAT_SRC})
            target_include_directories(shader_gl_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            target_link_libraries(shader_gl_test PRIVATE ember_console_core ember_console_carts ember_pocket_display ${CMAKE_DL_LIBS})
            target_compile_options(shader_gl_test PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-ffp-contract=off>)
            # The web host's WebGL2 path (web/console/shader.js) in headless Chromium on SwiftShader against the core's CPU pictures; SKIP 77 without chromium.
            add_test(NAME web_shader COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/test_web_shader.sh ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(web_shader PROPERTIES TIMEOUT 1200 SKIP_RETURN_CODE 77
                ENVIRONMENT "WEB_SHADER_PAGE_SECONDS=480")
            # the endless worlds' pages and the one with running water: heavy for a software GPU, so with a limit of their own
            add_test(NAME web_shader_endless COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/test_web_shader.sh ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(web_shader_endless PROPERTIES TIMEOUT 2400 SKIP_RETURN_CODE 77
                ENVIRONMENT "WEB_SHADER_PAGES=web_shader_endless_page web_shader_endless2_page web_shader_ride_page web_shader_far_page web_shader_flow_page;WEB_SHADER_PAGE_SECONDS=580")
            # The shaders with memory (the picture before, filled grids): a test of their own, the pages of web_shader fill its ten minutes
            add_test(NAME web_shader_memory COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/test_web_shader.sh ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(web_shader_memory PROPERTIES TIMEOUT 1500 SKIP_RETURN_CODE 77
                ENVIRONMENT "WEB_SHADER_PAGES=web_shader_last_page web_shader_grid_page web_shader_grid_water_page web_shader_grid_sand_page;WEB_SHADER_PAGE_SECONDS=370")
            add_test(NAME shader_gl COMMAND shader_gl_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(shader_gl PROPERTIES TIMEOUT 900 SKIP_RETURN_CODE 77   # (200 s of one core on a desk computer: the scenes with far lamps, far shade and moving lamps came with the Long Land's second wave)
                ENVIRONMENT "LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless")
            if(SDL2_FOUND AND NOT EMBER_POCKET_HEADLESS_ONLY_ON)
                # The real binary under SDL's offscreen driver on a software EGL device, its window compared with DisplayGl on the
                # dumped state; exit 77 (SKIP) without a software EGL device or an offscreen OpenGL ES 2.0 context.
                add_test(NAME pocket_display_e2e
                    COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_display_gl.sh
                            $<TARGET_FILE:ember_pocket_native> $<TARGET_FILE:pocket_display_gl_test>)
                set_tests_properties(pocket_display_e2e PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
                # The trial of the display in the real program, on a graphics driver that hangs, crashes and refuses on demand: a library that stands where SDL looks for libEGL.
                find_library(EMBER_TEST_EGL NAMES EGL libEGL.so.1)
                if(EMBER_TEST_EGL AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
                    add_library(fault_egl SHARED console/tests/fault_egl.cpp)
                    target_include_directories(fault_egl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/display)
                    target_link_options(fault_egl PRIVATE -Wl,--no-as-needed)
                    target_link_libraries(fault_egl PRIVATE ${EMBER_TEST_EGL} ${CMAKE_DL_LIBS})
                    add_test(NAME pocket_halo_trial_e2e
                        COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_halo_trial.sh
                                $<TARGET_FILE:ember_pocket_native> $<TARGET_FILE:pocket_display_gl_test> $<TARGET_FILE:fault_egl>)
                    set_tests_properties(pocket_halo_trial_e2e PROPERTIES TIMEOUT 1200 SKIP_RETURN_CODE 77)
                endif()
                add_test(NAME pocket_shader_e2e
                    COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_shader_native.sh
                            $<TARGET_FILE:ember_pocket_native> $<TARGET_FILE:pocket_display_gl_test> ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(pocket_shader_e2e PROPERTIES TIMEOUT 1500 SKIP_RETURN_CODE 77)   # (274 s of the 600 on a busy machine)
                # What a picture costs in GL work (draw calls, framebuffer switches, texture uploads, bytes) for every bundled game with a shader and every shader
                # example, against the list console/tests/gl_counts.txt (--update rewrites it): a picture that takes the long way through the pipeline fails here.
                add_test(NAME pocket_gl_counts
                    COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_gl_counts.sh
                            $<TARGET_FILE:ember_pocket_native> $<TARGET_FILE:pocket_display_gl_test> ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(pocket_gl_counts PROPERTIES TIMEOUT 1200 SKIP_RETURN_CODE 77)
                # The count test's own script against a stand-in binary and list (no graphics chip): it passes for the list's numbers with a long log behind
                # the lines it reads, fails and names the game for one more upload, says "better" for one fewer, and skips only without a software EGL device.
                add_test(NAME pocket_gl_counts_script
                    COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_gl_counts_script.sh ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_gl_counts.sh)
                set_tests_properties(pocket_gl_counts_script PROPERTIES TIMEOUT 120)
                # The program's own message screens (a game that stopped, the pause screen, lifecycle events, quit signals) through the real
                # binary: flat pictures on SDL's dummy driver, then the screen shaders on a software EGL device (those cases skip without one).
                add_test(NAME pocket_messages_e2e
                    COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_messages.sh
                            $<TARGET_FILE:ember_pocket_native> $<TARGET_FILE:pocket_display_gl_test>)
                set_tests_properties(pocket_messages_e2e PROPERTIES TIMEOUT 1800 SKIP_RETURN_CODE 77)   # (516 s of the 900 on a busy machine)
                add_test(NAME pocket_overlap_e2e
                    COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/linux/test_overlap_native.sh
                            $<TARGET_FILE:ember_pocket_native> $<TARGET_FILE:pocket_display_gl_test> ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(pocket_overlap_e2e PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)
            endif()
            if(NOT CMAKE_CROSSCOMPILING)
                # The real binary, headless, on both backends: launch/save/frame parity, the trust rule, the JIT quarantine marker and
                # the PERF lines (the coverage console/linux/test_headless.sh had, which cannot run on the dev machine).
                add_test(NAME pocket_backends_e2e COMMAND /bin/bash ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/pocket_backends_e2e.sh
                         $<TARGET_FILE:ember_pocket_native> ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(pocket_backends_e2e PROPERTIES TIMEOUT 300 ENVIRONMENT "SDL_AUDIODRIVER=dummy")
            endif()
            find_program(EMBER_NODE_EXE node)
            if(EMBER_NODE_EXE AND NOT CMAKE_CROSSCOMPILING)
                # A bundled game keeps its scoreboard, built in and as a file beside the program (every handheld package).
                add_test(NAME handheld_scores COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/handheld_scores_test.cjs
                         $<TARGET_FILE:ember_pocket_native> ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(handheld_scores PROPERTIES TIMEOUT 200)
            endif()
            if(EMBER_NODE_EXE)
                add_test(NAME display_native_gen
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/display/gen_native_display.cjs --check ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(display_native_gen PROPERTIES TIMEOUT 60)
                # the console's version in every place that holds a copy (the core, the Market's signing tool, the Market's server)
                add_test(NAME runtime_version
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/runtime_version_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(runtime_version PROPERTIES TIMEOUT 60)
                # a page older than the game it fetched: one check of the site's own page, one reload at most (node only)
                add_test(NAME console_one_version
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/one_version_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_one_version PROPERTIES TIMEOUT 60)
                # one cart open in several windows: random windows over a modelled browser storage, nothing that was typed may be lost (node only)
                add_test(NAME console_two_windows
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/two_windows_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_two_windows PROPERTIES TIMEOUT 120)
                # ec_watch: the read-only look at a game's globals in both web modules (scalars, array elements, lists, maps); node only
                add_test(NAME console_ec_watch
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/ec_watch_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_ec_watch PROPERTIES TIMEOUT 120)
                # the agent kit (web/console/agent/ember-kit.mjs): every command, the MCP conversation and the guards against a staged site served on 127.0.0.1; needs bash and python3
                add_test(NAME console_agent_kit
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/agent_kit_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_agent_kit PROPERTIES TIMEOUT 1200)
                # "let my coding agent publish one game": the kit's login and publish against the local Market server, and the same rules on the Pages Functions (each refusal next to the request made right)
                add_test(NAME console_agent_login
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/agent_login_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_agent_login PROPERTIES TIMEOUT 600)
                add_test(NAME console_agent_login_pages
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/agent_login_pages_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_agent_login_pages PROPERTIES TIMEOUT 120)
                # what a stranger or one busy address can do to the site through the agent sign-in (no KV write, delete or list for made-up input, limits of their own)
                add_test(NAME console_agent_login_repairs
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/agent_login_repairs_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_agent_login_repairs PROPERTIES TIMEOUT 300)
                # the tunes of a game in any file, found and changed in place (music_find.js)
                add_test(NAME console_music_find
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/music_find_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_music_find PROPERTIES TIMEOUT 120)
                # the small breadth-first solver of the game-maker skill (par, paths, limits)
                add_test(NAME console_puzzle_solver
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/puzzle_solver_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_puzzle_solver PROPERTIES TIMEOUT 120)
                # the same kit seen by somebody who wants to misuse it, and by somebody whose network, disk or folder is not as expected (each guard with a control)
                add_test(NAME console_agent_kit_safety
                    COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/agent_kit_safety_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                set_tests_properties(console_agent_kit_safety PROPERTIES TIMEOUT 1200)
                # every sample, table and statement of the skills that agents get, tried on the console module (and, when this build has it, on ember_cli)
                if(TARGET ember_cli)
                    add_test(NAME console_skill_samples
                        COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/skill_samples_test.cjs ${CMAKE_CURRENT_SOURCE_DIR} $<TARGET_FILE:ember_cli>)
                else()
                    add_test(NAME console_skill_samples
                        COMMAND ${EMBER_NODE_EXE} ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/skill_samples_test.cjs ${CMAKE_CURRENT_SOURCE_DIR})
                endif()
                set_tests_properties(console_skill_samples PROPERTIES TIMEOUT 1200)
            endif()
        endif()
    else()
        target_compile_options(console_headless_test PRIVATE ${EMBER_WASM_EH_COMPILE})
        target_link_options(console_headless_test PRIVATE ${EMBER_WASM_EH_LINK}
            -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1
            -sSTACK_SIZE=4MB -sSTACK_OVERFLOW_CHECK=1)
        # add_test on an executable target prepends CMAKE_CROSSCOMPILING_EMULATOR (node) automatically.

        # The interpreter's decoder and its loop in the form they have in this module (WebAssembly or JavaScript), against the canonical
        # handlers: tests/interp_bytecode_test.cpp with an interpreter of its own, which has the deliberate faults the web modules lack.
        add_executable(console_interp_bytecode_test tests/interp_bytecode_test.cpp src/thin_interp.cpp)
        target_compile_definitions(console_interp_bytecode_test PRIVATE EMBER_INTERP_FAULTS=1 $<$<BOOL:${EMBER_CONSOLE_WASM2JS}>:EMBER_WASM2JS=1>)
        target_link_libraries(console_interp_bytecode_test PRIVATE ember_frontend ember ember_ed25519)
        target_compile_options(console_interp_bytecode_test PRIVATE -ffp-contract=off ${EMBER_WASM_EH_COMPILE})
        target_link_options(console_interp_bytecode_test PRIVATE ${EMBER_WASM_EH_LINK} $<$<BOOL:${EMBER_CONSOLE_WASM2JS}>:-sWASM=0>
            -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=4MB)
        add_test(NAME console_interp_bytecode COMMAND console_interp_bytecode_test --seeds 4000)
        set_tests_properties(console_interp_bytecode PROPERTIES TIMEOUT 600)

        if(EMBER_WASM_EH STREQUAL "wasm" OR EMBER_CONSOLE_WASM2JS)
            add_executable(ember_console_web console/core/console_abi.cpp)
            target_compile_options(ember_console_web PRIVATE ${EMBER_WASM_EH_COMPILE})
            # The web module holds the whole text of the launcher only. Every other game keeps its name, its icon and the head of its text (the
            # @cart.* header) here, and the page fetches the text from carts/NAME.ember when the game is opened (tools/build_web_carts.cjs writes those
            # files and carts/index.json with the length and the SHA-256 of each). A changed game needs no new module (tools/console_inputs_hash.sh).
            set(EMBER_CONSOLE_CARTS_WEB_CPP ${CMAKE_CURRENT_BINARY_DIR}/console_carts_web.cpp)
            add_custom_command(OUTPUT ${EMBER_CONSOLE_CARTS_WEB_CPP}
                COMMAND ${CMAKE_COMMAND} -DCARTS=${EMBER_CONSOLE_CARTS_ARG} -DOUT=${EMBER_CONSOLE_CARTS_WEB_CPP} -DKEEP=launcher
                        -P ${CMAKE_CURRENT_SOURCE_DIR}/console/embed_carts.cmake
                DEPENDS ${EMBER_CONSOLE_CARTS} ${EMBER_CONSOLE_CART_ICONS} ${CMAKE_CURRENT_SOURCE_DIR}/console/embed_carts.cmake
                VERBATIM)
            add_library(ember_console_carts_web STATIC ${EMBER_CONSOLE_CARTS_WEB_CPP})
            target_include_directories(ember_console_carts_web PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
            target_link_libraries(ember_console_web PRIVATE ember_console_core ember_console_carts_web)
            set(EC_EXPORTS "_ec_abi_version,_ec_width,_ec_height,_ec_palette_rgba,_ec_palette_glow,_ec_framebuffer,_ec_src_buffer,_ec_load,_ec_tick,_ec_tick_ex,_ec_resume,_ec_reset,_ec_set_seed,_ec_set_limits,_ec_diag_ptr,_ec_diag_len,_ec_log_ptr,_ec_log_len,_ec_log_clear,_ec_audio_ptr,_ec_audio_count,_ec_audio_filters,_ec_audio_mix,_ec_saves,_ec_saves_dirty,_ec_save_count,_ec_stat,_ec_cart_count,_ec_cart_name_ptr,_ec_cart_name_len,_ec_cart_src_ptr,_ec_cart_src_len,_ec_display,_ec_light_plane,_ec_audio_music,_ec_set_scripts_dir,_ec_catalog_count,_ec_catalog_name_ptr,_ec_catalog_name_len,_ec_catalog_title_ptr,_ec_catalog_title_len,_ec_catalog_src_ptr,_ec_catalog_src_len,_ec_register_cart_icon,_ec_has_pending_launch,_ec_take_pending_launch,_ec_pending_launch_ptr,_ec_pending_launch_len,_ec_runtime_version,_ec_runtime_version_ptr,_ec_runtime_version_len,_ec_set_bootloader_mode,_ec_bootloader_mode,_ec_bootloader_version_code,_ec_set_bootloader_version_code,_ec_catalog_upsert_cart,_ec_catalog_cart_version_code,_ec_catalog_baseline_sha,_ec_market_buffer,_ec_market_reset,_ec_market_set_enabled,_ec_market_set_state,_ec_market_set_progress,_ec_market_set_latest_runtime,_ec_market_clear_entries,_ec_market_set_dev_pubkey,_ec_market_add_entry,_ec_market_set_entry_icon,_ec_market_verify_download,_ec_market_take_refresh_request,_ec_market_take_install_request,_ec_market_entry_count,_ec_market_entry_slug_ptr,_ec_market_entry_slug_len,_ec_market_entry_kind,_ec_market_entry_official,_ec_market_set_entry_words,_ec_market_entry_meta_sig,_ec_market_entry_version_code,_ec_lb_reset,_ec_lb_set_enabled,_ec_lb_available,_ec_lb_set_cart,_ec_lb_clear_cart,_ec_lb_set_status,_ec_lb_set_my_rank,_ec_lb_clear_entries,_ec_lb_add_entry,_ec_lb_take_request,_ec_lb_req_slug_ptr,_ec_lb_req_slug_len,_ec_lb_req_board_ptr,_ec_lb_req_board_len,_ec_lb_req_tag_ptr,_ec_lb_req_tag_len,_ec_lb_req_score,_ec_lb_req_sha256_ptr,_ec_lb_req_sha256_len,_ec_lb_req_version_code,_ec_shade_host,_ec_shader_count,_ec_shader_glsl,_ec_shader_glsl_len,_ec_shader_info,_ec_shader_uniform_name,_ec_shader_uniform_kind,_ec_shader_array_count,_ec_shader_array_name,_ec_shader_array_len,_ec_shader_array_id,_ec_shader_array_data,_ec_shade_count,_ec_shade_each_tick,_ec_shade_forget,_ec_shade_has_last,_ec_shade_epoch,_ec_shade_reads_before,_ec_shade_grid_count,_ec_shade_grid_info,_ec_shade_grid_cells,_ec_shade_fill_count,_ec_shade_fills_done,_ec_shade_info,_ec_shade_limits,_ec_shade_uniforms,_ec_shade_snap_fb,_ec_shade_snap_lp,_ec_shade_vcam,_ec_shade_vend,_ec_see_glsl_endless,_ec_see_glsl_far,_ec_see_glsl_boxes,_ec_aim_glsl,_ec_see_glsl_aimed,_ec_vox_boxes,_ec_far_info,_ec_far_data,_ec_far_rows,_ec_far_rects,_ec_far_rect_data,_ec_far_set,_ec_shade_aim,_ec_see_glsl,_ec_shader_see_info,_ec_shader_see,_ec_vox_aim,_ec_away_hu,_ec_away_dist,_ec_vox_info,_ec_vox_cells,_ec_vox_heights,_ec_vox_look,_ec_vox_plan,_ec_vox_op,_ec_vox_gpu_reset,_ec_vox_rects,_ec_vox_stat,_ec_blob_buffer,_ec_blob_provide,_ec_blob_pending,_ec_blob_data,_ec_blob_len,_ec_blob_counter,_ec_blob_taken,_ec_blob_done,_ec_blob_used,_ec_reg_attach,_ec_reg_next,_ec_reg_pull,_ec_reg_req,_ec_reg_data,_ec_reg_buffer,_ec_reg_loaded,_ec_reg_written,_ec_reg_erased,_ec_reg_listed,_ec_reg_flush,_ec_reg_busy,_ec_reg_saved,_ec_set_leaving,_ec_set_pad_caps,_ec_set_backend,_ec_backend_reason,_ec_wasm_step,_ec_wasm_stat,_ec_see_glsl_clear,_ec_vox_clear,_ec_watch_buffer,_ec_watch")
            string(APPEND EC_EXPORTS ",_ec_shade_sun,_ec_sun_rows,_ec_sun_data,_ec_sun_sent,_ec_sun_resend,_ec_sun_ms")   # the sun map (vox_sunlit)
            string(APPEND EC_EXPORTS ",_ec_blob_asks,_ec_hold_start,_ec_begin")   # big saves: whether a game that is being closed may be asked to save (console_blob.hpp); they are handed over before @entry
            if(NOT EMBER_CONSOLE_WASM2JS)
                string(APPEND EC_EXPORTS ",_ec_image_buffer,_ec_image_step,_ec_image_made,_ec_image_drop,_ec_image_used")   # the compiled form of a game (cart_image.hpp)
            endif()
            set(EC_COMMON_LINK -sMODULARIZE=1 -sENVIRONMENT=web,node -sALLOW_MEMORY_GROWTH=1
                -sINITIAL_MEMORY=32MB -sSTACK_SIZE=4MB -sSTACK_OVERFLOW_CHECK=1 -sFILESYSTEM=0
                "-sEXPORTED_FUNCTIONS=${EC_EXPORTS}" "-sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP32,UTF8ToString")
            if(EMBER_CONSOLE_WASM2JS)
                # WASM_ASYNC_COMPILATION=0 removes the asynchronous streaming instantiation path (instantiateAsync /
                # instantiateStreaming and their fetch) from the fallback entirely, so it makes no network request.
                set_target_properties(ember_console_web PROPERTIES OUTPUT_NAME ember_console_js SUFFIX ".js")
                target_link_options(ember_console_web PRIVATE ${EMBER_WASM_EH_LINK} ${EC_COMMON_LINK}
                    -sWASM=0 -sWASM_ASYNC_COMPILATION=0 -sEXPORT_NAME=createEmberConsoleJS)
            else()
                set_target_properties(ember_console_web PROPERTIES OUTPUT_NAME ember_console SUFFIX ".js")
                target_link_options(ember_console_web PRIVATE ${EMBER_WASM_EH_LINK} ${EC_COMMON_LINK}
                    -sSINGLE_FILE=1 -sSINGLE_FILE_BINARY_ENCODE=0 -sEXPORT_NAME=createEmberConsole)
            endif()
            add_test(NAME console_abi
                COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR}
                        ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/console_abi_test.cjs
                        $<TARGET_FILE:ember_console_web> ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(console_abi PROPERTIES TIMEOUT 300)
            # the web side of the regions of an endless block world: records, the same world as native, 200 cuts of the store (the module built here)
            add_test(NAME console_region_store
                COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR}
                        ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/region_store_test.cjs
                        $<TARGET_FILE:ember_console_web> ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(console_region_store PROPERTIES TIMEOUT 900)
            # the second signature of a Market release on the web client (the module built here)
            add_test(NAME console_market_words
                COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR}
                        ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/market_words_test.cjs
                        ${CMAKE_CURRENT_SOURCE_DIR} $<TARGET_FILE:ember_console_web>)
            set_tests_properties(console_market_words PROPERTIES TIMEOUT 300)
            # on wasm2js the whole test takes 26 to 62 minutes, so it checks only the frame hashes there
            set(EC_WARMLINGS_ARGS "")
            if(EMBER_CONSOLE_WASM2JS)
                set(EC_WARMLINGS_ARGS --hashes)
            endif()
            if(NOT EMBER_CONSOLE_WASM2JS)
                add_test(NAME console_cart_wasm
                    COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR}
                            ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/cart_wasm_test.cjs
                            ${CMAKE_CURRENT_SOURCE_DIR} $<TARGET_FILE:ember_console_web>)
                set_tests_properties(console_cart_wasm PROPERTIES TIMEOUT 1800)
                # the compiled form of a game that the page keeps for the next visit: every game from its image against the same from its text
                add_test(NAME console_cart_image_web
                    COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR}
                            ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/cart_image_web_test.cjs
                            ${CMAKE_CURRENT_SOURCE_DIR} $<TARGET_FILE:ember_console_web>)
                set_tests_properties(console_cart_image_web PROPERTIES TIMEOUT 1500)
            endif()
            add_test(NAME console_warmlings
                COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR}
                        ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/warmlings_test.cjs
                        $<TARGET_FILE:ember_console_web> ${CMAKE_CURRENT_SOURCE_DIR} ${EC_WARMLINGS_ARGS})
            set_tests_properties(console_warmlings PROPERTIES TIMEOUT 1500)
        endif()
    endif()
endif() # EMBER_WASM_INTERP OR APPLE (Ember Pocket console)

if(NOT EMBER_WASM_INTERP)
    # ext_addons_test: Tier 0 standard-addons expansion (string replace/trim/
    # starts_with/ends_with/case/repeat/pad/format_i64/format_f64 + broader math).
    add_executable(ext_addons_test examples/ext_addons_test.cpp)
    target_link_libraries(ext_addons_test PRIVATE ember ember_frontend ember_ext_string ember_ext_math)
    if(WIN32)
        target_link_libraries(ext_addons_test PRIVATE kernel32)
    endif()
    add_test(NAME ext_addons COMMAND ext_addons_test)

    # ext_io_test: OS I/O sub-registrations (directory listing + subprocess execution),
    # PERM_FFI compile-time gating, @realtime rejection, and sandbox/handle safety.
    add_executable(ext_io_test examples/ext_io_test.cpp)
    target_link_libraries(ext_io_test PRIVATE ember ember_frontend ember_ext_io ember_ext_string ember_ext_array)
    if(WIN32)
        target_link_libraries(ext_io_test PRIVATE kernel32)
    endif()
    add_test(NAME ext_io COMMAND ext_io_test)

    # Bare-name `link "foo";` module search path (--module-path). POSIX (popen).
    if(NOT WIN32)
        add_executable(module_search_path_test tests/module_search_path_test.cpp)
        add_dependencies(module_search_path_test ember_cli)
        add_test(NAME module_search_path COMMAND module_search_path_test ${EMBER_TEST_CLI})
        set_tests_properties(module_search_path PROPERTIES TIMEOUT 120)
    endif()
endif()

# Under a cross-compiling emulator (qemu-user), every test runs 10-40x slower
# than natively, and CI runs them -j$(nproc) on a small runner. Give every
# explicit per-test TIMEOUT three times its native value, and at least 600 s,
# so a correct but slow test does not read as a hang (sema_fix: 2.9 s native,
# 41 s solo under QEMU, >120 s on the CI runner; self_hosted_correctness
# passed 600 s there). Native builds keep their own timeouts.
if(EMBER_TEST_EMULATOR)
    get_property(_ember_all_tests DIRECTORY PROPERTY TESTS)
    foreach(_t IN LISTS _ember_all_tests)
        get_test_property(${_t} TIMEOUT _to)
        if(_to)
            math(EXPR _to3 "${_to} * 3")
            if(_to3 LESS 600)
                set(_to3 600)
            endif()
            set_tests_properties(${_t} PROPERTIES TIMEOUT ${_to3})
        endif()
        # Tests with a wall-clock bound (sema_fix's 600-param rotation took
        # 146 s against a 120 s bound on the CI runner) multiply it by this.
        set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT "EMBER_TEST_TIME_SCALE=10")
    endforeach()
endif()

# ---- the filters as one VST3 plugin (docs/planning/plan_FILTER_PLUGIN.md) ----
if(NOT EMBER_WASM_INTERP AND EMBER_BUILD_VST3)
    add_subdirectory(examples/filter_plugin)
    # ---- the music generator as a VST3 instrument (docs/planning/plan_MUSIC_PLUGIN.md) ----
    add_subdirectory(examples/music_plugin)
endif()

if(NOT EMBER_WASM_INTERP)   # (the wasm builds have no Threads::Threads and run no host tests)
# list_store_faults_test: the same unit test with the store's built-in faults compiled in; each fault must make it fail
# (a control that must fail: docs/planning/plan_TYPED_CONTAINERS.md 9.3).
add_executable(list_store_faults_test tests/list_store_test.cpp src/list_store.cpp)
target_compile_definitions(list_store_faults_test PRIVATE EMBER_LIST_STORE_FAULTS=1)
target_link_libraries(list_store_faults_test PRIVATE ember ember_frontend Threads::Threads)
foreach(_lf 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21)
    add_test(NAME list_store_fault_${_lf} COMMAND ${CMAKE_COMMAND} -DEXE=${EMBER_TEST_TOOL_DIR}/list_store_faults_test -DARGS=guard
        -DENVVAR=LIST_FAULT -DENVVAL=${_lf} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/expect_fail.cmake)
    set_tests_properties(list_store_fault_${_lf} PROPERTIES TIMEOUT 60)
endforeach()
endif()

# ---- Stable C ABI (GA-EMBED-02: include/ember/ember.h) ----
if(NOT EMBER_WASM_INTERP)
    add_library(ember_c_api STATIC src/ember_c_api.cpp)
    target_include_directories(ember_c_api PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(ember_c_api PUBLIC ember ember_frontend)

    add_executable(ember_c_api_test tests/ember_c_api_test.c)
    set_target_properties(ember_c_api_test PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF)
    if(NOT MSVC)
        target_compile_options(ember_c_api_test PRIVATE -Wall -Wextra -Werror -pedantic)
    endif()
    target_link_libraries(ember_c_api_test PRIVATE ember_c_api)
    if(EMBER_NO_JIT)
        target_compile_definitions(ember_c_api_test PRIVATE EMBER_TEST_EXPECT_NO_JIT=1)
    endif()
    add_test(NAME ember_c_api COMMAND ember_c_api_test)
    set_tests_properties(ember_c_api PROPERTIES TIMEOUT 60)
endif()
