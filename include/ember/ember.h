/*
 * ember.h - Stable C ABI for embedding the Ember language runtime (GA-EMBED-02).
 *
 * Pure C (C99/C11) interface with zero C++ headers leaked and no exceptions
 * crossing the ABI boundary. Every function returns an ember_status code (or a
 * documented scalar/pointer value) and validates pointer/range arguments.
 *
 * Current scope (v1):
 *   - Engine lifecycle with backend selection (AUTO / INTERP / JIT),
 *     permission mask, call-depth limit, and per-call step budget.
 *   - Native host callbacks taking 0..4 int64_t arguments and returning int64_t,
 *     with caller-provided user_data, explicit permission gating, and trap
 *     signaling via out_trap.
 *   - Compiling source buffers into opaque modules with structured compile
 *     diagnostics (errors and warnings).
 *   - Atomic module reload: on compile/emit failure the previous module state
 *     remains intact and callable; on success compatible plain globals (matching
 *     name, type, size, and non-pointer/non-handle representation) are carried
 *     over from the old globals block while changed, new, or non-plain globals
 *     keep their freshly evaluated initializers.
 *   - Calling script functions taking 0..4 i64/u64 arguments and returning a
 *     scalar GP value (int/bool/enum) or void, with structured trap reporting.
 *
 * Threading:
 *   - Distinct ember_engine instances may be used concurrently from separate
 *     threads.
 *   - ember_call_i64 / ember_call_void hold an internal snapshot reference to
 *     the module's active state, so concurrent calls into a module are safe
 *     across ember_reload; each call executes with its own fresh context_t.
 *   - Diagnostics (ember_module_diagnostic_count / _at) and
 *     ember_engine_last_error reflect the most recent operation on the engine
 *     and are invalidated by the next compile/reload/destroy on that engine.
 */
#ifndef EMBER_C_ABI_H
#define EMBER_C_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EMBER_C_ABI_VERSION 1u
#define EMBER_C_MAX_ARGS    4

/* Opaque runtime handles. */
typedef struct ember_engine ember_engine;
typedef struct ember_module ember_module;

/* Status codes returned by C ABI functions. */
typedef enum ember_status {
    EMBER_OK              = 0,
    EMBER_ERR_INVALID_ARG = 1,
    EMBER_ERR_COMPILE     = 2,
    EMBER_ERR_TRAP        = 3,
    EMBER_ERR_NOT_FOUND   = 4,
    EMBER_ERR_UNSUPPORTED = 5,
    EMBER_ERR_IO          = 6,
    EMBER_ERR_INTERNAL    = 7
} ember_status;

/* Execution backend selection. */
typedef enum ember_backend {
    EMBER_BACKEND_AUTO   = 0, /* Use native JIT when built and supported; otherwise interpreter. */
    EMBER_BACKEND_INTERP = 1, /* Always execute through the ThinIR interpreter. */
    EMBER_BACKEND_JIT    = 2  /* Require native JIT; returns EMBER_ERR_UNSUPPORTED if unavailable. */
} ember_backend;

/* Permission bitmask constants (mirroring ember::PERM_*). */
#define EMBER_PERM_NONE        0u
#define EMBER_PERM_CONSOLE     (1u << 0)
#define EMBER_PERM_FS_READ     (1u << 1)
#define EMBER_PERM_FS_WRITE    (1u << 2)
#define EMBER_PERM_PROCESS     (1u << 3)
#define EMBER_PERM_NATIVE_CODE (1u << 4)
#define EMBER_PERM_THREAD      (1u << 5)
#define EMBER_PERM_ALL         (EMBER_PERM_CONSOLE | EMBER_PERM_FS_READ | \
                                EMBER_PERM_FS_WRITE | EMBER_PERM_PROCESS | \
                                EMBER_PERM_NATIVE_CODE | EMBER_PERM_THREAD)

