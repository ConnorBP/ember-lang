/*
 * ember_c_api_test.c - Pure-C test suite for include/ember/ember.h (GA-EMBED-02).
 * Compiled strictly as C99/C11 with no C++ compiler or headers.
 */
#include "ember/ember.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg) do {                                            \
    if (!(cond)) {                                                       \
        fprintf(stderr, "FAIL line %d: %s\n", __LINE__, (msg));          \
        g_failures++;                                                    \
        return;                                                          \
    }                                                                    \
} while (0)

typedef struct host_state {
    int64_t bias;
    int64_t calls;
    int64_t trap_on_value;
} host_state;

static int64_t native_add_bias(void* user_data, const int64_t* args, int32_t argc, int32_t* out_trap) {
    host_state* st = (host_state*)user_data;
    if (!st || argc != 2) {
        if (out_trap) *out_trap = EMBER_TRAP_BAD_CALL_TARGET;
        return 0;
    }
    st->calls++;
    if (args[0] == st->trap_on_value) {
        if (out_trap) *out_trap = EMBER_TRAP_ASSERT_FAILED;
        return 0;
    }
    return args[0] + args[1] + st->bias;
}

static int64_t native_sum4(void* user_data, const int64_t* args, int32_t argc, int32_t* out_trap) {
    (void)user_data;
    if (argc != 4) {
        if (out_trap) *out_trap = EMBER_TRAP_BAD_CALL_TARGET;
        return 0;
    }
    return args[0] + args[1] * 10 + args[2] * 100 + args[3] * 1000;
}

static int64_t native_const(void* user_data, const int64_t* args, int32_t argc, int32_t* out_trap) {
    host_state* st = (host_state*)user_data;
    (void)args;
    if (argc != 0) {
        if (out_trap) *out_trap = EMBER_TRAP_BAD_CALL_TARGET;
        return 0;
    }
    return st ? st->bias : 0;
}

static int64_t native_priv(void* user_data, const int64_t* args, int32_t argc, int32_t* out_trap) {
    (void)user_data;
    (void)args;
    (void)argc;
    (void)out_trap;
    return 999;
}

static void test_version_and_validation(void) {
    ember_engine_config cfg;
    ember_engine* eng = NULL;
    ember_status st;

    CHECK(ember_c_abi_version() == EMBER_C_ABI_VERSION, "ABI version mismatch");

    /* Invalid struct_size must be rejected. */
    memset(&cfg, 0, sizeof(cfg));
    st = ember_engine_create(&cfg, &eng);
    CHECK(st == EMBER_ERR_INVALID_ARG && eng == NULL, "zero struct_size should fail");

    /* NULL out_engine must fail cleanly. */
    st = ember_engine_create(NULL, NULL);
    CHECK(st == EMBER_ERR_INVALID_ARG, "NULL out_engine should fail");

    /* Unknown backend must fail. */
    ember_engine_config_default(&cfg);
    cfg.backend = 99;
    st = ember_engine_create(&cfg, &eng);
    CHECK(st == EMBER_ERR_INVALID_ARG && eng == NULL, "invalid backend should fail");

    /* Valid default engine. */
    st = ember_engine_create(NULL, &eng);
    CHECK(st == EMBER_OK && eng != NULL, "default engine create failed");

#if defined(EMBER_TEST_EXPECT_NO_JIT)
    CHECK(ember_engine_backend(eng) == EMBER_BACKEND_INTERP, "NO_JIT AUTO must pick INTERP");
    {
        ember_engine* jeng = NULL;
        ember_engine_config_default(&cfg);
        cfg.backend = EMBER_BACKEND_JIT;
        st = ember_engine_create(&cfg, &jeng);
        CHECK(st == EMBER_ERR_UNSUPPORTED && jeng == NULL, "NO_JIT backend JIT must return UNSUPPORTED");
    }
#else
    CHECK(ember_engine_backend(eng) == EMBER_BACKEND_JIT, "JIT AUTO should pick JIT on this host");
#endif

    /* Invalid native argc values must fail. */
    st = ember_engine_register_native(eng, "bad_neg", -1, 0, native_const, NULL);
    CHECK(st == EMBER_ERR_INVALID_ARG, "argc < 0 must fail");
    st = ember_engine_register_native(eng, "bad_big", EMBER_C_MAX_ARGS + 1, 0, native_const, NULL);
    CHECK(st == EMBER_ERR_INVALID_ARG, "argc > 4 must fail");

    ember_engine_destroy(eng);
}

