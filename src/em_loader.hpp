// ember `.em` loader API (docs/BUNDLING_AND_EM_MODULES.md Section 2.5)
//
// The load-side counterpart to em_writer.{hpp,cpp}. Reads the on-disk
// binary defined in em_file.hpp / Section 2.2 and produces a `LoadedModule` the
// runtime (ember_call, hot reload) treats identically to a JIT-compiled
// module: per-function exec pages with relocations patched to the live
// dispatch-table + globals-block addresses, plus a name→slot directory.
//
// No regalloc, no emit, no parser, no sema. Load is header-read + memcpy +
// two pointer writes per function (Section 2.5 step 6's payoff). The relocations
// are the only post-memcpy work: each AbsFixup baked by the emitter's
// `mov_reg_imm64_external` (Section 2.4) is repointed at the load-time address of
// the module's dispatch table (kind 0) or globals block (kind 1).
//
// Field/byte order on disk is byte-identical to em_writer.cpp; this loader
// mirrors the writer's emit order (header → per-fn records → globals block
// → name directory) and its LE-by-shifts style. See em_loader.cpp for the
// matching read helpers.
//
// Cross-module relocs (kind 2, docs/MODULES.md Section 3) require a ModuleRegistry to be
// supplied to the loader: a module that contains a `mov r11, [registry_base +
// ...]` call site was serialized against some registry's base, and on load into
// a fresh process that base is at a different address. The loader patches the
// kind-2 imm64 with the supplied registry's `base()`. If a kind-2 reloc is
// encountered but no registry was supplied, the load fails with an error - a
// cross-module call site with no registry to bind to would execute a wild
// jump on the first call, which is worse than a loud load-time reject.
//
// COMPATIBILITY: historical v1 remains ABI/process-trusted and exposes unknown
// signatures. v2 is cross-process bindable: it checks deterministic compiler/
// target identities before allocation, carries canonical export signatures,
// function-local rodata relocations, and resolves symbolic natives exclusively
// through the host allowlist. v3 (F1 visibility, docs/spec/SPEC_AUDIT_2026-07-10.md
// F1) keeps the v2 per-function record layout byte-identical and repurposes the
// name directory as the module's EXPORT TABLE (only `pub fn`/bare-`fn` entries;
// `priv fn` helpers are serialized but absent from the directory, so they are
// not callable cross-module and `build_em_exports` does not export them). The
// loader accepts v1, v2, and v3. v4 (F2, docs/spec/SPEC_AUDIT_2026-07-10.md F2)
// keeps the v3 layout byte-identical and appends an additive Ed25519 signature
// block after the name directory; the loader verifies that signature over the
// v3 content (header -> end of name directory) BEFORE alloc_executable_rw and
// rejects the module on mismatch — a maliciously-modified `.em` is rejected
// rather than executed. The loader accepts v1, v2, v3, and v4. The build_id /
// abi_hash stay the COMPATIBILITY check; the v4 signature is the CONTENT
// authentication the v2/v3 identity hash is NOT. See `EmVerifyPolicy` for the
// dev-mode vs signed-only key-management model.
//
// prism port note (docs/planning/RESTRUCTURE_PLAN.md Section 5): the standalone loader used an
// RAII `ExecArena` per function (owning a VirtualAlloc page); prism's
// `jit_memory` is simpler - `alloc_executable`/`free_executable` return/own
// raw `void*` pages with no RAII wrapper. `LoadedModule` therefore holds
// `std::vector<void*> pages` (the exec allocations) and frees them via
// `free_executable` in its destructor. The two-pass + pre-sizing invariant
// is preserved verbatim (dispatch/globals reserved before reloc patching so
// their `.data()` is stable).

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <unordered_map>

#include "sema.hpp"

#include "em_file.hpp"          // EM_MAGIC, EM_VERSION, EM_NO_ENTRY, EM_HEADER_SIZE, EmReloc
#include "jit_memory.hpp"       // alloc_executable / free_executable
#include "module_registry.hpp"  // ModuleRegistry (kind-2 reloc target, docs/MODULES.md Section 3)
#include "thin_ir.hpp"          // ThinFunction (LoadedPortableModule)