/* Diagnostic severity. */
typedef enum ember_diag_severity {
    EMBER_DIAG_ERROR   = 0,
    EMBER_DIAG_WARNING = 1
} ember_diag_severity;

/* Runtime trap reasons (ordinals match ember::TrapReason). */
typedef enum ember_trap_reason {
    EMBER_TRAP_NONE                   = 0,
    EMBER_TRAP_BOUNDS_CHECK           = 1,
    EMBER_TRAP_BUDGET_EXCEEDED        = 2,
    EMBER_TRAP_STACK_OVERFLOW         = 3,
    EMBER_TRAP_ILLEGAL_INSTRUCTION    = 4,
    EMBER_TRAP_DIV_BY_ZERO            = 5,
    EMBER_TRAP_BAD_CALL_TARGET        = 6,
    EMBER_TRAP_UNHANDLED_THROW        = 7,
    EMBER_TRAP_KEYED_DISPATCH_PADDING = 8,
    EMBER_TRAP_NULL_DEREF             = 9,
    EMBER_TRAP_INTEGER_OVERFLOW       = 10,
    EMBER_TRAP_DIV_OVERFLOW           = 11,
    EMBER_TRAP_OUT_OF_MEMORY          = 12,
    EMBER_TRAP_ASSERT_FAILED          = 13,
    EMBER_TRAP_MISSING_RETURN         = 14
} ember_trap_reason;

/* Engine creation configuration.
 *
 * Zero-initialize and set struct_size = sizeof(ember_engine_config), or call
 * ember_engine_config_default(). Passing NULL to ember_engine_create() uses
 * defaults: AUTO backend, perm_mask = 0 (sandboxed: no privileged natives),
 * max_call_depth = 0 (runtime default 512), step_budget = 0 (unlimited).
 */
typedef struct ember_engine_config {
    uint32_t struct_size;    /* Must be >= sizeof(ember_engine_config). */
    uint32_t backend;        /* ember_backend value. */
    uint32_t perm_mask;      /* Granted EMBER_PERM_* bits; 0 = default sandboxed (no permissions). */
    uint32_t max_call_depth; /* Combined script/native call-depth limit; 0 = default (512). */
    uint64_t step_budget;    /* Coarse step budget per call; 0 = unlimited (INT64_MAX). */
} ember_engine_config;

/* Structured compile diagnostic.
 * message points into engine-owned storage and remains valid until the next
 * ember_compile(), ember_reload(), or ember_engine_destroy() on that engine.
 */
typedef struct ember_diagnostic {
    int32_t     severity; /* ember_diag_severity. */
    uint32_t    line;     /* 1-based line; 0 = unknown. */
    uint32_t    col;      /* 1-based column; 0 = unknown. */
    const char* message;  /* NUL-terminated message text. */
} ember_diagnostic;

/* Structured runtime trap report (caller-owned buffers, no dangling pointers). */
typedef struct ember_trap_info {
    int32_t  code;          /* ember_trap_reason (0 = none). */
    uint32_t line;          /* 1-based line; 0 = unknown. */
    uint32_t col;           /* 1-based column; 0 = unknown. */
    char     function[128]; /* NUL-terminated function name (empty if unknown). */
    char     message[256];  /* NUL-terminated trap detail text. */
} ember_trap_info;

/* Host native callback signature (v1: 0..EMBER_C_MAX_ARGS int64_t args -> int64_t).
 *
 * If the callback stores a non-zero value to *out_trap, the runtime raises a
 * trap after the callback returns. Values matching ember_trap_reason (1..14)
 * preserve that code; any other non-zero value is reported as
 * EMBER_TRAP_UNHANDLED_THROW.
 */
typedef int64_t (*ember_native_fn)(void* user_data,
                                   const int64_t* args,
                                   int32_t argc,
                                   int32_t* out_trap);

/* Returns EMBER_C_ABI_VERSION. */
uint32_t ember_c_abi_version(void);

