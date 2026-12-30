// Standalone test for GA-SAFE-04 granular permission bits in src/binding_builder.hpp
// and granular sema() enforcement in src/sema.cpp.
#include "../src/binding_builder.hpp"
#include "../src/lexer.hpp"
#include "../src/lifecycle.hpp"
#include "../src/parser.hpp"
#include "../src/sema.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>

static int g_fail = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL: %s\n", (msg));                         \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

static ember::SemaResult run_sema(
    const char* src,
    const std::unordered_map<std::string, ember::NativeSig>& natives,
    uint32_t perms) {
    auto lr = ember::tokenize(src, "permissions_test.ember");
    CHECK(lr.ok, "tokenize succeeded");
    auto pr = ember::parse(std::move(lr.toks));
    CHECK(pr.ok, "parse succeeded");
    auto slots = ember::assign_script_slots(pr.program);
    auto layouts = ember::build_struct_layouts(pr.program);
    return ember::sema(pr.program, natives, slots, perms, nullptr, &layouts);
}

static bool has_err(const ember::SemaResult& sr, const std::string& needle) {
    for (const auto& e : sr.errors) {
        if (e.msg.find(needle) != std::string::npos) return true;
    }
    return false;
}

int main() {
    using namespace ember;

    const uint32_t bits[] = {
        PERM_CONSOLE, PERM_FS_READ, PERM_FS_WRITE,
        PERM_PROCESS, PERM_NATIVE_CODE, PERM_THREAD,
    };
    uint32_t combined = 0;
    for (size_t i = 0; i < sizeof(bits) / sizeof(bits[0]); ++i) {
        CHECK(bits[i] != 0, "permission bit is non-zero");
        CHECK((bits[i] & (bits[i] - 1)) == 0, "permission bit is a single bit");
        CHECK((combined & bits[i]) == 0, "permission bits are pairwise distinct");
        combined |= bits[i];
    }
    CHECK(PERM_FFI == combined, "PERM_FFI equals the union of all capability bits");

    CHECK(has_required_perms(0, 0), "no perms satisfies no requirement");
    CHECK(has_required_perms(PERM_FFI, 0), "PERM_FFI satisfies no requirement");
    CHECK(has_required_perms(PERM_FFI, PERM_FFI), "PERM_FFI satisfies PERM_FFI");
    CHECK(has_required_perms(PERM_FFI, PERM_FS_READ | PERM_FS_WRITE),
          "PERM_FFI satisfies any subset");
    CHECK(!has_required_perms(0, PERM_FS_READ), "0 lacks PERM_FS_READ");
    CHECK(!has_required_perms(PERM_FS_READ, PERM_FS_READ | PERM_FS_WRITE),
          "partial grant fails combined requirement");
    CHECK(!has_required_perms(PERM_FS_READ, PERM_FFI),
          "partial grant fails PERM_FFI requirement");
    CHECK(has_required_perms(PERM_NATIVE_CODE, PERM_NATIVE_CODE),
          "exact single capability satisfies itself");
    CHECK(!has_required_perms(PERM_CONSOLE, PERM_NATIVE_CODE),
          "PERM_CONSOLE does not grant PERM_NATIVE_CODE");

    CHECK(missing_perms_name(PERM_FFI, PERM_FFI).empty(),
          "no missing perms yields empty string");
    CHECK(missing_perms_name(0, PERM_FFI) == "PERM_FFI",
          "missing all of PERM_FFI keeps PERM_FFI diagnostic label");
    CHECK(missing_perms_name(0, PERM_NATIVE_CODE) == "PERM_NATIVE_CODE",
          "single missing capability names itself");
    CHECK(missing_perms_name(PERM_FS_READ, PERM_FS_READ | PERM_FS_WRITE) ==
              "PERM_FS_WRITE",
          "partial grant reports only missing bit");
    CHECK(missing_perms_name(0, PERM_FS_READ | PERM_PROCESS) ==
              "PERM_FS_READ|PERM_PROCESS",
          "multiple missing capabilities joined with |");

    // Granular sema() enforcement checks using synthetic native signatures.
    BindingBuilder b;
    b.add("call_raw",      type_i64(), {type_i64(), type_i64()}, nullptr, PERM_NATIVE_CODE);
    b.add("make_executable", type_i64(), {type_i64()},           nullptr, PERM_NATIVE_CODE);
    b.add("stub_fs_rw",    type_i64(), {},                       nullptr, PERM_FS_READ | PERM_FS_WRITE);
    b.add("stub_ffi_only", type_i64(), {},                       nullptr, PERM_FFI);
    NativeTable t = b.build();

    {
        auto sr = run_sema("fn main() -> i64 { return call_raw(0, 0); }\n", t.natives, 0u);
        CHECK(!sr.ok, "sema rejects call_raw with no perms");
        CHECK(has_err(sr, "function 'call_raw' requires PERM_NATIVE_CODE permission"),
              "sema reports PERM_NATIVE_CODE for call_raw");
        CHECK(sr.first_native_code_call == "call_raw",
              "sema records first_native_code_call for call_raw");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return call_raw(0, 0); }\n", t.natives, PERM_NATIVE_CODE);
        CHECK(sr.ok, "sema accepts call_raw with PERM_NATIVE_CODE");
        CHECK(sr.first_native_code_call == "call_raw",
              "sema records first_native_code_call when granted");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return make_executable(0); }\n", t.natives, PERM_FFI);
        CHECK(sr.ok, "sema accepts make_executable with PERM_FFI alias");
        CHECK(sr.first_native_code_call == "make_executable",
              "sema records first_native_code_call for make_executable");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return stub_fs_rw(); }\n", t.natives, PERM_FS_READ);
        CHECK(!sr.ok, "sema rejects partial grant for PERM_FS_READ|PERM_FS_WRITE");
        CHECK(has_err(sr, "function 'stub_fs_rw' requires PERM_FS_WRITE permission"),
              "sema reports only missing bit PERM_FS_WRITE");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return stub_ffi_only(); }\n", t.natives, PERM_NATIVE_CODE);
        CHECK(!sr.ok, "sema rejects PERM_NATIVE_CODE alone for PERM_FFI native");
        CHECK(has_err(sr, "function 'stub_ffi_only' requires PERM_CONSOLE|PERM_FS_READ|PERM_FS_WRITE|PERM_PROCESS|PERM_THREAD permission"),
              "sema lists missing bits when partial grant fails PERM_FFI");
    }
    {
        auto sr = run_sema("fn main() -> i64 { return stub_ffi_only(); }\n", t.natives, 0u);
        CHECK(!sr.ok, "sema rejects 0 perms for PERM_FFI native");
        CHECK(has_err(sr, "function 'stub_ffi_only' requires PERM_FFI permission"),
              "sema preserves exact PERM_FFI message when no bits are granted");
    }

    if (g_fail != 0) return 1;
    std::printf("permissions_test: PASS\n");
    return 0;
}