namespace ember {

struct CodeGenCtx;

// F2 (docs/spec/SPEC_AUDIT_2026-07-10.md F2): the .em CONTENT-AUTHENTICATION
// policy a host passes to load_em_file. This is the secure-boot-style opt-in:
//
//   - trusted_keys EMPTY  -> DEV MODE. The loader accepts unsigned modules
//     only as far as EmLoadPolicy says so (allow_unsigned_ir for v5/v6,
//     allow_raw_x86 for v1/v2/v3); by default it accepts none. A v4 (signed)
//     module is REJECTED with a clear error ("v4 module requires a
//     verification key; host provided none") — a v4 module IS signed, so
//     running it without verifying would be worse than running honest
//     unsigned dev code. Existing tests/demos use the unsigned path here.
//
//   - trusted_keys NON-EMPTY -> SIGNED-ONLY MODE. Every unsigned version —
//     v1/v2/v3 AND the IR formats v5/v6 — is REJECTED ("host mandates signed
//     modules; this is an unsigned vN module"); a v4 module loads ONLY if its
//     signature verifies against one of the trusted keys. The signing key
//     stays OFF the host; the host gets only the verification public keys.
//     The check runs BEFORE the module is parsed (F141): only the 8-byte
//     magic/version prefix and the fixed-position trailing signature block
//     are read until the Ed25519 signature has verified. v4 is raw x86, so
//     signed-only mode loads nothing unless EmLoadPolicy::allow_raw_x86 is
//     also set (v5/v6 have no signed variant yet).
//     Every trusted key is validated first (F138): a key that is not a
//     canonical encoding of a large-order curve point (e.g. all-zero, the
//     identity 01 00..00, other small-order points) makes signatures
//     forgeable, so the whole load fails with "invalid trusted key".
//
// `null` policy (the default arg) == DEV MODE (empty keyring): what an
// unsigned module may do is then EmLoadPolicy's decision alone.
// NOTE: no shipped host (ember_cli / stub / bundler) fills
// the keyring today; there is no `--verify-em-key` CLI flag. A host opts into
// signed-only mode by passing a non-empty keyring itself.
struct EmVerifyPolicy {
    std::vector<std::array<uint8_t, 32>> trusted_keys;
    bool signed_only() const { return !trusted_keys.empty(); }
};

// EmLoadPolicy — the load-side SAFETY policy a host passes to load_em_file /
// load_em_bytes. This is the red-team-audit (docs/audit/EM_FORMAT_RED_TEAM
// 2026-07-11) fix surface: two load-side gates that were previously
// compile-side-only or absent entirely.
//
//   - module_permissions: the permission bits (PERM_FFI etc.) granted to the
//     LOADING module. Finding B: the loader's native binding resolution now
//     checks NativeSig::permission against this — a native flagged PERM_FFI is
//     rejected at bind time if the loading module lacks the FFI bit. This
//     closes the hand-crafted-.em bypass of sema's compile-time PERM_FFI gate.
//     Default 0 (no permissions) is the secure default: a host that passes no
//     policy gets no FFI natives bound, matching the compile-side default.
//
//   - allow_raw_x86: if false (the default), the loader REFUSES raw x86 in
//     ALL its forms: (a) v1-v4 modules (the whole module is raw x86), and
//     (b) v5 modules that contain ANY raw-x86 fallback function (is_ir=0 in
//     the v5 per-function record). Both are an arbitrary-code-execution
//     surface by construction (the loader maps the bytes executable with no
//     validation). If true, raw x86 is accepted subject to the existing
//     EmVerifyPolicy: v1-v4 modules load as before (dev mode: unsigned
//     v1/v2/v3 accepted, v4 rejected; signed-only: v4 accepted if signed),
//     and a v5 module's raw-x86 fallback functions load as raw x86 alongside
//     the re-emitted IR functions (mixed mode). This flag is the back-compat
//     / dev-test opt-in; production hosts that load untrusted .em should
//     leave it false.
//
//   - allow_unsigned_ir: if false (the default), an UNSIGNED v5/v6 module is
//     refused before it is parsed; see the field.
//
// `null` policy (the default arg) == the SECURE DEFAULT: module_permissions =
// 0, allow_raw_x86 = false, allow_unsigned_ir = false: only a module whose
// signature verifies is loaded. A host that loads v1-v4 artifacts OR mixed/raw
// v5 artifacts (existing tests, the CLI under --allow-raw-em, the
// standalone-exe stub) passes a non-null policy with allow_raw_x86 = true.
// See docs/audit/EM_FORMAT_RED_TEAM_2026-07-11.md Finding B + the raw-x86
// recommendation, and the v5 mixed-mode secure-default gate in
// load_em_bytes_impl (MAINTENANCE_LOG 2026-07-12).
//
//   - context_reg_guards + trap_stub (F124, opt-in): runtime guard storage for
//     re-emitted v5/v6 IR. With the default (false) the load-time re-emit has
//     NO budget/depth storage, so serialized BudgetCheck/DepthCheck ops emit
//     nothing: a loaded IR module is NOT budget- or depth-metered (a
//     `while(true){}` hangs the host; unbounded recursion overflows the native
//     stack). With context_reg_guards = true the re-emitted code meters budget
//     and call depth through the context register (r14 on x86-64, x19 on
//     AArch64) and traps through `trap_stub` (a `void(context_t*, int reason,
//     const char* detail)` that must not return — it longjmps to the host's
//     checkpoint). The loader also NORMALIZES the IR's guard ops first (a
//     depth check before every call, a budget charge on every back edge and
//     catch landing, no zero-cost charges), so a blob that omits or forges
//     them is still metered. The host MUST then enter every loaded entry
//     through the ember_call_* thunks with a live context_t (budget, depth,
//     checkpoint); calling such code through a raw function pointer reads a
//     garbage context register. context_reg_guards without a trap_stub is
//     rejected (a guard trap would otherwise be ud2/brk and kill the host).
//     The same context register makes the IR's try/catch ops live (TryCatch /
//     CatchCleanup / Throw drive context_t::catch_depth and catch_bufs), so
//     every loaded function's handler pushes/pops must balance on every path
//     and every return must close its handlers (R1); this is checked for every
//     IR function, before any executable page.
//
// Every v5/v6 IR function is also bound to its RECORDED signature (R6): the
// IR's parameter types, return type and struct-return shape must equal the
// file's EmSignature, so signatures_by_slot (what hosts check before calling
// an entry, and what build_em_exports gives cross-module callers) describes
// the code that actually runs. Every CallScript must pass exactly its
// callee's parameter types (R2), and every CallIndirect site is re-emitted
// against the call-target allowlist for its own signature class
// (LoadedModule::indirect_allowlists; one bitmap per distinct call-site
// signature class, shared by all sites of that class -- CX-20 / B-L9).
// Arithmetic-mode acceptance (--debug). A module's header flag
// EM_FLAG_CHECKED_ARITH records the mode it was compiled in; the loader refuses
// a mismatch BEFORE publishing code. A null policy means ReleaseOnly.
enum class EmArithMode : uint8_t { ReleaseOnly, DebugOnly, Any };

struct EmLoadPolicy {
    uint32_t module_permissions = 0;
    bool allow_raw_x86 = false;
    bool context_reg_guards = false;
    void* trap_stub = nullptr;
    EmArithMode arith_mode = EmArithMode::ReleaseOnly;
    // Optional signature enforcement:
    //   - require_signature: reject any unsigned module (even if no keyring
    //     was passed; fails closed if neither EmVerifyPolicy::trusted_keys nor
    //     required_pubkey is supplied).
    //   - required_pubkey: optional 32-byte Ed25519 public key pinning. When
    //     non-null, the module must carry a valid EMSG trailer signed by this
    //     exact key (and, if EmVerifyPolicy::trusted_keys is also non-empty,
    //     the key must be present in that keyring).
    bool require_signature = false;
    const uint8_t* required_pubkey = nullptr;
    // An UNSIGNED v5/v6 module (IR) is refused unless this is set. Its IR is
    // checked before it is compiled, but that check is no proof of memory
    // safety: set this only for modules whose maker you trust with the
    // process, as for raw code. allow_raw_x86 implies it (machine code is the
    // stronger grant). A module whose signature verifies never needs it.
    bool allow_unsigned_ir = false;
};

struct EmV6HostCaps {
    bool keyed_dispatch_runtime = false;
    bool blob_v2_re_emit = true;
    std::vector<std::pair<std::string, uint32_t>> registered_strategies;
    bool allow_identity_mode = true;
    bool allow_keyed_mode = false;
    bool allow_raw_x86 = false;
    bool supports_all_abi_domains = false;
    std::vector<uint64_t> supported_abi_domains;
};

struct RecordBuilderStorage;
struct ModuleDispatchRecord;

// A loaded `.em` module: owns the dispatch table, the globals block, and the
// per-function exec pages. The runtime (ember_call, hot reload) treats this
// identically to a JIT-compiled module.
//
// Ownership:
//   - `dispatch` and `globals` own the backing storage whose addresses are
//     baked as imm64s into the exec pages during load (via the AbsFixup
//     relocations). They MUST NOT realloc after the per-function pages are
//     published + patched: a vector move would change `.data()` and
//     invalidate every baked absolute address. `load_em_file` therefore
//     reserves both vectors to their final size before patching and fills
//     `dispatch` by index (never push_back). See em_loader.cpp's
//     PRE-SIZING INVARIANT comment.
//   - `pages` owns one `void*` exec allocation per function (returned by
//     `alloc_executable`); destroying `LoadedModule` frees every page via
//     `free_executable`. (prism's `jit_memory` has no RAII wrapper, so the
//     destructor does the frees explicitly.)
struct LoadedModule {
    std::vector<void*>                             dispatch;     // dispatch[i] = entry addr of slot i
    std::vector<uint8_t>                            globals;      // the globals block (initial values copied in)
    std::vector<void*>                             pages;        // owns the exec pages (one per function)
    std::vector<std::pair<std::string, uint32_t>>   name_table;  // name -> slot; v3: the EXPORT TABLE (only pub fns)
    uint32_t                                       entry_slot = EM_NO_ENTRY;
    uint32_t                                       format_version = EM_VERSION_V1;
    bool                                           checked_arith = false;  // header EM_FLAG_CHECKED_ARITH (--debug build)
    // v2+ canonical signatures indexed by dispatch slot. Name-directory aliases
    // resolve to a slot first, so duplicate/aliased names cannot lose metadata.
    // Empty for v1 (whose signatures are intentionally ABI-trusted unknown).
    // v3 carries the same per-slot signatures as v2; the difference is which
    // names appear in `name_table` (the export table), not the signature shape.
    std::vector<EmSignature>                       signatures_by_slot;
    bool                                           is_v6 = false;
    bool                                           v6_keyed = false;
    uint8_t                                        v6_dispatch_mode = 0;
    uint32_t                                       v6_logical_slot_count = 0;
    uint32_t                                       v6_physical_slot_count = 0;
    std::shared_ptr<EmV6Metadata>                  v6_metadata;
    std::shared_ptr<RecordBuilderStorage>          v6_record_storage;
    std::shared_ptr<ModuleDispatchRecord>          v6_record;
    // Registered-fn allowlist (one bit per dispatch slot that holds a function)
    // baked by address into re-emitted v5/v6 IR's call-target guard. Must live
    // as long as the module's code; its heap buffer is stable across moves.
    std::vector<uint8_t>                           fn_allowlist;
    // R2: CallIndirect allowlists for re-emitted IR. A function that makes
    // indirect calls is re-emitted against a bitmap that keeps only the
    // slots whose function's signature is compatible with EVERY indirect
    // call site in that function (exact type match, or both in the K1
    // bare-fn scalar class); lambda bodies are never indirect targets of
    // loaded code. One bitmap per distinct set of call-site signature
    // classes, shared (read-only) by every function with that set (CX-20,
    // round 3b), in order of first appearance. fn_allowlist (above) stays
    // the module-wide registered-fn set. Baked by address into the code; the
    // inner buffers are stable across moves.
    std::vector<std::vector<uint8_t>>              indirect_allowlists;
    // RC59 / R8 (K5): the slots (logical for V6, == dispatch slot otherwise)
    // whose function is a COROUTINE BODY, sorted and unique. A body is one
    // that calls the `__ember_coro_yield` native (how both lowerings encode
    // `yield`): its IR has a CallNative of that name, or its raw code carries
    // a native binding of that name. The recorded EmSignature has no
    // coroutine flag, so a host checking only signatures_by_slot would accept
    // one as an entry; a coroutine body is entered only through
    // coroutine_start / coroutine_next, never by a host thunk. entry(),
    // entry_by_name() and resolve_entry_by_name() therefore return nullptr
    // for these slots, and a host that walks name_table itself (a pipe stage
    // table) must check is_coroutine_body() before calling a slot. name_table
    // is NOT pruned: script-to-script calls (`link`) into a yielding function
    // stay legal, as they are within a module.
    std::vector<uint32_t>                          coroutine_body_slots;
    // RX4 (round 3): the slots (same numbering) whose function is a synthetic
    // LAMBDA body, sorted and unique: an IR function whose first real param
    // is the hidden `__env`, or any function named `__lambda_N` (the name
    // sema reserves for them). A lambda body dereferences its first argument
    // as its capture environment, so a host thunk handing it a script value
    // (a pipe stage's input, --load-em's zeroed x0) would make it read
    // through an arbitrary pointer. Same contract as coroutine_body_slots:
    // never a host entry, name_table not pruned, script calls unaffected.
    std::vector<uint32_t>                          lambda_body_slots;

