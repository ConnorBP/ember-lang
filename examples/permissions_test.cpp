// Standalone test for GA-SAFE-04 granular permission bits in src/binding_builder.hpp.
#include "../src/binding_builder.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

static int g_fail = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL: %s\n", (msg));                         \
            ++g_fail;                                                          \
        }                                                                      \
    } while (0)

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

    if (g_fail != 0) return 1;
    std::printf("permissions_test: PASS\n");
    return 0;
}