static void run_suite_for_backend(uint32_t backend, const char* label) {
    ember_engine_config cfg;
    ember_engine* eng = NULL;
    ember_module* mod = NULL;
    ember_status st;
    ember_trap_info trap;
    int64_t out = 0;
    host_state hs;

    const char* src_v1 =
        "global counter: i64 = 10;\n"
        "fn get_const() -> i64 { return host_const(); }\n"
        "fn add2(a: i64, b: i64) -> i64 { return host_add_bias(a, b); }\n"
        "fn sum4(a: i64, b: i64, c: i64, d: i64) -> i64 { return host_sum4(a, b, c, d); }\n"
        "fn bump(delta: i64) -> i64 { counter = counter + delta; return counter; }\n"
        "fn noop(x: i64) -> void { counter = counter + x; }\n"
        "fn div_test(a: i64, b: i64) -> i64 { return a / b; }\n"
        "fn spin(n: i64) -> i64 {\n"
        "    let mut i: i64 = 0;\n"
        "    while (i < n) { i = i + 1; }\n"
        "    return i;\n"
        "}\n";

    const char* src_bad =
        "fn broken() -> i64 { return 1 + ; }\n";

    const char* src_v2 =
        "global counter: i64 = 10;\n"
        "global extra: i64 = 55;\n"
        "fn bump(delta: i64) -> i64 { counter = counter + delta * 2; return counter; }\n"
        "fn get_extra() -> i64 { return extra; }\n";

    const char* src_priv =
        "fn call_priv() -> i64 { return host_priv(); }\n";

    printf("[%s] running suite\n", label);

    hs.bias = 100;
    hs.calls = 0;
    hs.trap_on_value = -777;

    ember_engine_config_default(&cfg);
    cfg.backend = backend;
    cfg.perm_mask = EMBER_PERM_NONE;
    cfg.step_budget = 5000;

    st = ember_engine_create(&cfg, &eng);
    CHECK(st == EMBER_OK && eng != NULL, "engine create failed");
    if (backend == EMBER_BACKEND_INTERP) {
        CHECK(ember_engine_backend(eng) == EMBER_BACKEND_INTERP, "expected INTERP backend");
    }

    CHECK(ember_engine_register_native(eng, "host_const", 0, 0, native_const, &hs) == EMBER_OK,
          "register host_const failed");
    CHECK(ember_engine_register_native(eng, "host_add_bias", 2, 0, native_add_bias, &hs) == EMBER_OK,
          "register host_add_bias failed");
    CHECK(ember_engine_register_native(eng, "host_sum4", 4, 0, native_sum4, &hs) == EMBER_OK,
          "register host_sum4 failed");
    CHECK(ember_engine_register_native(eng, "host_priv", 0, EMBER_PERM_CONSOLE, native_priv, &hs) == EMBER_OK,
          "register host_priv failed");

    /* Permission gating: engine has perm_mask == 0, native requires EMBER_PERM_CONSOLE. */
    st = ember_compile(eng, src_priv, strlen(src_priv), "priv_test", &mod);
    CHECK(st == EMBER_ERR_COMPILE && mod == NULL, "unpermitted native call must fail compile");
    CHECK(ember_module_diagnostic_count(eng) >= 1, "expected diagnostic for permission denial");
    {
        ember_diagnostic d;
        CHECK(ember_module_diagnostic_at(eng, 0, &d) == EMBER_OK && d.message != NULL && d.message[0] != '\0',
              "diagnostic_at failed");
        CHECK(d.severity == EMBER_DIAG_ERROR, "permission diagnostic should be error");
    }

    /* Compile v1 module. */
    st = ember_compile(eng, src_v1, strlen(src_v1), "main_mod", &mod);
    CHECK(st == EMBER_OK && mod != NULL, ember_engine_last_error(eng));

    /* 0-arg native call via user_data. */
    st = ember_call_i64(mod, "get_const", NULL, 0, &out, &trap);
    CHECK(st == EMBER_OK && out == 100, "get_const returned unexpected value");

    /* 2-arg call with native user_data + call counting. */
    {
        int64_t args[2] = {20, 3};
        st = ember_call_i64(mod, "add2", args, 2, &out, &trap);
        CHECK(st == EMBER_OK && out == 123 && hs.calls == 1, "add2 returned unexpected value");
    }

    /* 4-arg call through both script and native callback. */
    {
        int64_t args[4] = {1, 2, 3, 4};
        st = ember_call_i64(mod, "sum4", args, 4, &out, &trap);
        CHECK(st == EMBER_OK && out == 4321, "sum4 returned unexpected value");
    }

    /* Native-initiated trap via out_trap. */
    {
        int64_t args[2] = {-777, 1};
        st = ember_call_i64(mod, "add2", args, 2, &out, &trap);
        CHECK(st == EMBER_ERR_TRAP && trap.code == EMBER_TRAP_ASSERT_FAILED,
              "native trap should return EMBER_ERR_TRAP with ASSERT_FAILED");
    }

    /* Divide-by-zero runtime trap with populated trap info. */
    {
        int64_t args[2] = {10, 0};
        st = ember_call_i64(mod, "div_test", args, 2, &out, &trap);
        CHECK(st == EMBER_ERR_TRAP && trap.code == EMBER_TRAP_DIV_BY_ZERO,
              "div by zero should report EMBER_TRAP_DIV_BY_ZERO");
        CHECK(trap.function[0] != '\0' && trap.message[0] != '\0',
              "trap function/message should be populated");
    }

    /* Step budget exhaustion trap. */
    {
        int64_t args[1] = {100000};
        st = ember_call_i64(mod, "spin", args, 1, &out, &trap);
        CHECK(st == EMBER_ERR_TRAP && trap.code == EMBER_TRAP_BUDGET_EXCEEDED,
              "spin should report EMBER_TRAP_BUDGET_EXCEEDED");
    }

    /* Missing function and bad argc. */
    st = ember_call_i64(mod, "does_not_exist", NULL, 0, &out, &trap);
    CHECK(st == EMBER_ERR_NOT_FOUND, "missing function should return EMBER_ERR_NOT_FOUND");
    st = ember_call_i64(mod, "add2", NULL, 0, &out, &trap);
    CHECK(st == EMBER_ERR_INVALID_ARG, "wrong argc should return EMBER_ERR_INVALID_ARG");

    /* Stateful global + void call wrapper. */
    {
        int64_t args[1] = {5};
        st = ember_call_i64(mod, "bump", args, 1, &out, &trap);
        CHECK(st == EMBER_OK && out == 15, "first bump should return 15");
        st = ember_call_void(mod, "noop", args, 1, &trap);
        CHECK(st == EMBER_OK, "ember_call_void failed");
    }

    /* Failed reload must leave old module intact and expose diagnostics. */
    st = ember_reload(eng, mod, src_bad, strlen(src_bad));
    CHECK(st == EMBER_ERR_COMPILE, "bad reload should return EMBER_ERR_COMPILE");
    CHECK(ember_module_diagnostic_count(eng) >= 1, "bad reload should record diagnostics");
    {
        int64_t args[1] = {1};
        st = ember_call_i64(mod, "bump", args, 1, &out, &trap);
        CHECK(st == EMBER_OK && out == 21, "old module state must remain intact after failed reload");
    }

    /* Successful reload preserves compatible plain global `counter` (21) and initializes `extra` (55). */
    st = ember_reload(eng, mod, src_v2, strlen(src_v2));
    CHECK(st == EMBER_OK, ember_engine_last_error(eng));
    {
        int64_t args[1] = {4};
        st = ember_call_i64(mod, "bump", args, 1, &out, &trap);
        CHECK(st == EMBER_OK && out == 29, "reloaded bump should see preserved counter=21 and add 8");
        st = ember_call_i64(mod, "get_extra", NULL, 0, &out, &trap);
        CHECK(st == EMBER_OK && out == 55, "reloaded extra global should be initialized to 55");
    }

    ember_module_destroy(mod);
    ember_engine_destroy(eng);
}