    LoadedModule() = default;
    ~LoadedModule();
    LoadedModule(const LoadedModule&) = delete;
    LoadedModule& operator=(const LoadedModule&) = delete;
    LoadedModule(LoadedModule&& other) noexcept;
    LoadedModule& operator=(LoadedModule&& other) noexcept;

    // Look up a function's entry by name (returns nullptr if not found).
    // O(n) linear scan of name_table; n is small (one entry per EXPORTED
    // function - v3's name_table IS the export table, so a `priv fn` is not
    // reachable here). Matches the writer's name_table convention (Section 2.2).
    // RC59 / RX4: none of entry_by_name / resolve_entry_by_name / entry()
    // ever returns a coroutine body (coroutine_body_slots) or a lambda body
    // (lambda_body_slots) as a host entry.
    void* entry_by_name(const char* name) const;
    void* resolve_entry_by_name(const char* name, uint64_t transient_route_word) const;
    void* entry() const;
    // RC59: true iff `slot` (logical for V6) holds a coroutine body.
    bool is_coroutine_body(uint32_t slot) const;
    // RX4: true iff `slot` (logical for V6) holds a synthetic lambda body.
    bool is_lambda_body(uint32_t slot) const;
    // RC59 / RX4: true iff the slot is never handed out as a host entry
    // (a coroutine body or a lambda body). A host that walks name_table
    // itself checks this before calling a slot.
    bool is_host_entry_refused(uint32_t slot) const;
};

// Load a `.em` file from `path`. Returns true and fills `out` on success;
// returns false and sets *err on any failure (bad magic, bad version, I/O,
// truncated read, unknown reloc kind, a kind-2 reloc with no `registry`). On
// failure `out` is unchanged: parsing/validation and executable pages are
// staged privately, and no dispatch entry/page is published until every
// function and relocation has validated, patched, and sealed successfully.
//
// `registry` is optional (additive, default nullptr): when non-null, kind-2
// (ModuleRegistryBase) relocs are patched with `registry->base()` (docs/MODULES.md
// Section 3 - the cross-module call site's registry hop). When null, encountering a
// kind-2 reloc is a load error (the module has a cross-module call site but
// no registry was supplied to bind it). Kinds 0/1 (DispatchTableBase /
// GlobalsBase) are always patched with the loaded module's own dispatch table
// / globals - they do not need a registry.
//
// Load a `.em` file from `path`. Returns true and fills `out` on success;
// returns false and sets *err on any failure (bad magic, bad version, I/O,
// truncated read, unknown reloc kind, a kind-2 reloc with no `registry`, a v4
// signature that fails verification). On failure `out` is unchanged: parsing,
// signature verification, and executable pages are staged privately, and no
// dispatch entry/page is published until every function and relocation has
// validated, the signature (v4) has verified, patched, and sealed successfully.
//
// `registry` is optional (additive, default nullptr): when non-null, kind-2
// (ModuleRegistryBase) relocs are patched with `registry->base()` (docs/MODULES.md
// Section 3 - the cross-module call site's registry hop). When null, encountering a
// kind-2 reloc is a load error (the module has a cross-module call site but
// no registry was supplied to bind it). Kinds 0/1 (DispatchTableBase /
// GlobalsBase) are always patched with the loaded module's own dispatch table
// / globals - they do not need a registry.
//
// `verify` is optional (additive, default nullptr == DEV MODE, empty keyring):
// the F2 .em content-authentication policy. See `EmVerifyPolicy`. In dev mode
// (null OR an empty keyring) the loader accepts unsigned modules as far as
// `load_policy` allows them (v1/v2/v3: allow_raw_x86; v5/v6: allow_unsigned_ir
// or allow_raw_x86) and rejects a v4 module with a clear error. In signed-only mode (a non-empty keyring, every key
// validated first) the loader rejects every unsigned module (v1/v2/v3/v5/v6)
// and accepts a v4 module only if its Ed25519 signature verifies against one
// of the trusted keys — checked on the raw bytes BEFORE the module is parsed
// and before any executable page is allocated.
//
// `load_policy` is optional (additive, default nullptr == SECURE DEFAULT):
// the load-side safety policy. See `EmLoadPolicy`. The secure default
// (null) grants module_permissions = 0, allow_raw_x86 = false and
// allow_unsigned_ir = false — no unsigned module is accepted, and PERM_FFI-
// gated natives are rejected at bind time. With allow_unsigned_ir alone only
// ALL-IR v5/v6 modules are accepted (a v5 module containing any raw-x86
// fallback function is rejected before any executable allocation). A host that loads v1-v4
// artifacts OR mixed/raw v5 artifacts (back-compat / dev tests) passes a
// non-null policy with allow_raw_x86 = true; a host that trusts the loading
// module with FFI passes module_permissions = PERM_FFI.
//
// No-throw boundary: malformed files, I/O failures, allocation failures,
// signature-verification failures, and standard-library exceptions all surface
// as `false` plus a categorized `*err` message. Disk-controlled counts/sizes
// are bounded before allocation.
bool load_em_file(const char* path, LoadedModule& out, std::string* err,
                  ModuleRegistry* registry = nullptr,
                  const std::unordered_map<std::string, NativeSig>* native_bindings = nullptr,
                  const EmVerifyPolicy* verify = nullptr,
                  const EmLoadPolicy* load_policy = nullptr,
                  const EmV6HostCaps* v6_caps = nullptr);

// Load a `.em` from an in-memory byte buffer (the standalone-exe stub's path —
// the `.em` is appended to the stub's own exe, read into memory, loaded here).
// Same semantics as `load_em_file`: returns true + fills `out` on success,
// false + *err on failure. `registry`/`native_bindings`/`verify` are the same
// optional args. This is the `load_em_file` body AFTER the ifstream read —
// factored out so the file-path and byte-buffer paths share one impl. The
// parsing is already buffer-based (`parse_file` in em_loader.cpp takes a
// `const std::vector<uint8_t>&`), so this is a mechanical split: the buffer
// is copied into the vector `parse_file` expects (O(n), n = .em size; the
// copy is negligible vs exec-page allocation).
//
// No-throw boundary: same as `load_em_file` — malformed data, allocation
// failures, signature-verification failures, and standard-library exceptions
// all surface as `false` plus a categorized `*err` message.
bool load_em_bytes(const uint8_t* data, size_t len, LoadedModule& out,
                   std::string* err,
                   ModuleRegistry* registry = nullptr,
                   const std::unordered_map<std::string, NativeSig>* native_bindings = nullptr,
                   const EmVerifyPolicy* verify = nullptr,
                   const EmLoadPolicy* load_policy = nullptr,
                   const EmV6HostCaps* v6_caps = nullptr);

// A `.em` module loaded for the ThinIR interpreter (GA-IOS-04). Holds the
// deserialized, validated ThinFunctions ready to run via `thin_interp` with
// ZERO executable allocations (never calls alloc_executable / seal_executable /
// emit_x64 / emit_arm64). `dispatch` holds raw pointers into `functions`'s heap
// buffer; moving `LoadedPortableModule` keeps those pointers valid.
struct LoadedPortableModule {
    std::vector<ThinFunction>                      functions;
    std::vector<const ThinFunction*>               dispatch;
    std::vector<uint8_t>                           globals;
    std::vector<std::pair<std::string, uint32_t>>  name_table;
    std::vector<EmSignature>                       signatures_by_slot;
    StructLayoutTable                              structs;
    std::unordered_map<std::string, int>           slot_map;
    std::vector<uint8_t>                           fn_allowlist;
    std::vector<std::vector<uint8_t>>              indirect_allowlists;
    std::vector<uint32_t>                          coroutine_body_slots;
    std::vector<uint32_t>                          lambda_body_slots;
    std::shared_ptr<EmDebugInfo>                   debug_info;
    uint32_t                                       entry_slot = EM_NO_ENTRY;
    uint32_t                                       format_version = EM_VERSION_V5;
    bool                                           portable_ir = false;  // header v2_target_abi == EM_ABI_IR_PORTABLE
    bool                                           checked_arith = false;
    bool                                           is_v6 = false;
    bool                                           v6_keyed = false;
    uint8_t                                        v6_dispatch_mode = 0;
    uint32_t                                       v6_logical_slot_count = 0;
    uint32_t                                       v6_physical_slot_count = 0;
    std::shared_ptr<EmV6Metadata>                  v6_metadata;