/* Fills *cfg with default configuration values (no-op if cfg is NULL). */
void ember_engine_config_default(ember_engine_config* cfg);

/* Creates a new engine instance. On failure *out_engine is set to NULL. */
ember_status ember_engine_create(const ember_engine_config* cfg,
                                 ember_engine** out_engine);

/* Destroys an engine instance (no-op if eng is NULL).
 * Modules created by this engine must be destroyed before the engine.
 */
void ember_engine_destroy(ember_engine* eng);

/* Returns the resolved backend (EMBER_BACKEND_INTERP or EMBER_BACKEND_JIT)
 * selected for this engine, or EMBER_BACKEND_INTERP if eng is NULL.
 */
uint32_t ember_engine_backend(const ember_engine* eng);

/* Returns the last error string on the engine (never NULL; "" if none or eng is NULL). */
const char* ember_engine_last_error(const ember_engine* eng);

/* Registers (or replaces) a native callback taking 0..EMBER_C_MAX_ARGS int64_t
 * arguments and returning int64_t. perm_mask specifies the required EMBER_PERM_*
 * bits that a module's engine must grant to call this native (0 = always allowed).
 * Applies to subsequent ember_compile() and ember_reload() calls on this engine.
 * Up to 64 distinct native names may be registered per engine.
 */
ember_status ember_engine_register_native(ember_engine* eng,
                                          const char* name,
                                          int32_t argc,
                                          uint32_t perm_mask,
                                          ember_native_fn fn,
                                          void* user_data);

/* Returns the number of diagnostics recorded by the last compile/reload on eng. */
size_t ember_module_diagnostic_count(const ember_engine* eng);

/* Copies diagnostic at index idx into *out.
 * Returns EMBER_ERR_INVALID_ARG if eng/out is NULL, or EMBER_ERR_NOT_FOUND if idx is out of range.
 */
ember_status ember_module_diagnostic_at(const ember_engine* eng,
                                        size_t idx,
                                        ember_diagnostic* out);

/* Compiles Ember source text into a new module handle.
 * name may be NULL (defaults to "<script>").
 * On error *out_mod is set to NULL, diagnostics are recorded on eng, and
 * EMBER_ERR_COMPILE (or EMBER_ERR_INVALID_ARG / EMBER_ERR_INTERNAL) is returned.
 */
ember_status ember_compile(ember_engine* eng,
                           const char* source,
                           size_t source_len,
                           const char* name,
                           ember_module** out_mod);

/* Destroys a module handle (no-op if mod is NULL). */
void ember_module_destroy(ember_module* mod);

/* Atomically recompiles and swaps mod's executable state with new source.
 * On failure, diagnostics are updated on eng and the previous module state
 * remains intact and callable. On success, compatible plain globals (matching
 * canonical name, type, byte size, and non-pointer/non-handle layout) are
 * preserved from the previous globals block; changed, removed, newly added,
 * or non-plain globals (slices, lambdas, handles, strings) keep their freshly
 * evaluated initializers.
 */
ember_status ember_reload(ember_engine* eng,
                          ember_module* mod,
                          const char* source,
                          size_t source_len);

/* Calls a script function taking 0..EMBER_C_MAX_ARGS plain i64/u64 parameters
 * and returning a GP scalar (integer/bool/enum) or void.
 * out_result may be NULL (return value discarded; void functions yield 0).
 * out_trap may be NULL; when non-NULL it is zeroed on entry and populated on trap.
 */
ember_status ember_call_i64(ember_module* mod,
                            const char* fn_name,
                            const int64_t* args,
                            int32_t argc,
                            int64_t* out_result,
                            ember_trap_info* out_trap);

/* Convenience wrapper for calling a script function and discarding its return value. */
ember_status ember_call_void(ember_module* mod,
                             const char* fn_name,
                             const int64_t* args,
                             int32_t argc,
                             ember_trap_info* out_trap);

#ifdef __cplusplus
}
#endif

#endif /* EMBER_C_ABI_H */