static void test_permission_granted(void) {
    ember_engine_config cfg;
    ember_engine* eng = NULL;
    ember_module* mod = NULL;
    int64_t out = 0;
    const char* src = "fn call_priv() -> i64 { return host_priv(); }\n";

    ember_engine_config_default(&cfg);
    cfg.perm_mask = EMBER_PERM_CONSOLE;
    CHECK(ember_engine_create(&cfg, &eng) == EMBER_OK && eng != NULL, "perm engine create failed");
    CHECK(ember_engine_register_native(eng, "host_priv", 0, EMBER_PERM_CONSOLE, native_priv, NULL) == EMBER_OK,
          "register permitted native failed");
    CHECK(ember_compile(eng, src, strlen(src), "perm_ok", &mod) == EMBER_OK && mod != NULL,
          "permitted compile should succeed");
    CHECK(ember_call_i64(mod, "call_priv", NULL, 0, &out, NULL) == EMBER_OK && out == 999,
          "permitted native call should return 999");

    ember_module_destroy(mod);
    ember_engine_destroy(eng);
}

int main(void) {
    test_version_and_validation();
    run_suite_for_backend(EMBER_BACKEND_INTERP, "interp");
#if !defined(EMBER_TEST_EXPECT_NO_JIT)
    run_suite_for_backend(EMBER_BACKEND_JIT, "jit");
#endif
    test_permission_granted();

    if (g_failures != 0) {
        fprintf(stderr, "ember_c_api_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("ember_c_api_test: ALL PASSED\n");
    return 0;
}