    bool is_coroutine_body(uint32_t slot) const;
    bool is_lambda_body(uint32_t slot) const;
    bool is_host_entry_refused(uint32_t slot) const;
    const ThinFunction* entry_fn_by_name(const char* name) const;
    const ThinFunction* entry_fn() const;

    // Populate a CodeGenCtx pointing at this module's globals, structs,
    // slot_map, fn_allowlist, optional EMDB debug map, and the caller's native
    // binding table. Both `*this` and `natives` must outlive interpretation.
    void fill_interp_ctx(CodeGenCtx& ctx,
                         const std::unordered_map<std::string, NativeSig>* natives = nullptr) const;
};

// Portable interpreter load path (GA-IOS-04): accepts all-IR v5/v6 `.em`
// modules (either tagged with `EM_ABI_IR_PORTABLE` on any host, or native
// `EM_TARGET_ABI_HASH` with matching `EM_BUILD_ID`). Enforces the same EMSG
// signature checks, EMDB debug trailer bounds checks, native binding /
// permission checks, IR structural + signature + catch-balance + global-pair +
// GA-SAFE-07/RV10 provenance verification as `load_em_bytes`, and NEVER calls
// alloc_executable / seal_executable / JIT emitters. Rejects v1-v4 and any
// v5/v6 module containing raw-x86 fallback functions even if
// `EmLoadPolicy::allow_raw_x86` is set.
//
// No-throw boundary: same as `load_em_bytes`.
bool load_em_bytes_portable(const uint8_t* data, size_t len,
                            LoadedPortableModule& out,
                            std::string* err,
                            ModuleRegistry* registry = nullptr,
                            const std::unordered_map<std::string, NativeSig>* native_bindings = nullptr,
                            const EmVerifyPolicy* verify = nullptr,
                            const EmLoadPolicy* load_policy = nullptr,
                            const EmV6HostCaps* v6_caps = nullptr);

bool load_em_file_portable(const char* path,
                           LoadedPortableModule& out,
                           std::string* err,
                           ModuleRegistry* registry = nullptr,
                           const std::unordered_map<std::string, NativeSig>* native_bindings = nullptr,
                           const EmVerifyPolicy* verify = nullptr,
                           const EmLoadPolicy* load_policy = nullptr,
                           const EmV6HostCaps* v6_caps = nullptr);

} // namespace ember
