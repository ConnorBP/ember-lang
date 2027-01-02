# ember - roadmap

Every feature not yet shipped, ordered roughly by dependency and value.
As of 2026-07-11, the trigger-gated "deferral" phase is over and we are
working through the list. Each item carries its **dependency** (what else
must exist first) and its **status** (TODO, in-progress, blocked, or ✓
shipped — items that shipped carry a ✓ marker at their tier entry and are
kept here as the record of what landed). ember is a **C-style procedural
language**: structs
+ free functions, not classes/inheritance/vtables (OOP is a hard non-goal —
see the bottom). The long-term north star is **self-hosting**: an ember
compiler written in ember (work started — `demo/compiler/` is a µ-language
lexer/parser/evaluator all in ember source).

## Shipped ahead of plan (between v0.1 and v0.2)

The `.em` binary bundling format shipped between v0.1 and v0.2 (user-requested, see `BUNDLING_AND_EM_MODULES.md`, `MODULES.md`). It is a single-module pre-compile format: a JIT'd function's post-resolve code + rodata + relocs serialize to a `.em` file, and `load_em_file` repoints the relocs at the loaded module's own dispatch table/globals block and runs the loaded code identically to the JIT'd version (one execution path, proven by `spec/CODEGEN_SPEC.md` Section 15 test 7). The `em_loader` reloc and name-table infrastructure it established became the foundation for the live-modules feature that shipped in **v0.5** (Tier 6, below — bidirectional script↔`.em` cross-module linking via `link "foo.em" as foo;` + `foo::bar()`).

## Shipped v1.0 (the concurrency + Tier 2 batch, commit e5d1814 + follow-ons)

Four features shipped in the v1.0 concurrency + Tier 2 language batch,
three of them pulled forward off this roadmap (each was a tracked
deferral below; each now carries a ✓ shipped marker at its tier entry):

- **Tier 1 `enum`** — script-side `enum E { A, B, C }` + `E::A` qualified
  access; sema rewrites `EnumAccessExpr` to an `IntLit`, no codegen change.
  See Tier 1 below.
- **Tier 2 first-class function references** — `&fn` / `handle(args)` /
  `fn` type keyword + the call-target-provenance guard
  invariant. Two open items documented at the Tier 2 entry (the bare-`fn`
  signature hole, cross-module handles → v2+). See Tier 2 below.
- **Sync queue primitives** (`extensions/sync/`) — atomics, swap buffer,
  SPSC/MPSC/MPMC queues behind i64 handles, internally synchronized host
  storage; the script side stays single-threaded per context (U2).
  Documented at the Tier 5 "Threads" entry (this is the concurrency piece
  short of in-context threading).
- **Context thread-safety** (Option D + B1) — per-thread `context_t`,
  `r14` context-register indirection so one compiled body serves N contexts.
  Documented at the Tier 5 "Threads" entry; the keystone two-thread proof is
  `examples/thread_safety_test.cpp`.

Three follow-on commits then built on the batch: dynamic routine
registration (`extensions/lifecycle/`, `register_routine`/`unregister_routine` —
the Tier 2 dynamic-registration entry below, now ✓ shipped), the CLI `--tick`
wiring to the B1 model (the `--tick` thread-safety bug, fixed), and a demo
script (`examples/scripts/dynamic_registration.ember`). See
`planning/v1.0_INTEGRATION_NOTES.md` §5.

The current tree configures 73 CTest targets total (68 excluding the four
bench-prefixed tests `bench_codegen_paths`, `bench_codegen_paths_selftest`,
`bench_ember_vs_as`, and `bench_output_names` plus the `vst3_soak` soak test;
`bench_ember_vs_as` is only configured when the AngelScript SDK is present, so a
no-SDK build configures 72). `cd buildt &&
ctest -E bench -LE soak --timeout 60` → 68/68 pass; the full unfiltered
suite (including benchmarks + soak) → 73/73 pass.
The ten `plan_*.md` files in `docs/planning/` are historical design
records; shipped contracts in the main docs take precedence where those plans
describe earlier states.

## Self-hosting (the north star — MILESTONE REACHED 2026-07-11)

**Status: SELF-HOSTING MILESTONE REACHED.** The long-term goal is an ember
compiler written in ember — the language hosting itself. This is NOT a
non-goal (corrected from an earlier roadmap revision that listed it there);
it is the direction the language is growing toward, and the first concrete
milestone is now done: **a single ember script chains all four self-hosted
compiler stages (lexer + parser + sema + codegen, each written IN ember) and
EXECUTES the emitted x64 via the host `call_raw` native** — ember source
compiled by the ember-written compiler, then run. See
`self_hosted/full_pipeline.ember` (the demo) + `self_hosted/full_pipeline_test.ember`
(the 13-check test, exits 0):

    ./buildt/ember_cli.exe run self_hosted/full_pipeline.ember      --fn run_demo --ffi   # -> 7
    ./buildt/ember_cli.exe run self_hosted/full_pipeline_test.ember --fn main    --ffi   # -> 0

The canonical proof: `fn main() -> i64 { return 1 + 2 * 3; }` is lexed,
parsed, type-checked, codegen'd to x64 bytes, copied to a W^X executable
page (`make_executable`), and invoked (`call_raw`) — returning 7
(1 + (2*3)), the correct precedence-respecting result.

**The four self-hosted stages (each written in ember, each with its own
passing test):**
- **Stage 1 — lexer** (`self_hosted/lex.ember`, 910 lines): a full port of
  `src/lexer.cpp`. Lexes ember's complete v1 token set (every keyword,
  operator, literal, comment form) → a flat token store. Test:
  `self_hosted/lex_test.ember` (9 tests, exits 0).
- **Stage 2 — parser** (`self_hosted/parse.ember`, 2015 lines): a port of
  `src/parser.cpp`. Recursive-descent, builds an AST in a flat node pool
  (first-child + next-sibling linking). Test: `self_hosted/parse_test.ember`
  (exits 0).
- **Stage 3 — sema** (`self_hosted/sema.ember`, 1226 lines): a port of the
  core passes of `src/sema.cpp`. Type-checks fn/let/if/while/for/return,
  arithmetic + bitwise + comparison + logical ops, unary, calls, globals.
  Test: `self_hosted/sema_test.ember` (12 positive + 10 negative, exits 0).
- **Stage 4 — codegen** (`self_hosted/codegen.ember`, 1337 lines): a port of
  the core x64 emission of `src/codegen.cpp` + `src/x64_emitter.hpp`. Emits
  x64 bytes into an `array<u8>` (prologue/epilogue, locals, binary/unary ops,
  calls, control flow, short-circuit logic). Test:
  `self_hosted/codegen_test.ember` (21 byte-pattern checks, exits 0).
- **Execution bridge** (`extensions/call_raw/`): three PERM_FFI-gated host
  natives — `make_executable(array<u8>) -> fn_ptr` (copies bytes to a W^X RX
  page), `call_raw(fn_ptr, arg) -> i64` (invokes the entry),
  `free_executable_ptr(ptr)` (releases the page). This is the gap the
  `plan_SELF_HOSTING.md` Stage 4 entry identified; it is now closed.

**Current state — expanded self-hosted subset (3-ABI: Win64 x64, Linux SysV x64, macOS ARM64).**
The self-hosted compiler (`self_hosted/lex.ember`, `parse.ember`, `sema.ember`,
`codegen.ember`, `full_pipeline.ember`, `emberc.ember`) compiles and natively
executes: `i64`/`bool`/`void`/`f32`/`f64`/`string`; `global` & `const`
declarations (backed by a stable host RW buffer via `array_data_ptr` +
synthesized `__init_globals`); `let`/`let mut`/`const`; `if`/`else`, `while`,
`do-while`, C-style `for`, `for-each` over slices (`for (x in s)`),
`switch`/`case`/`default`, `match`, `defer` (LIFO cleanups across block exit,
`return`, `break`, `continue`, and `throw`), `try`/`catch`/`throw` (frame-chained
handler stack with PC-relative landing pads via `lea rip` / ARM64 `adr` + `br`),
`break`/`continue`, `return`; all arithmetic/bitwise/comparison/logical/unary/
compound-assign (`+=`..`>>=`) and `++`/`--` ops, ternary `?:`, `as` casts,
`sizeof`/`offsetof`; fixed arrays `T[N]`, slices `T[]` (`arr[..]` 16-byte
`{ptr, len}` fat pointers, bounds-checked indexing/writes, `len(s)`/`.len`,
slice params & non-local slice returns with local-escape rejection), array
literals; nested structs, general lvalues (`p.x = v`, `a.b.c`, `arr[i].x`,
`s[i]`), multi-field struct params & returns; enums; direct calls up to 8
arguments (with stack spill args), forward calls & recursion; allowlisted
external host native calls (`math` + `ext_array`) via pre-RX-seal relocation
(`cg_ext_fixups` + `cg_link_externals` + `native_symbol_addr`); unified
16-byte `{fn_id, env_ptr}` function handles (`&fn`, `&mod::fn`) plus
non-capturing, by-value capturing, and by-reference capturing lambdas
(`fn [x, &y](args) -> ret { body }`, including nested captures) via the
in-buffer PC-relative dispatch thunk; cooperative coroutines
(`coroutine_start`/`coroutine_next`/`coroutine_done`/`yield`) via
`__coro_trampoline` + `ext_call_raw` fiber/`ember_ctx_switch` helpers;
annotations (`@realtime` with full contract & acyclic call-graph
enforcement, `@export`/`@param`/`@preset`/etc.); namespaces & cross-module
`link "mod.ember" as alias;` linking with `priv` visibility enforcement and
`static_assert`; and a self-hosted ThinIR backend (`self_hosted/thin_ir.ember`)
with constant folding, algebraic simplification, copy propagation, DCE,
structural/frame-span validation, IR dumping, and 3-ABI native emission.

**The path to full self-hosting** (each step is a TODO below or in the tiers;
steps marked ✓ are done):
1. **`constexpr` function evaluation** (Tier 1) ✓ shipped 2026-07-11 —
   compile-time fn eval is the foundation a self-hosting compiler needs
   (macro-like transforms, constant folding of compiler data structures).
2. **String + I/O maturity** (io extension shipped; string extension shipped)
   — a compiler reads/writes files and manipulates strings heavily.
3. **Map extension** (shipped) — symbol tables, AST node pools.
4. **Lambdas with capture** ✓ by-value capture shipped in both native and
   self-hosted compiler (by-ref capture has since shipped; see Tier 3).
5. **The ember-written ember lexer/parser/sema** ✓ shipped 2026-07-11 —
   all three stages ported to ember (`self_hosted/lex.ember`,
   `parse.ember`, `sema.ember`), each validated against the C++ reference.
6. **The ember-written ember codegen** ✓ shipped 2026-07-11 — emits x86-64
   and ARM64 from ember (`self_hosted/codegen.ember`) + the `call_raw`/
   `make_executable` execution natives. **The self-hosting milestone is
   reached**: `full_pipeline.ember` compiles + runs ember end-to-end.
7. **Subset → full language** (ongoing) — slices `T[]`, `for-each`, `defer`,
   `try`/`catch`/`throw`, and non-capturing + by-value capturing lambdas are
   now shipped across all 3 ABIs; remaining surface is runtime guards, narrow
   ints, and the stage-2 bootstrap (see GA-TOOL-11).

This is a multi-month effort, not a single feature. Every language feature
shipped (constexpr, lambdas, GC, the standard addons) is a step toward it,
and the milestone reached this session is the first concrete proof that the
path is real: ember can compile + run ember.

## Session 2026-07-11 summary — self-hosting milestone + .em hardening

This session landed the self-hosting milestone (above) + a red-team `.em`
format hardening pass + several fixes. The full commit log (oldest → newest):

- **Plan: self-hosting** (`b07841a`) — `planning/plan_SELF_HOSTING.md`,
  the 4-stage port path (lex → parse → sema → codegen → bootstrap) with the
  `call_raw` native identified as the Stage 4 execution gap.
- **Red team: `.em` format security audit** (`6dfd8f8`) —
  `docs/audit/EM_FORMAT_RED_TEAM_2026-07-11.md`. Answered the two open
  questions: (1) almost every ember safety property is compile-side-only (a
  hand-crafted `.em` bypasses sema/the lowerer/codegen guard-emission; the
  loader trusts the bytes); (2) raw x86 (v1–v4) is an arbitrary-code-
  execution surface by construction. Documented two new confirmed
  vulnerabilities (Finding A + B, fixed in the next commit) + the full
  compile-side/load-side classification + the raw-x86/IR attack-surface
  analysis. Added `examples/em_redteam_audit_test.cpp` (ctest `em_redteam_audit`).
- **Security: `.em` Finding A + B fixed + raw x86 v1–v4 dropped** (`fd5304d`):
  - **Finding A** — the v5 IR validator's `frame_off` bounds check was
    skipped when `frame_size == 0`, so a hand-crafted IR could write outside
    the frame (overwrite the return address). Fixed: the check now applies
    regardless of `frame_size`.
  - **Finding B** — `PERM_FFI` / native permission bits were compile-side-
    only (sema enforced them); the loader's native binding resolution never
    read `NativeSig::permission`, so a hand-crafted `.em` could reference
    `PERM_FFI`-gated natives without the permission. Fixed: load-side
    permission enforcement added.
  - **Raw x86 v1–v4 dropped** — the historical raw-x86 format versions (an
    arbitrary-code-execution surface by construction, accepted in dev mode)
    are no longer accepted by the secure default. The v5 IR path (re-lowered
    + validated at load time) is the only code-carrying path accepted by the
    secure default.
  - **v5 mixed-mode raw-x86 secure-default bypass — CLOSED** (2026-07-12,
    MAINTENANCE_LOG candidate #1): the v5 per-function record lets a single
    module MIX IR functions (is_ir=1, re-emitted from validated IR) and
    raw-x86 fallback functions (is_ir=0, the v4 per-fn body). The original
    FIX 3 only rejected raw x86 at the MODULE level (v1-v4), so a v5 module
    containing a raw-x86 function was accepted by the secure default
    (`EmLoadPolicy == nullptr`, `allow_raw_x86 == false`) — the raw-x86
    function mapped executable with no validation, the exact surface FIX 3
    closed for v1-v4. Fixed: the loader now records an explicit per-function
    `is_ir` marker (read from the on-disk byte, not inferred from
    `ir_blob.empty()`) and, under the secure default, rejects a v5 module
    containing ANY `is_ir=0` function BEFORE any executable allocation and
    before signature/dev-mode policy, with a clear `allow_raw_x86=true`
    error. The secure default therefore accepts ONLY all-IR v5 modules
    (every function is_ir=1); mixed/raw v5 modules load only under the
    explicit `EmLoadPolicy{allow_raw_x86=true}` compatibility opt-in (the
    raw-x86 functions then load as raw x86 alongside the re-emitted IR
    functions). Pinned by `em_v5_mixed_test` (Parts 2/2b/3) + `em_v5_ir` /
    `em_redteam_audit` (all-IR v5 default-accept preserved).
  - **`.em` Finding C — deserialized Thin IR rbp-relative full-span validation
    CLOSED** (2026-07-13, commits `3a2a804` + `235b8a6`): the Finding A fix
    (`fd5304d`) range-checked `instr.meta.frame_off`'s **base offset** but not
    the actual read/write **span** `emit_x64` performs at `[rbp + off]`, and
    left the frame-plan offsets (`rbx_save_offset`, `struct_ret_ptr_offset`,
    `params[].off`) and `arg_frame_offs[]` / `data_temp_off` unvalidated
    (Finding C of `docs/audit/FINAL_EM_REDTEAM_2026-07-11.md` §4 — the same
    return-address-overwrite primitive via sibling offsets and short-negative
    bases; e.g. `frame_off = -1` writes 8 bytes to `[rbp-1, rbp+7)` even though
    `-1` is in `[-frame_size, 0)`). Fixed across two focused cycles:
    (1) `3a2a804` — frame-plan full-span validation (`frame_plan_span_ok`,
    low-end bound always applied so `frame_size == 0` rejects every non-zero
    offset, preserving Finding A cases A1/A2); (2) `235b8a6` — per-op
    full-span validation of every rbp-relative `frame_off` / `field_off` /
    `data_temp_off` access (`instr_frame_span_ok` + `dst_spill_span`, per-op
    1/2/4/8/16-byte widths derived from exact `thin_emit.cpp` behavior) +
    `arg_frame_offs[]` validation; computed-address ops (`StoreAddr`,
    `StoreFrame src2!=0`, `IndexAddr`, `MakeSlice`) EXCLUDED (displacement
    from a runtime pointer, not an rbp-relative frame access). **Shipped
    validation behavior:** `validate_thin_function` rejects any deserialized
    v5 IR blob whose frame-plan OR per-instruction rbp-relative offset has a
    read/write span crossing either frame boundary, BEFORE re-emit and BEFORE
    executable page allocation; computed-address displacements are
    distinguished and not wrongly rejected. **Test coverage:**
    `examples/thin_ir_ser_test.cpp` Part 4 (7 frame-plan cases) + Part 5
    `frame_span_arg_validation` (19 cases: 7 full-span malformed + 5
    legitimate negative controls + 3 computed-address distinction + 4
    `arg_frame_offs`); `examples/em_v5_ir_test.cpp` case (f) — loader-level
    proof a span-crossing `frame_off` ir_blob is rejected BEFORE any
    executable page is allocated. **Verification:** `cmake --build buildt -j 8`
    → 0; `ctest --timeout 120` → 70/70 PASS (no regressions);
    `optimization_validation --passes ...` → exit 177. **F-struct follow-up
    (shipped):** with ThinIR blob v4 (`ThinFunction::struct_layouts`) enabling
    v5 `is_ir = 1` struct serialization & load-time re-emit, the
    `StructLitInit` combined-offset (`frame_off + field_off`) full-span check
    is now directly test-exercised at the loader boundary in
    `examples/thin_ir_struct_abi_test.cpp` (P4e/P4f: crossing `[rbp+0]` and
    overlapping `rbx_save_offset` rejected before any executable page is
    allocated). The protected `ThinOp` enum / `em_file.hpp` format comments /
    `thirdparty/` were NOT modified. Commit: see git log (`3a2a804`,
    `235b8a6`).
- **Self-hosting Stage 1 — lexer** (`ac7425f`) — `self_hosted/lex.ember`
  (910 lines) + `lex_test.ember`.
- **Self-hosting Stage 2 — parser** (`0022102` + `bfa1ffe`) —
  `self_hosted/parse.ember` (2015 lines) + `parse_test.ember`. Includes the
  lambda-as-arg off-by-1 + nested-lambda-capture fixes (`1343786`) that the
  parser port surfaced.
- **Self-hosting Stage 3 — sema** (`d38a815`) — `self_hosted/sema.ember`
  (1226 lines) + `sema_test.ember` (12 positive + 10 negative type-check
  cases).
- **Self-hosting Stage 4 — codegen** (`e1f81c2` + `b6c81eb`) —
  `self_hosted/codegen.ember` (1337 lines) + `codegen_test.ember` (21
  byte-pattern checks) + the `call_raw(fn_ptr, arg) -> i64` native
  (`extensions/call_raw/`, `examples/call_raw_test.cpp` → ctest `call_raw`).
- **Self-hosting milestone: end-to-end full pipeline** (`ef0f3ea`) —
  `self_hosted/full_pipeline.ember` (the demo: ember compiles + runs ember,
  `--fn run_demo --ffi` → 7) + `self_hosted/full_pipeline_test.ember` (13
  checks, `--fn main --ffi` → 0). Added `make_executable` +
  `free_executable_ptr` to the `call_raw` extension (the array<u8>→RX-page
  bridge `call_raw` needs) + fixed a codegen epilogue-label bug (the implicit
  `mov rax, 0` was emitted after the epilogue label bind, clobbering every
  `return <expr>` to 0; the byte-pattern `codegen_test` never executed the
  code so the bug was hidden — the end-to-end pipeline caught it).

**Test count:** that session took ctest from 49 → 54 targets (52 excluding
the two bench targets); `cd buildt && ctest -E bench --timeout 30` → 52/52
passed at the session's end. (The tree has since grown to 70 targets / 67
excluding bench+soak — see the current count above.) The five self-hosted
stage + pipeline tests run via
`./buildt/ember_cli.exe run self_hosted/<stage>_test.ember --fn main` (the
pipeline test needs `--ffi` for the `call_raw`/`make_executable` natives).

## Tier 0 - standard addon set (ships with v1.0, host C++ side)

These are not language features - they're `NativeFn` addons using the
stable v1 binding API, delivered as part of a v1.0 release so mods are
actually writable (`planning/GAP_ANALYSIS.md` Section 3):

- **`array`** ✓ limited v1 API — opaque i64 buffer handle with new/length/
  resize, typed u8/f32/i64 get/set, push_u8/f32/i64, pop_u8/f32/i64, clear,
  remove. ✓ full v1 API shipped (push/pop/clear/remove added 2026-07-11).
- **`map<K,V>`** ✓ shipped 2026-07-11 — opaque i64 handle backed by a host-
  side `unordered_map<i64,i64>`. API: map_new, map_set, map_get, map_contains,
  map_length, map_remove, map_clear. K and V are i64 (v1 convention; typed
  keys/values are a v2 concern).
- **`string`** ✓ shipped — opaque nominal handle with construction,
  from-slice/scalar conversion, length/character access, identity, concat,
  equality, find, substr, plus general formatting & manipulation natives
  (`string_replace`, `string_trim`, `string_starts_with`, `string_ends_with`,
  `string_to_upper`, `string_to_lower`, `string_repeat`, `string_pad_left`,
  `string_pad_right`, `string_format_i64`, `string_format_f64`; pinned by
  `ext_addons` + `valid_string_addons_{manip,format}`). F-strings lower
  through `__fstring_to_string` to `string_from_*`/identity.
- **`math`** ✓ shipped — full f32 (`sqrt`/`sin`/`cos`/`tan`/`floor`/`ceil`/
  `round`/`abs`/`pow`/`atan2`/`exp`/`log`/`fmod`/`min_f32`/`max_f32`/
  `clamp_f32`/`lerp_f32`), f64 (`sqrt_f64`/`sin_f64`/`cos_f64`/`tan_f64`/
  `asin_f64`/`acos_f64`/`atan_f64`/`atan2_f64`/`exp_f64`/`log_f64`/`log2_f64`/
  `log10_f64`/`fmod_f64`/`floor_f64`/`ceil_f64`/`round_f64`/`trunc_f64`/
  `abs_f64`/`pow_f64`/`hypot_f64`/`min_f64`/`max_f64`/`clamp_f64`/`lerp_f64`),
  and i64 (`abs_i64`/`min_i64`/`max_i64`/`clamp_i64`/`sign_i64`), all in the
  `@realtime`-safe allowlist (pinned by `ext_addons` + `valid_math_addons`).
- **`vec2/vec3/vec4`, `quat`, `mat4`** ✓ opaque nominal handles with
  constructors/accessors and registered overloads. `sync` ✓ provides atomics,
  swap buffers, and SPSC/MPSC/MPMC queues; `lifecycle` ✓ provides dynamic
  routine registration; `io` ✓ shipped 2026-07-11 (the CLI Family B trigger,
  below) — console I/O (`print`, `println`, `print_i64`, `print_f64`,
  `read_line`), file I/O (`file_read_bytes`, `file_write_bytes`,
  `file_exists`), and path ops (`path_exists`, `path_basename`,
  `path_dirname`). ALL `io` natives are `PERM_FFI`-gated — a module compiled
  without the FFI permission bit has every I/O call site rejected at sema
  time (the CLI grants the bit via `--ffi` / `--allow-io`; without it the
  natives are registered but not callable). See the Family B entry below for
  the full shipped contract.

**Trigger to build:** v1.0 milestone. No JIT/type-system changes
needed - pure host C++ against the v1 `NativeFn`/`TypeBuilder` API.

## Tier 1 - small language extensions (post-v1.0, low cost)

- **`enum`** ✓ shipped v1.0 (Tier 1) - script-side `enum E { A, B, C }`
  declaring named constants, `E::A` qualified access. Top-level decl in
  `src/parser.cpp` (`parse_enum`); sema resolves each variant's value and
  rewrites the `EnumAccessExpr` to an `IntLit` **in place** (`src/sema.cpp`
  `lower_enum_access_expr`), so codegen sees an ordinary integer literal
  (no codegen change). Variants are `i32` values (auto-increment from 0,
  optional explicit `= constexpr_int_expr` or `= constexpr_fn_call`, sign-
  extended into the `IntLit`'s i64 storage field); usable anywhere an `i64` is,
  exactly like an untyped integer literal. An **untyped** enum name is not a
  type (`let x: Color = ...` for an untyped `Color` is a clean sema error);
  the **typed** enum form (`enum E : T`, see the Typed enums entry below)
  makes the enum name a real type. Duplicate
  variant names / duplicate explicit values within one enum are errors.
  Pinned by `tests/lang/{valid_enums,sema_valid_enums,
  sema_invalid_enum_unknown_enum,sema_invalid_enum_unknown_variant}.ember`.
  **No `EnumBuilder`** — the host-binding-side `EnumBuilder` sketched in
  `spec/BINDING_API.md` Section 5 stays dropped: script enums need no host-side
  builder (the variants live entirely in the script). Typed enums (`enum E : T`)
  and enum-from-constexpr-expr **shipped 2026-07-11** (see the dedicated Tier 1
  entry below).
- **`for-each`** ✓ shipped 2026-07-11 (Tier 1) — `for (x in slice)` over a
  slice T[], **and** `for (x in array_handle)` over an array<T> handle (the
  iterable() hook, array case, shipped 2026-07-11). For a slice, the
  tree-walker evaluates the slice → {ptr, len} and emits a while loop with
  element indexing at [ptr + index*elem_size]. For an array<T> handle (an
  opaque i64 from `array_new`), sema infers the element type (u8/f32/i64)
  from the `array_new` elem_size and tags the handle; codegen lowers the
  for-each to `len = array_length(h); while i < len { x = array_get_*(h, i);
  ... }`, dispatching to the typed get native for the inferred element type.
  A bare i64 that isn't provably an array handle is rejected (so `for (x in
  42)` stays an error). The IR backend marks functions using for-each as
  non_serializable (originally fell back to the tree-walker; now lowered to ThinIR). The general `iterable()`
  hook surface is documented below (only the array case is implemented now;
  map and host collections are the follow-on).
- **`match` (pattern)** ✓ shipped 2026-07-11 (Tier 1, v1 form) —
  `match (expr) { pattern => body, _ => default }`. Patterns: integer/bool
  literals + `_` wildcard. Each arm is a separate branch (no fallthrough, no
  break). Body can be a block or single statement. The IR backend marks
  functions using match as non_serializable (originally fell back to the tree-walker; now lowered to ThinIR) —
  `src/thin_lower.cpp` treats `MatchStmt` the same as `ForEachStmt` for Stage A.
  Struct destructure + guards shipped (see the entry below).
- **`static_assert(cond, msg)`** ✓ shipped 2026-07-11 (Tier 1) —
  `static_assert(cond, "msg");` is a compile-time assertion. The condition is
  folded at sema (it may be a literal integer/bool expression or a `constexpr
  fn` call — the constexpr-call pre-pass folds those first). A **false** result
  is a **compile error** carrying `msg`; a **true** result is **elided** (no
  runtime code is emitted for the assertion). A non-constant condition is a
  compile error ("static_assert condition must be a compile-time constant").
  Usable both at top level (a `static_assert_decl` on `Program`) and inside a
  function body (`StaticAssertStmt`); both positions apply the identical
  compile-time verdict via the shared `check_static_assert`. Parser:
  `parse_static_assert`; sema: `check_static_assert` (`src/sema.cpp`). Pinned
  by `examples/static_assert_test.cpp` (ctest `static_assert`) +
  `tests/lang/{valid_static_assert,valid_static_assert_constexpr,
  sema_invalid_static_assert_false,sema_invalid_static_assert_nonconst}.ember`.
  (Was blocked on constexpr; the two shipped together.)
- **`constexpr` function evaluation** ✓ shipped 2026-07-11 (Tier 1) — a fn
  declared `constexpr fn name(...) -> i64 { ... }` **can** be const-evaluated
  at sema time when called with all-constant args. A tree-walking interpreter
  (`eval_constexpr_fn` in `src/sema.cpp`) evaluates the call and the
  constexpr-call pre-pass (`lower_constexpr_calls_expr` / `try_fold_constexpr_call`)
  rewrites the call site to an `IntLit` carrying the folded result **before**
  `check_expr` runs — so codegen, the const-folder, the switch case-value
  check, the static_assert check, and the globals/enum initializer evaluators
  all see an ordinary integer literal. **Bounds:** max 100000 loop iterations
  per loop, max 256 recursion depth (nested constexpr calls); **i64 integer
  fns only** in this increment (float/bool/struct fns skip constexpr eval and
  fall back to a normal runtime call). A constexpr fn called with a
  non-constant (runtime) arg also falls back to a normal runtime call — a
  `constexpr` fn is one that **can** be const-evaluated, not one that **must**
  be. The `constexpr` modifier is only valid on a function declaration
  (`constexpr fn`); `priv` and `constexpr` may appear in either order before
  `fn`. Foundational — unblocks static_assert, typed enums, enum-from-constexpr.
  Pinned by `examples/constexpr_test.cpp` (ctest `constexpr`) +
  `tests/lang/{valid_constexpr,valid_constexpr_in_expr,valid_constexpr_recursive,
  valid_constexpr_runtime_fallback,invalid_constexpr_not_fn}.ember`.
- **Typed enums (`enum E : T`) + enum-from-constexpr-expr** ✓ shipped
  2026-07-11 (Tier 1) — a typed enum `enum E : T { ... }` (e.g. `enum Color :
  i32`) makes the enum name a **real type** backed by the integer `T`
  (`let c: Color = Color::Red;` works). The backing type is recorded in
  `typed_enum_backing` / `typed_enum_types` (sema Pass 1.4, `register_typed_enums`);
  `EnumAccessExpr` lowers to an `IntLit` carrying the variant's value typed as
  the enum type (not a plain i32). **Conversion rule:** enum→int implicit
  widening is allowed (a typed-enum value widens to its backing int, and on to
  i64, via a synthesized `CastExpr` — so `return c` from an i64 fn works);
  **int→enum is rejected** (a raw integer literal `let c: Color = 5` is a sema
  error — a typed-enum value must come from a `Color::Variant` or another
  `Color` binding). **Enum-from-constexpr-expr:** a variant's explicit value
  may be a `constexpr fn` call (`X = base()` where `base` is a `constexpr fn`);
  `resolve_enums` folds the call to an `IntLit` via the constexpr-call pre-pass
  before the const-check, so `X = base()` resolves. Untyped enums (`enum E {
  ... }`, i32 variants) are unchanged (backward compat). Pinned by
  `examples/typed_enum_test.cpp` (ctest `typed_enum`) + `tests/lang/{valid_typed_enum,
  valid_typed_enum_match,valid_enum_from_constexpr,sema_invalid_int_to_enum}.ember`.
- **`iterable()` hook** — **✓ SHIPPED (array 2026-07-11; map + host collections follow-on).** `for (k in map_handle)` yields i64 keys in ascending sorted order (`map_length` + new `map_key_at`); host collections register a `HostIterable` descriptor (`register_host_iterable`: ctor/len/get natives + elem prim) and lower through the same path (`IterableKind` Slice/Array/Map/Host on `ForEachStmt`). Pinned by ctest `for_each_map` + `tests/lang/valid_for_each_map*.ember`. Original array-era notes:
  General collection iteration for `for (x in collection)` beyond slices. The
  shipped for-each now covers two iterable kinds: slices T[] (ptr+len
  indexing) and array<T> handles (array_length + array_get_*). The hook
  surface is documented in `src/ast.hpp` (`ForEachStmt::array_elem_ty`),
  `src/sema.cpp` (the ForEachStmt check + the `infer_*_array_elem_ty`
  helpers), and `src/codegen.cpp` (the ForEachStmt array branch). Future
  iterables (map, host collections) register through the same surface: sema
  recognizes the iterable type and determines its element type, then codegen
  lowers the loop to that type's length + element-access primitives. Only the
  array case is implemented now; the rest is deferred. Dep: per-type length/
  element-access primitives (a map would need map_size + map_iter, etc.).
- **Struct destructure + guards in match** - **✓ SHIPPED** (Tier 1). A
  match arm pattern can destructure a struct (`Point{x, y} =>` or
  `Point{x: 0, y: 0} =>`) and carry an optional guard (`Point{x, y} if x > 0
  =>`). The parser builds a `StructPattern` (`parse_match` / `parse_pattern`,
  `src/parser.cpp`); sema type-checks the pattern against the subject struct
  and binds captured fields as locals (`src/sema.cpp`); codegen emits the
  per-arm struct-destructure match (`src/codegen.cpp`). The subject must be a
  struct (a non-struct subject with a struct pattern is a sema error).
  Pinned by `tests/lang/valid_struct_destructure.ember` +
  `tests/lang/valid_match_guards.ember`.

## Tier 2 - function references + dynamic registration

- **Function references** ✓ shipped v1.0 — first-class `&fn` takes a
  handle, `handle(args)` calls indirectly, `fn` is the handle type
  keyword. Parser: prefix `&` in `parse_unary` builds a `FnHandleExpr`;
  a relaxed call target (`<expr>(args)` where `<expr>` is none of the
  named forms) builds an indirect `CallExpr`; `parse_type` treats bare
  `fn` as i64-with-`is_fn_handle`. Sema: `FnHandleExpr` bakes the slot
  as an i64 literal (and records the source fn's signature on the type
  for arg checking); the indirect `CallExpr` path type-checks args
  against the recorded signature when present; a local fn-typed var
  called like a named fn is promoted to the indirect path; **i64 ↔ fn
  assignment is forbidden either direction** (closes V3 forging at the
  type level). Codegen: `emit_call_target_guard` validates the runtime
  i64 against a host-built bitset allowlist (range + `bt` bit test)
  before indexing the dispatch table, dispatches via
  `lea_reg_mem_sib(r11,r11,rax,3)`; a bad handle traps `BadCallTarget`
  (longjmp), never a raw `call rax` of a script value. `build_fn_allowlist`
  is the host helper that derives the bitset from `script_slots`.
  Pinned by `examples/function_refs_test.cpp` (ctest target
  `function_refs`): handle creation, multi-arg dispatch, recursion via
  handle (`fib` via `&fib`), and the call-target-provenance guard (out-of-range and
  in-range-unregistered handles both trap). **No GC needed** — handles
  are slot indices into the existing dispatch table, not heap objects,
  exactly as the original Tier 2 entry predicted. Spec/plan: `planning/plan_FUNCTION_REFS.md`.

  **Two documented open items** (from `planning/plan_FUNCTION_REFS.md` §9.3/§9.5):
  - **The bare-`fn` signature hole — RE-CLASSIFIED as a SANDBOX VIOLATION
    and restricted (security audit 2026-11, F1/F3/F4/F5).** The earlier
    disposition ("a type-soundness hole, not a sandbox violation — the
    called code obeys all budgets/bounds") was **wrong**. A slice
    parameter's bounds come from the `{ptr,len}` words the *caller* passes,
    so a call whose argument words are not checked against the target's
    real signature is a full read/write primitive: two `i64`s passed to a
    `fn(s: i64[])` target forge an arbitrary `{ptr,len}`, a slice passed to
    an `(i64, i64)` target leaks its raw stack address, and on x86 a
    struct-returning target writes through the caller's first argument
    (its hidden result pointer). The runtime guard only proves the slot is
    registered, never that its signature matches. Reproduced end-to-end
    (leak + write at a chosen address, host SIGSEGV at 0x4141414141). The
    same primitive was reachable by forging handles with integer
    arithmetic (`&f + 1`, `let h: fn(..) = 0`) and by bridging 16-byte
    lambdas and 8-byte handles.
    **Current rule (contract K1, sema):** a fn-handle type is never an
    integer (no literal adaptation, arithmetic, bitwise, unary, compound
    assignment or constexpr fold produces/accepts one); a lambda
    (`{slot, env}`) and a fn handle are never interchangeable (no implicit
    bridge in `types_compatible`; legitimate lambda flows are upgraded to
    lambda-typed params by a fixpoint pre-pass and every call site is
    re-checked); `Type::same` treats bare `fn` and `fn(A)->R` as DISTINCT,
    and the only coercion is a recorded handle flowing INTO a bare `fn`
    slot when its signature is **scalar-safe** (≤ 4 params, each a plain
    integer/bool/float, return plain scalar or void). A call through a
    bare `fn` passes at most 4 plain scalar args, so an arity or int/float
    disagreement can only yield garbage scalars, never a forged pointer.
    A bare handle never converts back to a recorded type. Calls to and
    handles of signature-less (v1 `.em`) exports are rejected. Defence in
    depth (other groups, contract K1): emitters fix typed handle/lambda
    marshalling; the WASM interpreter's `CallIndirect` checks the callee's
    parameter word layout. `fn(Args)->Ret` remains the recommended,
    fully-checked form. Pinned by `tests/lang/valid_fn_types.ember`
    (`bare_compat` with a scalar-safe target) and the
    `tests/lang/sema_invalid_fix_sema_*` regressions.
    **Repair round (2026-12):** the scalar-safe argument rests on every
    handle's recorded signature describing its real target, so the
    remaining ways to pair one fn's slot with another fn's signature are
    closed too: (a) every sema FuncDecl lookup (`&f`, borrow/retain facts,
    the lambda param upgrade, constexpr folding) is keyed by the QUALIFIED
    name a call resolves to (a bare-name match picked an earlier
    `namespace N { fn f }`); (b) names beginning with `__` are reserved
    (a user `N::__lambda_0` or a param named `__env` impersonated the
    compiler's lambda body / hidden env param); (c) fn handles and lambdas
    never cross a module boundary - an intra-module handle is a slot in
    its OWN module's dispatch table, so a cross-module call or `&mod::fn`
    whose export signature holds a fn handle / lambda anywhere (param,
    return, inside an aggregate) is rejected until handles carry a
    module-qualified form across the boundary. Known limit: a `bool` argument through a bare `fn`
    reaches the callee un-normalized (any non-zero word); no memory-safety
    impact (bool is never used as an address or bound), normalization at
    callee entry is a lowering follow-up.
  - **Capturing lambdas that escape their frame (repair round 2026-12).**
    Without GC lambda environments a lambda's env is a temp in the frame
    that created it; storing a capturing lambda in a global, returning it,
    or handing it to a retaining/opaque callee leaves a dangling env whose
    captured words (captured fn handles included) read back stack data
    after that frame returns. Sema cannot see `CodeGenCtx::use_gc_env`, so
    it marks the fn (`FuncDecl::lambda_env_escapes`, still with the
    warning) and lowering/codegen refuse to compile a marked fn unless GC
    lambda environments are on. A capture-free lambda literal is exempt.
  - **Sema rules added in the second fix round (2026-12).** Each one
    replaces a silent miscompile, a host crash or a backend-only
    compile failure with one sema diagnostic on every backend:
    a stack-backed slice passed to a LAMBDA call is rejected like one passed
    to a fn-handle call (the lambda body is not resolved at the call site,
    so it may retain the slice), and a slice parameter forwarded into such a
    call counts as retained / borrowed when any function the call may reach
    (a lambda: assume yes) retains / returns it; a store whose target is a field / element
    of a struct or fixed-array RVALUE (`(c ? a : b)[1] = v`, `(p = q).b = v`)
    is rejected (an element of a slice stays assignable whatever produced
    the slice); `==` / `<` on by-value structs and fixed arrays is rejected;
    a by-value fixed-array argument or return is rejected (fixed-array
    parameters may still be declared); `coroutine_start` accepts only `&f`
    of a `fn() -> i64` or `fn(i64) -> i64` (its native parameter stays a bare
    `fn`); an `@entry` / `@on_tick` / `@event` function must have the host
    thunk shape `fn() -> void|int|bool` (the hosts' `host_signature_ok`); a
    top-level slice global's initializer must be an array literal (or `""`),
    since nothing else is baked at load; a global struct literal may OMIT a
    slice field (it starts empty) but never a handle/lambda field; a direct
    call or `&f` takes its dispatch slot from the FuncDecl it is
    type-checked against, and a name the host slot map knows but the module
    does not declare is an error. The parser, sema and `thin_lower` all walk
    `else if` chains iteratively (`thin_lower` since the round-2 repair), so
    chain length no longer consumes recursion depth on the ThinIR path: the
    WASM build, whose frontend recursion cap is 256, now compiles and runs
    the 600-arm `valid_else_if_chain_long` (RESULT 7; it used to be a clean
    "recursion depth exceeded" compile error).
  - **Slice borrow/retain analysis has no round cap (round 3, 2026-12).**
    The sema pre-pass that decides whether a slice argument is retained
    (stored to a global) or borrowed (returned) is a worklist run to its
    least fixed point. The old round-robin loop stopped silently after 1024
    rounds, so a reverse-declared forwarding chain longer than 1024 hops was
    never fully analysed and a stack-backed slice passed to its head was
    accepted (a dangling slice at run time). Such chains are now analysed,
    which can reject programs that were wrongly accepted before
    (`tests/lang/sema_invalid_fix3_frontend_{borrow,retain}_chain_1100.ember`).
    A work budget backstops the worklist and fails closed with the compile
    error `slice borrow/retain analysis exceeded its work budget ...`
    rather than accepting an unproven program. The budget is metered in
    real steps, max(2^23, 64 per AST node), so a valid program that needs
    more is now rejected where it compiled before (slowly): in practice a
    fn rotating ~225+ slice params through a call cycle, large recursive
    groups passing ~20-24+ slice params per fn, or acyclic call graphs with
    ~48+ (`SemaLimits::borrow_retain_steps` raises it for a trusted host). The `@entry` / `@on_tick` /
    `@event` host-thunk shape rule listed above (TS6) is also a breaking
    change: such a function that takes parameters, or returns anything but
    `void`, `bool` or an integer, no longer compiles (`LIFECYCLE.md` §2.1).
  - **Cross-module function handles — ✓ SHIPPED.** `&mod::fn` produces a
    CROSS-MODULE handle (`is_cross_module_handle=true` + `module_alias` +
    `fn_name`, `src/ast.hpp`). Sema resolves it against the linked module's
    export table and records `(cross_module_id, cross_module_slot)`; the
    runtime call-target-provenance guard validates the handle against a
    per-module allowlist before dispatch through the module registry
    (`CallCrossModule`). `Type::same` treats a cross-module handle and an
    intra-module handle with matching recorded sigs as compatible (a
    hatch so a cross-module handle can still be passed to a `fn`-typed
    param). Pinned by `examples/cross_module_handles_test.cpp` (ctest
    `cross_module_handles`) + `tests/lang/sema_invalid_cross_module_handle_unlinked.ember`.

- **`register_routine`-style dynamic registration** ✓ shipped v1.0 (follow-on
  commits) — the host-native half of the surveyed native-JIT language's
  `register_routine(cast(my_draw), data)` model (`planning/GAP_ANALYSIS.md` Section 6).
  v1 uses static annotation discovery (`LIFECYCLE.md`); the first-class `&fn`
  handle shipped above is the script-side prerequisite a host native needs to
  accept a handle argument. The dynamic-registration extension
  `extensions/lifecycle/` ships the `register_routine(fn h, i64 data) -> id` /
  `unregister_routine(id)` natives + the `host_routines()` accessor (the host
  iterates `(slot, data)` pairs and calls each via the dispatch table — the
  SAME call mechanism as the static `@on_tick` path, discovered by the script
  at runtime). The `fn` param is typed so sema rejects a forged plain i64;
  the slot's provenance was validated at the `&fn` site. Pinned by
  `examples/ext_lifecycle_test.cpp` (ctest target `ext_lifecycle`); demo
  `examples/scripts/dynamic_registration.ember`; see `LIFECYCLE.md` §2 and
  `planning/v1.0_INTEGRATION_NOTES.md` §5. (This was the reference host native the
  original Tier 2 entry described as "trigger-gated on a real mod needing
  runtime-decided callbacks" — the v0.6 integration + the Tier 2 fn-refs
  batch together fired that trigger, so it shipped in-tree as an extension.)

## Tier 3 - heap + GC (was Tier 4; OOP Tier 3 moved to non-goals)

OOP/polymorphism (classes, interfaces, mixins, templates) was moved to the
hard non-goals (ember is C-style procedural, not OOP). GC stays — it unlocks
lambdas-with-capture and coroutines, not classes.

- **Tracing GC, JIT Frame Root Scanning & Script-Visible `new`/`delete`** - **✓ SHIPPED**.
  - **GC Core & Runtime (`src/gc.{hpp,cpp}`, `src/gc_roots.hpp`, `extensions/gc/ext_gc.{hpp,cpp}`):**
    Tracing mark-sweep `GcHeap` with precise `RefMap` traversal (fast 64-bit bitmask path for aligned offsets `< 512B` plus staged `RefMap` builder for arbitrary/packed/unaligned offsets), cycle collection, explicit write barrier (`__ember_gc_write_barrier`), shadow-stack frame linking (`GcFrameRecord` in `context_t::gc_frame_head`), typed global root registration (`GcGlobalRoots`), and extension root scanning (array/map/coroutine/thread joiners). Pinned by `examples/gc_test.cpp` (`gc_core`), `examples/gc_integration_test.cpp` (`gc_integration`), and `examples/gc_full_test.cpp` (`gc_full`).
  - **JIT Frame Root Scanning & Safepoint Collection:** Every JIT backend (Win64 x64 tree-walker `src/codegen.cpp`, Win64/Linux SysV x64 ThinIR `src/thin_emit.cpp`, macOS/Linux ARM64 ThinIR `src/thin_emit_arm64.cpp`) and ThinIR interpreter (`src/thin_interp.cpp`) links precise per-function `GcFrameMap` records into `context_t::gc_frame_head`, zero-initializes GC slots on frame entry, zeroes dead expression temps after each statement and block-scoped GC locals on scope exit (`CleanupScope`), excludes GC-ref locals/vregs from register-only promotion, and triggers budget-metered `gc_collect()` safely across recursive calls and mid-function allocations.
  - **Script-Visible Heap Allocation (`new` / `delete` / `*T` / `null`):**
    Typed GC heap references `*T` (`Type::is_gc_ref`), `null` literal, `new T { ... }` / `new T(...)` heap allocation (automatically enabling `use_gc_env` when used), `*p` dereference (rvalue and lvalue), `p.field` auto-deref (read and write with GC write barriers on pointer fields), `*T`/`null` equality comparisons, `@realtime` rejection for `new`/`delete`, and explicit `delete p;` with zeroed lvalue, safe double-delete / aliased-delete no-op, and tombstoned zombie header check (`[ptr - 8] != 0`) so null dereferences and aliased use-after-free cleanly trap with `TrapReason::NullDeref` with zero C++ UAF under ASan+UBSan.
  - Pinned by `examples/gc_codegen_integration_test.cpp` (ctest `gc_codegen_integration`, JIT + ThinInterp parity) and `tests/lang/{valid_gc_new_delete,valid_gc_cycles,runtime_trap_gc_null_deref,runtime_trap_gc_uaf_delete}.ember`.
- **Lambdas with By-Value & By-Reference Capture (`fn[&x]` / `lambda fn(...)`)** - **✓ SHIPPED** (#20 + Tier 3 GC cells).
  - A lambda (`fn(args){body}` with optional `[x, &y]` capture list) is a 16-byte pair `{fn_slot, env_ptr}`. Without GC env, by-value capture uses a frame temp slot and escaping by-ref captures are strictly rejected by sema.
  - With GC env active (`--gc-env` or automatically when script uses GC heap / by-ref escaping closures), by-ref captured locals and parameters (`LetStmt::is_byref_cell`, `Param::is_byref_cell`) are boxed into 8-byte GC-allocated shared mutable cells whose pointer is traced by the lambda environment's precise `RefMap` (and whose inner `*T` value is traced when capturing GC refs by ref). Multiple closures (e.g. `inc`/`get` stored in a `*Counter` struct) share the same mutable cell, mutate outer locals live, survive `gc_collect()` across escaping returns (`lambda fn(Args) -> Ret` type syntax), and are fully reclaimed once unreachable.
  - Pinned by `tests/lang/valid_lambda*.ember`, `tests/lang/valid_gc_byref_closure_factory.ember`, and `examples/gc_codegen_integration_test.cpp` Part E.

## Tier 4 - concurrency + exceptions (was Tier 5)

- **Coroutines / `yield`** - **✓ SHIPPED** (Tier 4). `yield expr;`
  suspends a coroutine and emits `expr` as the next value; `coroutine_start`/
  `coroutine_next`/`coroutine_done` (the `coroutine` extension,
  `extensions/coroutine/`, `ember_ext_coroutine`) drive it over **Windows fibers**
  (NOT the GC/heap the original entry predicted — a fiber copies the frame
  off the native stack on `yield` and restores it on `next()`, so no GC is
  needed). Sema marks a fn containing `yield` as `is_coroutine`; the
  tree-walker lowers `yield` to the `__ember_coro_yield` native with shadow-
  space setup. The IR backend falls back to the tree-walker for coroutines on Win64 (the ThinIR-only Linux SysV and ARM64 targets use native context switches)
  (non_serializable). Pinned by `tests/lang/valid_coroutine_*` (basic, arg,
  control_flow, done, interleaved). The original "blocked on GC/heap" dep was
  resolved by the fiber approach — GC is not required.
- **Exceptions `try`/`catch`/`throw`** - **✓ SHIPPED** (Tier 4).
  `try { ... } catch (name) { ... }` establishes a catch handler; `throw expr;`
  raises an exception (an `i64` value for v1) that unwinds to the nearest
  enclosing catch. The `catch_name` is bound as an `i64` local holding the
  thrown value (sema); codegen reads it from `context_t::thrown_value` after
  the longjmp-to-catch resumes. The catch stack is `context_t::catch_bufs`
  (per-frame catch-handler registration, extending the checkpoint machinery
  `SAFETY_AND_SANDBOX.md` §2 exactly as the original entry's dep named). A
  throw with no enclosing `try` falls through to the host checkpoint as a
  `TrapReason::UnhandledThrow` (a recoverable runtime trap, not a sema
  error — the script may legitimately throw from a fn with no try, expecting
  a host catch). Pinned by `examples/try_catch_test.cpp` (ctest `try_catch`)
  + `tests/lang/valid_try_catch`/`valid_nested_try_catch`/`valid_throw_*`/
  `valid_catch_return`/`valid_try_return`/`sema_invalid_throw_*`.
- **In-context threads (`thread` addon, `aint*` atomics)** - **✓ PARTIALLY
  SHIPPED** (Tier 4). The `thread` extension (`extensions/thread/`,
  `ember_ext_thread`) ships `thread_spawn(fn h, i64 data)` / `thread_join` /
  `thread_trap_reason` — a script can spawn a worker that runs a fn handle on
  its **own `context_t`**, serialized against the caller via a per-context
  `call_mutex` (the multi-context model, not concurrent calls on one
  context). Pinned by `examples/in_context_threads_test.cpp` (ctest
  `in_context_threads`). The `aint*` atomics live in the `sync` extension
  (`extensions/sync/`, shipped v1.0 — see the shipped bullet below). The
  residual TODO is **true concurrent execution inside one `context_t`**
  (two ember-calling threads on one context still races — the `call_mutex`
  serializes, it does not parallelize); that needs GC thread-safety, a
  per-context arena, and a relaxed memory model. Multi-context parallelism
  (shipped) + the `thread` addon cover most real cases; true in-context
  parallelism is the remaining compute-heavy-mod case.

  **Shipped v1.0 (the two pieces short of in-context threading):**
  - **Context thread-safety (Option D + B1).** A `context_t` is per-thread
    (private checkpoint/budget/depth); the dispatch table, JIT'd code, and
    module registry are shared and read-only after compile. With
    `CodeGenCtx::use_context_reg = true`, the budget/depth/trap emits read
    `context_t` fields through `r14` (the per-call context register,
    callee-saved so preserved across script-to-script calls) instead of
    baked imm64 pointers — **one compiled body serves N per-thread
    contexts**, no per-context recompile. The host sets `r14 = ctx` at entry
    via `ember_call_void` / `ember_call_i64` (`src/engine.{hpp,cpp}`).
    Pinned by `examples/thread_safety_test.cpp` (ctest target `thread_safety`):
    the keystone two-thread proof (per-thread context, no cross-thread
    longjmp corruption — the generalized `--tick` bug). The legacy
    `g_globals_for_codegen` process-wide pointer is superseded by
    `ctx.globals_index` / `ctx.globals_types` (parallel-compile-safe; the
    legacy pointer stays as a null-by-default backward-compat fallback so
    existing hosts keep working). The CLI `--tick` path is the first host to
    consume B1 (commit `c6457cd`): the CLI compiles with `use_context_reg =
    true`, calls `@entry` via `ember_call_void(entry, &ectx)`, and runs the tick
    thread on its own `context_t` (`tick_ctx`) via `ember_call_void(f,
    &tick_ctx)`, fully isolated from the main thread — the `--tick` thread-
    safety bug, fixed. Spec/plan: `planning/plan_CONTEXT_THREADSAFETY.md`,
    `planning/v1.0_INTEGRATION_NOTES.md` §1.
  - **Sync queue primitives (`extensions/sync/`).** Atomics
    (`aint8/16/32/64`: load/store/fetch_add/cas/swap with width masking),
    a swap buffer (double-buffer + atomic flip), and SPSC/MPSC/MPMC queues
    — all behind opaque i64 handles, with internally-synchronized host
    storage (`std::atomic` / lock-free ring / host-internal `std::mutex` for
    MPMC held only across a short ring-index critical section, never across
    an ember call). The script side stays single-threaded per context (the
    **U2 contract** in `ext_sync.hpp`'s S0 scope statement: the host threads
    that produce/consume touch only the queue HOST storage via the `_host`
    accessors, never the context). All queue natives are **non-blocking**
    (push returns 0 on full, `try_pop` returns `INT64_MIN` on empty); a
    script cannot deadlock on any primitive here. Pinned by
    `examples/ext_sync_test.cpp` (ctest target `ext_sync`): 16 tests incl.
    multi-thread stress (10k SPSC, MPMC contention, no lost/dup).
    Spec/plan: `planning/plan_SYNC_QUEUES.md`.

  These two pieces together cover the **multi-context parallelism** case
  the original entry names as covering "most real cases": a host runs one
  `context_t` per worker thread against shared compiled code, and the sync
  primitives let those workers (and host producer/consumer threads) coordinate
  on host-owned shared state. **In-context multithreaded script execution**
  (two ember-calling threads on one `context_t`) remains a non-goal and still
  races exactly as `planning/plan_CONTEXT_THREADSAFETY.md` S1.2 documents — the sync
  addon does not make a `context_t` safe for concurrent calls; the U2 contract
  is the discipline that keeps the queues correct.

## Tier 6 - language ecosystem (never strictly required)

- **Modules / live `link`** ✓ shipped in v0.5 — bidirectional script↔`.em` cross-module linking. `link "foo.em" as foo;` loads+registers a pre-compiled `.em` (or `link "foo" as foo;` links to an already-registered module); `foo::bar(args)` is the cross-module call. The runtime half (ModuleRegistry + kind-2 reloc) was built earlier; v0.5 added the source half (grammar, sema resolution, codegen emission, a linker/loader, an `--emit-em` pre-compile CLI mode). See `MODULES.md` (now implemented, not just a design sketch) + `examples/v0_5_live_modules_test.cpp`. The *textual* `import "path";` (parse-time source merge into one module) is unchanged and remains the one-file-bundle mechanism. Bare-name `link \"foo\";` now also resolves against an explicit module search path: `ember_cli --module-path DIR` (repeatable, ordered; `ember::ModuleSearchPath` in `src/module_search_path.hpp`). An already-registered module wins; otherwise `<dir>/foo.em` is loaded through the same hardened `.em` loader + unsigned/raw policy. Names are limited to `[A-Za-z0-9_-]` (no separators, `..`, `:`, NUL), the resolved file must stay inside its search dir, and cyclic links fail closed. Pinned by `tests/module_search_path_test.cpp`.
- **Namespaces** - **✓ SHIPPED** (Tier 6; structs and enums inside a namespace work as `M::P`, `M::E::B` and bare names inside the namespace, GA-LANG-03). `namespace Name { fn... global...
  struct... enum... }` is a naming prefix — its members are qualified as
  `Name::member`. The parser flattens a namespace decl into the `Program`'s
  existing vectors, stamping each member's `ns` field with the namespace name;
  sema resolves `Name::member` references against the `ns` prefix. A member
  inside a namespace is callable intra-namespace by bare name and cross-
  namespace by qualified name. Pinned by `tests/lang/valid_namespaces.ember` +
  `valid_namespaces_intra_call.ember` + `valid_namespaces_two_ns.ember`.
  **Globals are keyed by qualified name** (lifted 2026-12; was a security-repair
  limit): a global is `Ns::name` inside `namespace Ns` and bare `name` at top
  level, in sema's globals map, every host's globals-block layout
  (`compute_host_globals_layout` / `register_host_globals`, `GlobalDecl::key()`),
  the load-time initializer and the lowering. `namespace A { global v }`,
  `namespace B { global v }` and a top-level `global v` are three distinct
  globals with distinct, non-overlapping slots (any mix of scalar / struct /
  array types and sizes). A bare `v` inside `namespace A` (including inside a
  lambda written there) resolves to `A::v`, else to the top-level `v`;
  `B::v` always names exactly `B::v`. Two globals of the same qualified name
  (same namespace, or two top-level) are still a sema error. A host reading
  or seeding a namespaced global uses its qualified name (`"A::v"`) - the old
  bare-name alias is gone. Pinned by `tests/lang/valid_ns_globals_*.ember`,
  `sema_invalid_ns_globals_duplicate_*.ember`, and the
  `ember_passes_fix_ns_globals_*` / `ns_globals_em_*` CTests.
- **Preprocessor** - deliberately never; `engine.define(name,value)`
  (`planning/DESIGN.md` Section 8) + `const`/`constexpr` cover the legitimate
  compile-time-conditional needs without C-preprocessor footguns.
  A `#include`-equivalent is just module `import`.

## Slated for removal (deprecated)

- **`auto x = expr;`** — deprecated (2026-07-10). A redundant spelling of
  `let x = expr;` type inference (both share the same `is_auto` inference
  path in the parser). `let x = expr;` is the canonical inference form;
  `let x: T = expr;` is the explicit form. `auto` adds a second way to spell
  the same thing with no semantic difference, so it's deprecated for
  removal: using it emits a non-fatal sema warning (the program still
  compiles and runs). Migrate any `auto x = e;` to `let x = e;`. Removed
  from the in-tree tests; remove from the language after a grace period.

## Investigation-backed candidate changes

Changes recommended by a completed investigation. The first item below is
now DONE; the rest remain not-yet-slated-for-a-specific-milestone, listed
here so the decision and its evidence have a tracked home.

- **Runtime string encryption — DONE (2026-07-10).** Replaced the
  `__str_decrypt` heap-ptr native contract with an inline-stack-XOR
  lowering: an encrypted string literal is now decrypted inline into a
  compiler-hidden temp frame slot at each use site (see codegen's StringLit
  eval case / `alloc_str_temp` / `count_str_temps_block`). The plaintext is
  TRANSIENT — it lives only on the caller's stack frame for the
  expression's lifetime and is reclaimed at frame teardown; no heap, no
  host native call, no leak. The `__str_decrypt` host contract was removed
  entirely (`str_decrypt_fn`/`str_decrypt_name` dropped from `CodeGenCtx`);
  encryption is now pure codegen, so a host turns it on just by setting
  `Program::string_xor_key != 0` before sema (the CLI default is now `0xA5`,
  ON by default for the first time — the old "no in-tree host registers the
  native" barrier is gone). The `string`-handle path reuses the same inline
  XOR + `string_from_slice` (the handle owns the only persistent copy).
  **Design note: the const/non-const literal classification the original
  analysis recommended was NOT implemented — every encrypted literal takes
  the same inline-XOR path.** This is safe because the `string`-handle path
  copies out of the stack temp immediately (the handle owns the only
  persistent copy), and a raw `slice<u8>` literal that escapes the frame
  (returned, stored to a global, captured across loop iterations) has the
  same pre-existing dangling-slice-of-stack-local limitation that
  `local_array_view` already has — not a regression introduced here.
  Verified: ctest 22/22, lang 245/0/0 with encryption on (incl. a 260-byte
  literal test that forces the runtime-loop XOR path), plus a probe
  (`tmp_edit/enc2/`) confirming 0 native calls, distinct stack temps per
  use, and frame-reclaimed plaintext after return. See
  `../demo/STRING_ENCRYPTION_ANALYSIS.md` for the original analysis + the
  probe that demonstrated the old heap-residency leak.

- **Slice-of-stack-local escape safety — STAGE 1 DONE (2026-07-10), STAGE 2
  DONE.** A stack-backed slice (a `ViewExpr` over a fixed array, or an
  encrypted `StringLit` temp) could escape its frame — returned, stored to a
  global, stored into a global struct's field — and dangle. `is_local_array_view`
  guarded only 2 of 5 escape categories, and `StringLit`-derived slices were
  invisible to it entirely (all 5 open). Stage 1 (this pass, sema-only, no
  codegen): (1) `is_local_array_view` now covers a `StringLit` whose resolved
  type is `slice<u8>` (closes C1 return + C2a global-store for StringLit via
  the existing guards); (2) a new `AssignExpr` guard chases a `FieldExpr`/
  `IndexExpr` target to its root base and rejects when the root is a global
  (closes C2b for BOTH classes, incl. nested `go.inner.data = a[..]`); (3)
  updated the C1/C2a error messages from "local fixed array" to "stack local".
  **Stage 2 (SHIPPED, commit b6afea3 + regression pass): C3 and C5 are closed.**
  C3: `NativeSig::retains` (default false = copying/borrowing; `retains=true`
  opt-in) — a stack-backed slice passed to a retaining native is a sema error.
  C5: a call-graph fixpoint (`compute_borrow_retain`) computes per-fn
  `borrowed_params` (param flows to the return) and `retained_params` (stored
  to a global/global field, passed to a retaining native, or passed on to
  another script fn's retained param, transitively, incl. mutual recursion).
  A retained param rejects a stack-backed arg at the call site; a borrowed
  param does not — `is_local_array_view` tags the call RESULT as stack-backed,
  so `let r = id(a[..]); r[0]` still compiles while `return id(a[..])` and
  `g = id(a[..])` are rejected at the real escape point. Fn-handle and
  cross-module calls (callee body invisible) fail closed for stack-backed
  slice args. Tests: `slice_escape_stage2` CTest
  (`tests/slice_escape_stage2_test.cpp`: retaining vs borrowing native,
  direct/3-hop/mutual-recursion/native-transitive retain, identity return,
  sync `let`, fn-handle, cross-module) + `tests/lang/sema_*local_slice*`
  fixtures (fixtures that stored to `global g: u8[] = ""` were fixed to a
  legal `[0]` initializer so they fail for the intended rule). See
  `../demo/SLICE_ESCAPE_SAFETY_INVESTIGATION.md` (the 5-category escape matrix,
  probe evidence, and the full fix design) and `../demo/STRING_CONST_MODE_
  INVESTIGATION.md` (which established that the const-mode classification is
  subsumed by this fix — the owned `string`-handle path is already correct, so
  no separate const-mode feature is needed). Verified: ctest 22/22, lang
  255/0/0 (incl. 5 new `sema_invalid_*` regression tests for the closed
  categories). See `docs/spec/SPEC_AUDIT_2026-07-10.md` for F4 (the spec
  side of this — MEMORY_AND_GC §3/COMPILER_PIPELINE §4 called call-arg
  passing "perfectly fine"; the audit + this fix correct that claim).

- **Codegen optimization (gated on benchmark evidence).** ember v1 is a
  baseline JIT: a tree-walker that lowers the AST directly to x86-64 with a
  stack-spilling value convention (every value goes through rax/memory, no
  register allocation across expressions). The SSA-lite IR + linear-scan
  regalloc (COMPILER_PIPELINE §5) is the documented target — was EXPLICITLY
  DEFERRED per `planning/DESIGN.md` §9 ("no speculative optimization before
  the bench proves it matters"), but a benchmark system (`bench/`,
  `spec/BENCHMARK_SYSTEM_DESIGN.md`) PROVED the need per path, so the
  optimization is no longer speculative. Stage A (thin-IR backend), Stage B
  (.em v5 IR serialization), and Stage C (16 IR optimization passes + 7
  obfuscation passes) all
  SHIPPED. The full design is
  `spec/CODEGEN_OPTIMIZATION_DESIGN.md` (LLVM pass survey × JIT-scripting
  relevance, per-path waste mapping with line numbers, three architecture
  options, a staged recommendation, pass interface, migration plan). The
  roadmap entries below are gated, not scheduled; each carries its benchmark
  trigger.

  **Benchmark evidence (the gate, from `bench/results_codegen_paths.md`):**
  ember vs g++ -O2 (median ns ratio, the real "optimizing native" baseline):
  int_div **1.00x** (YAGNI vindicated — straight-line integer arithmetic is
  already adequate); call_overhead **5.23x** (safety off) / 6.12x (on);
  loop_overhead **5.69x** / 6.11x; slice_bounds **5.60x** / 9.15x (the bounds
  check is +54% safety-on overhead); string_decrypt **5.58x** / 6.27x;
  struct_by_value **3.00x**. So the SSA-lite IR + linear-scan regalloc is
  benchmark-PROVEN warranted on 5 of 6 paths, not speculative.

  **Passes-benchmark eligibility & ThinIR Struct-by-Value ABI (F-struct — SHIPPED).**
  The `bench_codegen_paths --passes` run (IR backend + pass pipeline + Stage 3
  regalloc) previously excluded three Stage A IR-backend gap paths (`slice_bounds`,
  `string_decrypt`, `struct_by_value`), hiding the F-struct `MISMATCH (ember=1640
  g++-O2=120)`. **F-struct is now SHIPPED** across all three native ABIs (Win64
  x64, Linux SysV AMD64 via `src/sysv_x64_classify.cpp`, and ARM64 AAPCS64 via
  `src/aapcs64_classify.cpp`), the full `--passes` optimization + regalloc
  pipeline, and `.em` v5/v6 IR serialization:
  - **ThinIR blob v4 (`IR_BLOB_VERSION = 4`)**: `ThinFunction::struct_layouts`
    carries the transitive closure of referenced by-value `ThinStructLayout`
    descriptors from `lower_function` through `thin_ir_ser` (backward-compatible
    with v1/v2/v3 blobs) into `em_loader`, where `validate_thin_function`
    validates acyclic layouts, field bounds, full struct param / `arg_frame_offs`
    spans, and `StructLitInit` combined offsets before any executable page is
    allocated, and `em_loader` reconstructs `StructLayoutTable` for load-time
    re-emit (`is_ir = 1`, 0 raw fallback).
  - **Cross-ABI emitter, regalloc & optimizer hardening**: `thin_emit.cpp`
    resets `rax_vreg` inside `copy_bytes` and zero-pads Win64 partial tail words;
    `thin_emit_arm64.cpp` handles AAPCS64 `CallNative` register-returned structs
    (`<= 16B` in `x0`/`x1`, HFAs in `v0..v3`) and caller-owned stack copies for
    `> 16B` indirect native struct args; `regalloc.cpp` marks full struct spans
    in `arg_frame_offs` and `FieldAddr` as foreign; `ext_opt.cpp` fixes
    `call_reads_frame_off` when `ret_type` is an opaque handle (`string`, etc.).
  - **Eligibility lifted & verified**: `bench/bench_codegen_paths.cpp` flips
    `struct_by_value`, `slice_bounds`, and `string_decrypt` to `ir_safe = true`
    (all 10/10 benchmark paths are now IR-eligible under `--passes`);
    `examples/thin_ir_test.cpp` re-enables `[2j]` slices, `[2k]` structs, `[2l]`
    strings, `[2m]` defer/globals, and all 11 `runtime_*.ember` corpus fixtures
    (zero Stage A skips remaining); `examples/thin_ir_struct_abi_test.cpp`
    (`thin_ir_struct_abi` CTest, 81 checks) + `examples/thin_ir_slice_string_test.cpp`
    (`thin_ir_slice_string` CTest, 39 checks across no-passes, 7-pass bench
    pipeline + regalloc, full Stage 3 pipeline + regalloc, `.em` v5 IR roundtrip,
    and OOB `BoundsCheck` trap preservation) + `ember_passes_fix_{fstruct_*,slice_bounds,string_decrypt}`
    pin all three workloads across every native ABI.

  **Recommended architecture (staged, no flag-day rewrite):**
  - **Stage 1** — DONE (2026-07-10). A peephole + per-basic-block local register
    allocator LAYERED OVER the current tree-walker (kept; added a post-emit
    peephole pass over the emitted byte buffer + a BinExpr integer-path local
    regalloc using the volatile r10 holding register, gated on an
    `expr_clobbers_r10` check). Ships behind flags (`enable_peephole`/
    `enable_local_regalloc`, default off → byte-identical to today; the full
    ctest suite (73/73) + lang gate (274/274) hold with flags off AND on — the
    optimizations are correctness-preserving). `src/peephole.{hpp,cpp}` ship the SmartImmPass (W4)
    + the inert SetccMovzxPass (W10) placeholder; `examples/codegen_opt_test.cpp`
    pins each rewrite's value-equivalence. Measured (bench/bench_codegen_paths,
    safety-off median): call_overhead -14% (1225700→1058700 ns), loop_overhead
    -15% regalloc-only (9546300→8100000 ns), slice_bounds +8% regression (the
    `mov r10/rax` reg-reg dependency chain + 6 bytes is net slower than the hot-L1
    `push/pop` store-to-load forwarding for the simple `i+1` pattern — the
    microarchitectural finding Stage 2's cost-model regalloc addresses). See
    `spec/CODEGEN_OPTIMIZATION_DESIGN.md` §8 for the full table. Gate (the
    5-9x call/loop/slice/string slowdowns are spill-bound): CONFIRMED; Stage 1
    ships the working subset (the loop/call wins; the slice regression motivates
    Stage 2).
  - **Stage 2** — **Stage A SHIPPED (2026-07-10)** as the landed Stage-2
    stepping stone: the thin three-address IR compile-time backend
    (`AST → ThinFunction → x64` via `lower_function` + `emit_x64`), behind
    `CodeGenCtx::enable_ir_backend` (default off → byte-identical tree-walker;
    on → value-equivalent, NOT byte-identical). Value-equivalent for scalar
    integer arithmetic + control flow (if/while/for/do-while/switch,
    break/continue) + recursion + division forms, gated by `thin_ir_test` +
    `thin_ir_struct` (75 + 22 internal checks, all PASS; lang suite 274/274;
    the CLI never sets the flag, so
    the default path is the unchanged tree-walker). Composes with
    `enable_peephole`; obf functions fall back to the tree-walker. KNOWN GAPS
    (documented as SKIP in `thin_ir_test`, Stage B/C work): slices (index +
    bounds), structs (by-value arg/return/field/reassign), strings (native +
    inline-XOR decrypt), defer-cleanup emission, fixed-array indexed store.
    `src/thin_ir.{hpp,cpp}` (the IR + stable `ThinOp` serialization boundary) +
    `src/thin_lower.{hpp,cpp}` + `src/thin_emit.{hpp,cpp}`. This was the
    foundation for Stage B (`.em` IR serialization — the security property) and
    Stage C (IR optimization passes over the `ThinFunction`). **Stage C and
    Stages 2/3 have now shipped** — see the Stage 3 and Stage C entries below
    (composable pass system + 21 IR optimization passes including SSA-lite phi
    promotion `ssa`/`mem2reg`, safe leaf inlining `inline`, and self-recursive
    tail-call optimization `tco` + 7 obfuscation passes). See
    `spec/CODEGEN_OPTIMIZATION_DESIGN.md` §8 (Stage A status).
  - **Stage 3** — **SHIPPED.** Both halves of Stage 3 are now shipped:
    1. **SSA-lite rename + phi-driven cross-block scalar promotion**
       (`extensions/opt/opt_ssa.cpp`, registered as `ssa` / `mem2reg`): computes
       dominator trees + iterated dominance frontiers over `ThinFunction` basic
       blocks, promotes non-escaping scalar frame slots (`StoreFrame`/
       `LoadFrame` without address escapes) into SSA-renamed VRegs with explicit
       internal phi nodes, collapses trivial phis & propagates cross-block
       copies, and cleanly deconstructs live phis into parallel edge copies
       (with critical-edge splitting and cycle breaking) so output IR stays 100%
       standard `ThinOp` for `emit_x64`, `emit_arm64`, `thin_interp`/WASM, and
       `.em` serialization.
    2. **CFG-aware linear-scan register allocator** (`src/regalloc.{hpp,cpp}`):
       runs backward CFG liveness (`live_in`/`live_out`) to compute CFG-sound
       cross-block live intervals (assigning callee-saved registers to SSA-
       promoted diamond joins and loop-carried phi VRegs as well as single-block
       scalars, spilling under pressure, and promoting residual hot loop-carried
       frame slots). Runs after the optimization passes when
       `CodeGenCtx::enable_regalloc = true` (`--passes`). Pinned by `regalloc`,
       `ir_stage3_opt`, `ir_inline`, and the `ember_passes_fix_stage3_*`
       end-to-end exit-code gates.

  - **Stage C — SHIPPED (steps 1-5 + subsequent pass batches, 2026-07-10 onward).** The
    composable IR pass system over the `ThinFunction`, wired into `CodeGenCtx`
    and the CLI (`--passes <names>`, `EMBER_IR_PASS` bench env). Steps 1-5
    shipped 2026-07-10: step 1 the pass-system infrastructure + unit test; step
    2 the first three IR optimization passes (ConstProp, DCE, CSE); step 3 the
    pass-manager wiring into `CodeGenCtx` + CLI `--passes` + the `EMBER_IR_PASS`
    bench knob; step 4 LICM (loop-invariant code motion); step 5 the
    SubstitutionPass (MBA obfuscation, `extensions/obf/`). Subsequent batches
    expanded both sets: the four 2026-07-11 IR passes (store-to-load forwarding
    `forward`, copy propagation `copyprop`, instruction combining `instcombine`,
    dead-store elimination `dse`), then `simplifycfg`, `gvn`, `bounds-elim`,
    `sccp`, `lsr` (loop strength reduction), `unroll` (constant-trip-count loop
    unrolling), `spill_elim` (dead spill elimination), `peephole`,
    `branch_folding`, `tailcall`, and the Stage 2/3 completion passes
    `ssa`/`mem2reg` (SSA-lite phi-driven scalar promotion), `inline` (N1 safe
    small-leaf script-fn inlining), and `tco` (T1 architecture-neutral
    self-recursive tail-call-to-loop optimization); and the obfuscation set grew
    from `subst` to also include `mba_expand`, `const_encode`, `opaque_pred`,
    `deadcode`, `str_encrypt`, and `block_split`. The tree now carries **21 IR
    optimization passes** (`constprop`, `dce`, `cse`, `gvn`, `licm`, `forward`,
    `copyprop`, `instcombine`, `dse`, `simplifycfg`, `bounds-elim`, `sccp`,
    `lsr`, `unroll`, `spill_elim`, `peephole`, `branch_folding`, `tailcall`,
    `tco`, `ssa`/`mem2reg`, `inline` — `extensions/opt/`) + **7 obfuscation
    passes** (`subst`, `mba_expand`, `const_encode`, `opaque_pred`, `deadcode`,
    `str_encrypt`, `block_split` — `extensions/obf/ext_obf.cpp`) = **28 total**.
    All 28 are registered and shipped; `str_encrypt` and `block_split` are
    value-preserving (pinned by `tests/lang/valid_obf_str_encrypt.ember` and
    `valid_obf_block_split.ember`, run with `--passes str_encrypt` /
    `--passes block_split`); the IR-backend `--passes` execution path is pinned
    by `ember_passes_unroll`/`_lsr`/`_sccp`, `ember_passes_fix_stage3_ssa_tco`,
    and `ember_passes_fix_stage3_opt_validation` (exit `177` with
    `ssa,inline,tco` composed across the full pipeline).
    Pinned by `examples/ember_pass_test.cpp` (`ember_pass`),
    `examples/ir_passes_test.cpp` (`ir_passes`),
    `examples/ir_stage3_opt_test.cpp` (`ir_stage3_opt`), and
    `examples/ir_inline_test.cpp` (`ir_inline`). Spec/design:
    `spec/PASS_SYSTEM_DESIGN.md`.

  **Ordered optimization entries (research prediction, confirmed/reordered by
  the benchmark; build first):**
  1. **R1 Register allocation** (per-block local → CFG-aware linear-scan) — **SHIPPED** (at the IR level; the ThinIR emitter still routes binops through push/pop, GA-PERF-02).
     Fixes the BinExpr per-expression spill + the CallExpr arg stash; handles
     cross-block SSA phi VRegs via backward CFG liveness. Stage 1 → 3.
  2. **R-loop LICM** (loop-invariant code motion) — **SHIPPED.** Fixes
     loop-invariant exprs re-evaluated per iteration. Stage 1 → 2.
  3. **P1 Peephole** (redundant-guard trimming + `setcc;movzx`) — **SHIPPED.**
     Per-site byte savings on div/overflow/bounds/call-target guards. Stage 1 → 2.
  4. **I1 Instruction selection** (smart immediate forms) — **SHIPPED** (post-emit only, behind `enable_peephole`, which no host sets; the default emits `movabs`, GA-PERF-09).
     `IntLit`→10-byte `mov rax,imm64` rewritten to cheaper imm32 forms. Stage 1.
  5. **N1 Inlining** (small leaf script fns, `inline` pass in
     `extensions/opt/opt_inline.cpp`) — **SHIPPED.** Eliminates intra-module
     `CallScript` dispatch overhead for small leaf scalar callees while
     preserving hot-reload safety (inlines only `constexpr`, `@inline`-marked,
     or static-module callees; never inlines `@noinline`, lambdas, coroutines,
     or recursive/non-leaf callees). Stage 2.
  6. **T1 Tail-call optimization** (`tco` self-recursion-to-loop IR pass in
     `extensions/opt/opt_tco.cpp` + `tailcall` x64 sibling tail-JMP pass) —
     **SHIPPED.** Turns direct self-recursive tail calls (`sum_tail`, `gcd`,
     `fib_tail`, any arity) into O(1)-stack loops across x86-64, ARM64,
     `thin_interp`/WASM, and `.em` serialization while preserving `BudgetCheck`
     enforcement and leaving non-tail recursion and `defer`-guarded calls
     intact. Stage 2.
  7. **C1/D1/B1/CSE1/R2/W9** — **SHIPPED.** Constant prop/folding, DCE/DSE,
     branch folding, CSE/GVN, bounds-check elision, SCCP, LSR, loop unrolling,
     and dead spill elimination. Stage 1-2.

  See `spec/CODEGEN_OPTIMIZATION_DESIGN.md` §3 (per-path waste), §4
  (architecture), §5 (full prediction table) for the complete design; see
  `spec/BENCHMARK_SYSTEM_DESIGN.md` + `bench/` for the harness + results.

## 2026-12 review — new directions & gap backlog

Added 2026-12-17. It comes from a six-part review: spec versus implementation, implementation caveats, safety and diagnostics, runtime and compiler efficiency, platforms and console, and developer experience and docs. The review ran several hundred probes (about 110 spec probes, plus 307- and 347-file `tests/lang` sweeps) against the x64 JIT, the ARM64 JIT under QEMU, the ThinIR interpreter (`console_run`) and the self-hosted preview. The evidence for each item (file:line, probe, proposal, effort) is in `planning/GAP_ANALYSIS_2026-12.md` under the item's `GA-*` ID. That document is the 2026-12 refresh; it does not replace `planning/GAP_ANALYSIS.md`.

**How to read this section.**
- Items are plain bullets on purpose, not `- [ ]` checkboxes. The Stop hook (`.agents/hooks/check_todos_on_stop.py`) tracks every unchecked box in this file, so this backlog would flood it. The active queue is `TODO.md`: an item becomes active by adding a checkbox there.
- Priorities:
  - **U** — the user asked for it. These items are ordered by dependency (§A).
  - **P0** — a silent wrong result or a sandbox hole.
  - **P1** — high value.
  - **P2** — worthwhile.
  - **P3** — later or optional.
- **Compat:** marks an item that changes current behaviour. Each such item names its migration or opt-in, because existing features must keep working.
- Every item stays within the hard non-goals below: no OOP, templates, goto or preprocessor.

**The keystone: the ThinIR interpreter (`src/thin_interp.cpp`).** It is the only execution engine for the web console, for `ember_pocket_native`, and for iOS, where JIT is not allowed. Of 307 eligible `tests/lang` programs, a probe ran 234 through it as console carts with 0 value mismatches against the JIT; 70 could not load (missing console natives or the setup budget). CI never checks that parity, the interpreter is about 80x slower than unoptimised JIT on a tight loop kernel (10-50x per `WASM_PROGRESS.md:449`), and float-to-int casts differ between x64 and the other backends. GA-IOS-02, GA-PERF-05 and GA-LANG-02 therefore underpin all of §A.

### A. User-requested directions

#### A1. Native iOS support (interpreter-first)

The ISA and ABI really are a small step from Apple Silicon: `emit_arm64` output is valid iOS code. Execution is the large step. **iOS does not let third-party apps JIT.** An App Store app cannot map writable memory as executable. For third-party apps, `MAP_JIT` and the dynamic-codesigning entitlement are reserved for Apple's own processes (approved third-party browser engines in the EU are the only third-party JIT entitlement, and it does not apply to ember), and the macOS W^X calls in `src/platform.cpp` (`pthread_jit_write_protect_np`) are not an option on iOS. A development-signed build with a debugger attached has historically been able to JIT, but this varies by iOS version and is not a supported product tier. Check this against the current SDK and App Review Guidelines when the work starts. GA-IOS-01/02 have no dependencies and run in parallel with GA-POCKET-01 and GA-BORDER-01.

So iOS runs ember through the interpreter first. AOT-compiled arm64 objects are a later, benchmark-gated tier, and JIT exists only in dev or sideload builds. The Ember Pocket console already runs carts only through the interpreter (`console/core/console_runtime.cpp:549`), so the iOS Pocket app needs no JIT at all.

- **iOS no-JIT build mode** (GA-IOS-01, U) — Add an `EMBER_TARGET_IOS` (or `CMAKE_SYSTEM_NAME=iOS`) configuration that forces a new `EMBER_NO_JIT` mode. To build it, split today's Emscripten-only `EMBER_WASM_INTERP` stubs into two parts: `EMBER_NO_JIT` (no executable memory; interpreter execution) and `EMBER_WASM` (Emscripten specifics only). Add these changes:
  - `TARGET_OS_IPHONE` is tested before the macOS branch in `platform.cpp`.
  - modules get an `os=ios` `.em` tag.
  - `call_raw` and keyed JIT are off in this mode, while threads stay on.
  - a macOS CI job runs an iOS-simulator build of `ember` + `ember_console_core`. The simulator enforces neither code-signing nor W^X, so it does not prove the build is JIT-free.
  - a build-level no-JIT proof: a CTest that runs `nm` on the `EMBER_NO_JIT` libember and fails on any reference to the mprotect-with-exec helpers, `MAP_JIT`, `pthread_jit_write_protect_np`, `sys_icache_invalidate` or the JIT thunk symbols, plus a Linux run of the `EMBER_NO_JIT` lang subset under `prctl(PR_SET_MDWE)`.

  **Dependency:** none. **Status:** TODO.
- **Interpreter as a first-class host backend** (GA-IOS-02, U, keystone) — Lets embedders choose the interpreter instead of the JIT. It covers:
  - `ember run|test --backend interp` and a `jit|interp` choice in the module/HotReloadDomain build path.
  - the full extension set, GC env included, wired for interpreter hosts.
  - interpreter-native coroutines, which are stubbed today.
  - a generic native-call trampoline in place of the hand-written signature table, which allows at most 4 int words and a slice only as the first parameter.
  - a CI gate running the whole `tests/lang` suite through the interpreter and diffing it against the JIT.

  Also correct the stale "W2 gaps" in `planning/WASM_PROGRESS.md`. **Dependency:** none (GA-IOS-01 for the iOS configuration). **Status:** TODO.
- **Ember Pocket for iOS, staged** (GA-IOS-03, U) — Three stages:
  - **Stage 0:** validate the existing PWA on a real iPhone and iPad (it has never run on WebKit) and fix what breaks. This is user-gated because it needs a device.
  - **Stage 1:** a native app built from the shared Pocket frontend plus the no-JIT build. It uses the `full` border with multi-touch, portrait lock in v1, safe-area insets (read through UIKit; the app stays on SDL2 built from a pinned source release, GA-POCKET-13, because `SDL_GetWindowSafeArea` is SDL3-only), an `ambient` AVAudioSession, and pause and save-flush on background. Saves go in Application Support and drop-in carts in Documents, visible in the Files app. Market traffic uses NSURLSession.
  - **Stage 1 verification:** a simulator CI build that runs the goldens (`xcrun simctl spawn` of a test binary, or an XCTest bundle). It cannot be closed from the Linux host.
  - **Stage 2:** TestFlight. Signing secrets are user-gated. App Store plumbing: `PrivacyInfo.xcprivacy` (required-reason APIs for file timestamps and UserDefaults), the export-compliance declaration (`ITSAppUsesNonExemptEncryption`; the app uses HTTPS and Ed25519), and age-rating and UGC answers for Market carts.

  App Review risks to check at submission, not assume: 2.5.2 (downloaded executable code) versus 4.7 (mini games / downloadable games), 1.2 (user-generated content; the Market admin panel exists), and 4.8 (login; keep the app play-only). The fallback is built-in plus signed official carts only. **Dependency:** Stage 0 has none. Stage 1 needs GA-IOS-01, GA-POCKET-01/02/06 and GA-BORDER-01–04. **Status:** TODO.
- **Stable C ABI `include/ember/ember.h`** (GA-EMBED-02, P1) — Opaque engine and module handles, native registration, compile with diagnostics, call with a trap report, and reload. Swift (iOS), C#, Rust and Godot hosts all need it. The console's `ec_*` ABI already shows the pattern works. **Dependency:** GA-EMBED-01. **Status:** TODO.
- **Portable IR-only `.em` modules for interpreter hosts** (GA-IOS-04, P2) — An interpreter load path in `em_loader` that deserializes, validates and interprets, with no `alloc_executable`. Adds an `abi=ir-portable` tag so all-IR modules load on any interpreter host. **Dependency:** GA-IOS-02; GA-SAFE-07 for signed loading. **Status:** TODO.
- **Native-speed iOS tiers: AOT and dev-only JIT** (GA-IOS-05, P3) — Two optional tiers:
  - (a) `ember aot --target arm64-apple-ios` writes a `.S`/Mach-O object from `emit_arm64`, moving imm64 fixups into a `__DATA` table, and the object is linked into the app. Hot reload stays interpreter-only.
  - (b) a dual-mapped W^X JIT for development-signed builds with a debugger attached only. Behaviour varies by iOS version and it is not a supported product tier; sideloaded builds do not get JIT without a debugger. Never compiled into App Store builds.

  **Dependency:** GA-IOS-01/02, plus benchmark evidence that the interpreter (after GA-PERF-05) is too slow. The first step is the P2 design spike GA-IOS-08. **Status:** TODO (deferred, benchmark-gated).
- **Library packaging for iOS** (GA-IOS-07, P2) — Ship libember (`EMBER_NO_JIT`) as an `ember.xcframework` with device and simulator slices, plus a Swift Package manifest over the GA-EMBED-02 C ABI and a minimal Swift sample that runs a script through the interpreter. **Dependency:** GA-IOS-01, GA-EMBED-02. **Status:** TODO.
- **AOT design spike** (GA-IOS-08, P2) — Have `emit_arm64` write one relocatable Mach-O or ELF object for a fixed benchmark script, enumerate its absolute-address fixups (dispatch table, globals base, native pointers, trap stubs), and report size and the effort to generalise. **Dependency:** GA-IOS-01. **Status:** TODO.

#### A2. Native Ember Pocket runtimes for every native platform

| Platform | Pocket today | Target |
|---|---|---|
| Web / PWA (WASM) | ✓ shipped (`web/console/`) | border modes (GA-BORDER), Gamepad API (GA-POCKET-09) |
| Linux ARM64 handheld (R36S/RG36, PortMaster) | ✓ shipped (`console/linux/`, SDL2) | `handheld` border by default |
| Linux x64 desktop | raw binary in the release tarball (`release.yml:55-64`), no `.desktop`, icon or border | `.desktop` + icon artifact, `full` border |
| Windows x64 | none (console core excluded, `CMakeLists.txt:2555-2563`) | MinGW + SDL2 build, zip release |
| macOS ARM64 | `console_run` only | `.app`, HiDPI, signed and notarized |
| iOS | none | §A1 |
| Android | none | open question for the user (GA-POCKET-12) |

- **Shared native Pocket frontend** (GA-POCKET-01, U) — Split `console/linux/main.cpp` (1462 lines) into three parts under `console/native/`:
  - `pocket_host`, with no SDL: catalog, launch handoff, watchdog and quarantine, menu chord, `.epsav`, market and leaderboards.
  - `pocket_sdl`: video plus the border compositor, audio, input, and lifecycle.
  - thin per-platform `main`s.

  Rename `EMBER_BUILD_LINUX_CONSOLE` to `EMBER_BUILD_POCKET_NATIVE` and keep the old name as an alias. Keep `--headless` free of SDL. Stay on SDL2, which PortMaster firmware ships, but shape the loop so SDL3's callback main can be adopted later. **Dependency:** none. **Status:** shipped (native Linux): the host/SDL split into `console/native/` with a thin `console/linux/main.cpp`; GA-POCKET-02 (transport, `Paths`) and the SDL3 callback reshape remain.
- **Portable HTTPS transport and platform data directories** (GA-POCKET-02, U) — Today HTTPS works by fork/exec of `curl` (`market_client.hpp`), which is impossible on iOS and absent on Windows. Replace it with an `HttpTransport` interface; the backends that build on the Linux host are curl and a loopback test backend, while WinHTTP belongs to GA-POCKET-03 and NSURLSession to GA-POCKET-04 and GA-IOS-03. Add a `Paths` interface defaulting to `SDL_GetPrefPath`. Write the sibling `.epsav` only where the script directory is writable. **Dependency:** GA-POCKET-01. **Status:** TODO.
- **SDL2 sourcing and bundling** (GA-POCKET-13, U) — `thirdparty/` has no SDL. Pin one SDL2 version and obtain it per platform: the MSYS2 package on Windows; a bundled dylib or static link inside the macOS `.app` (with `install_name` fixed and the nested library codesigned); a source build or xcframework on iOS. Ship the SDL licence text in every bundle. **Dependency:** GA-POCKET-01. **Status:** TODO.
- **Windows x64 Ember Pocket** (GA-POCKET-03, U) — A MinGW build of `ember_console_core` + `ember_pocket_native` with SDL2 (MSYS2) and a bundled `SDL2.dll`. Saves in `%APPDATA%`, `full` border by default. CI runs `console_headless` golden FNVs (this also proves MinGW determinism), `console_bootloader` and an SDL dummy-driver smoke test. Releases ship a zip. **Dependency:** GA-POCKET-01/02, GA-BORDER-01–04. **Status:** TODO.
- **macOS ARM64 Ember Pocket app** (GA-POCKET-04, U) — `Ember Pocket.app` with an Info.plist, an `.icns` icon, `SDL_WINDOW_ALLOW_HIGHDPI`, and integer scaling computed in drawable pixels. Ships with Developer ID signing, hardened runtime and notarization; the console needs no `allow-jit`, while `ember_cli` gets it. Signing secrets are user-gated. This pipeline is the base for GA-IOS-03. **Dependency:** GA-POCKET-01/02, GA-BORDER-01–04. **Status:** TODO.
- **Linux x64 desktop packaging** (GA-POCKET-05, U) — A `.desktop` file, icon and release artifact (AppImage optional), with the `full` border by default. **Dependency:** GA-POCKET-01. **Status:** TODO.
- **Native runtime UX parity** (GA-POCKET-06, P1) — Today a trapped cart prints to stderr every tick and the screen just freezes. Add:
  - host-drawn TRAP and CRASH overlays offering Resume, Reset and Menu.
  - a PAUSED overlay shown on focus loss or backgrounding.
  - `SDL_APP_*` lifecycle handling: flush `.epsav` and pause audio.
  - a host settings overlay on MENU long-press: border, scale, look, volume, market, quit.

  **Dependency:** GA-POCKET-01. **Status:** TRAP screen (plain words, the game's line, the language's reason; START AGAIN / MENU), PAUSED screen (tap of the menu chord, MENU button or `P`) and `SDL_APP_*` / SIGTERM / SIGHUP handling done on `feat/handheld-messages` (`docs/LINUX_HANDHELD.md`, "Message screens"); settings overlay and the PAUSED screen on focus loss still TODO.
- **Web console Gamepad API** (GA-POCKET-09, P1) — Poll `navigator.getGamepads()` using the native mapping table and deadzone, with Guide as the menu chord. This is a prerequisite for a meaningful `handheld` mode on the web; GA-BORDER-04 builds the auto-offer on top of it. **Dependency:** none. **Status:** TODO.
- **One shared native synth with PCM hash tests** (GA-POCKET-07, P2) — The native synth claims to match `audio.js` but differs in envelope, master gain and noise. Move it to `console/native/synth.*`, align it with `audio.js`, and add `--dump-audio` with per-platform FNV goldens. **Dependency:** GA-POCKET-01. **Status:** TODO.
- **Cross-platform float-math determinism in the console sandbox** (GA-POCKET-08, P2) — Bind transcendental natives to a bundled portable libm subset, console-only, so community carts and global leaderboards produce identical results on glibc, Apple, MinGW and Emscripten. **Dependency:** GA-POCKET-03/04 CI. **Status:** DONE 2026-12-23 on `feat/urgent-fixes`.
- **Native `--watch` cart dev loop** (GA-POCKET-11, P2) — `ember_pocket_native --cart x.ember --watch` keeps state across a hot swap, reusing `console_run --swap`. **Dependency:** GA-POCKET-01. **Status:** TODO.
- **Native screen looks** (GA-POCKET-10, P1; raised from P3 on 2026-12-17 at the user's request: the native runtime is missing the web console's pixel-emulating screen shaders) — Port the web display pipeline (`tools/display/display.js` + `presets.json`: the integer LUT with `backlight()`/`light()`, the cell-gap pixel grid, bloom, vignette and the Calm flash gain) to `ember_pocket_native`, with the Crisp, Soft LCD and Warm glow presets selectable by CLI, environment variable and hotkey, and an off switch. Default to the web default (Soft LCD) unless measurements on the handheld force Crisp there. Check output against the `tools/display/ref.py` CPU reference and keep the window goldens deterministic on x64 and ARM64. **Dependency:** GA-POCKET-01 (done on `feat/pocket-native-frontend-border`). **Status:** the shaders landed on `feat/pocket-native-display`: the web's GLSL runs as OpenGL ES 2.0 through SDL2 (generated from `display.js`, `--display off|crisp|soft|glow`, F3 / L1+R1, Soft LCD with the pixel grid by default, a frame-time quality ladder, and the flat CPU path as the fallback), tested against `ref.py` on Mesa llvmpipe (x64 and ARM64 under QEMU). **Measured on the ANS13 (Mali-G31) on 2026-12-22:** the KMSDRM context works and the looks hold 60 fps (see "A Cheaper Screen Look" below). **Still open:** persistence of the look waits for GA-POCKET-02. Design: `docs/planning/plan_DISPLAY.md` section 16.
- **Android** (GA-POCKET-12, open question) — Is Android in scope? The console core needs no JIT, SDL supports Android, and Android handhelds match the `handheld` border case. **Dependency:** a user decision, then GA-POCKET-01 and GA-IOS-02. **Status:** TODO (needs decision).

#### A3. Virtual console border (two modes, web and native)

There are exactly two user-selectable modes, both drawn from one shared spec:
- **`handheld`**: the `full` shell spec **cropped at the bottom edge of the screen bezel** (same shapes, palette and wordmark), with **no bottom button panel** because the device has physical buttons. It is the default on Linux ARM handhelds (the PortMaster launcher passes `--border handheld`) and is offered when a gamepad is the only input. **The screen is laid out first** at the existing maximum integer scale, and whatever shell art fits fills the leftover margins. Decoration never costs a scale step: reusing the web shell's proportions would drop the R36S from 3x to 2x. The trade-off: on a 640x480 R36S at 3x (480x432) only about 24 px remain above and below, so the top shell art is clipped to that (the default here) or the scale drops to 2x. This is a user decision (GA-BORDER-02).
- **`full`**: the complete button section below the screen — D-pad, A, B, START, SELECT, a dedicated MENU button (it sends the SELECT+START hold) and `?` key hints. It is the default on touchscreens and desktops: Windows, macOS, Linux desktop, iOS, and the web shell (`shell=1`).

A bare screen appears only as an automatic fallback when neither mode fits the window. It is never a third mode.

- **Shell spec and deterministic rasterizer** (GA-BORDER-01, U) — `console/shell/shell_spec.json` is versioned. It holds shapes in u-units taken from `console.css:207-318`, light and dark palette tokens, text drawn in the console font, hit regions with tap padding, and the `handheld` mode, defined as the same spec cropped at the bezel's bottom edge. A `--check` generator keeps the `console.css` custom properties in sync, and `SHELL_SCREEN_SHARE` / `SHELL_RATIO` become derived values instead of hand-copied magic numbers. A header-only C++ SDF rasterizer draws the border into RGBA deterministically, so it can be hashed. **Dependency:** none. **Status:** shipped (native Linux).
- **Two-mode screen-first layout** (GA-BORDER-02, U) — `handheld` keeps `compute_viewport`'s maximum integer scale; the stripe, LED and wordmark go in the largest margin and are dropped if they do not fit. `full` ports `embed.js` `fitShell`: integer cells first, then the shell sized around them, falling back to `handheld` below 2x. Open questions for the user: on a landscape phone, does `full` lock to portrait in v1, or arrange the panel beside the screen? And on the R36S, keep 3x and clip the top shell art, or drop to 2x to show it? **Dependency:** GA-BORDER-01; GA-POCKET-01 for the shared frontend, though `handheld` may land on the current `console/linux` runtime first. **Status:** shipped (native Linux).
- **Full-mode input** (GA-BORDER-03, U) — A pure hit-test function, (layout, pointers) -> button bits, using the web's `padBits` rule (0.25 deadzone, diagonals) and the tap reach. It handles SDL multi-touch fingers and the mouse, draws pressed states, and shows keyboard-hint labels on desktop. Acceptance tests: the mouse presses two buttons at once (keyboard plus click), and controller hot-plug switches the offered mode in `full` on iOS and desktop. **Dependency:** GA-BORDER-01/02. **Status:** shipped (native Linux). Remaining: the controller hot-plug acceptance test, and the finger path is untested on a real touch device.
- **Border configuration** (GA-BORDER-04, U) — `--border handheld|full` and `EMBER_POCKET_BORDER`, persisted in the pref-dir settings and set per platform: PortMaster `handheld`, everything else `full`. When a gamepad is connected and there is no touch device, the runtime offers to switch to `handheld`, but never overrides an explicit choice. On the web: `?border=handheld|full`, keeping `shell=1` as an alias for `full`. **Dependency:** GA-BORDER-02; GA-POCKET-09 for the web auto rule; GA-POCKET-06 (soft) for the settings-overlay entry. **Status:** shipped (native Linux): `--border`, `EMBER_POCKET_BORDER`, platform default (`handheld` on Linux aarch64, `full` elsewhere), PortMaster passes `handheld`. Web: `?border=full` is shipped as an alias of `shell=1` (`border=handheld` is reserved and shows the bare screen). Persisted setting, gamepad auto-offer and web `border=handheld` rendering remain, the latter gated on GA-POCKET-09.
- **Border parity tests** (GA-BORDER-05, U) — Shared `console/tests/shell_layout_vectors.json` and hit vectors, checked by both node (`embed.js`/`phone_shell.js`) and a C++ ctest with exact equality. Add `--dump-window-ppm` composited-window FNV goldens for `handheld`@640x480 and @720x720 and `full`@1080x1920 and @1179x2556, run on Linux x64, ARM64 under QEMU, Windows and macOS. **Dependency:** GA-BORDER-01–03. **Status:** shipped (native Linux).
  **Remaining after the native Linux border work (2026-12):** GA-POCKET-02 (`HttpTransport`, `Paths`/pref dir), the persisted border setting, the gamepad-only auto-offer of `handheld` and its hot-plug test, the F2 toggle and settings entry, the native light theme, the landscape side-panel `full` layout, safe-area insets and dpr != 1, Windows/macOS goldens and un-gating `pocket_shell` for their CI, and web `?border=handheld`.

#### A4. Platform support follow-ups — Linux AArch64 (branch `feat/linux-arm64-jit`)

The native AArch64 JIT host is ported to Linux on branch `feat/linux-arm64-jit`, which is not merged yet. It is QEMU-validated: CTest 204/204 and lang 649/649. After it merges, these remain (GA-PLAT-02). The real-hardware items are user-gated:
- **Real-hardware validation** — Run hello, `optimization_validation` and the lang suite on an RK3326 device (R36S/RG36), checking icache maintenance on real cores. Only then describe the PortMaster bundle as JIT-capable. **Dependency:** branch merge and a device. **Status:** TODO.
- **16K/64K-page kernels** — Run the same suite on a 16K-page and a 64K-page aarch64 kernel. **Dependency:** branch merge and hardware or a VM. **Status:** TODO.
- **BTI enforcement** — Build against a BTI-marked sysroot; the Debian 12 cross sysroot is unmarked. Then make the `linux-arm64-bti` job meaningful. **Dependency:** branch merge. **Status:** TODO.
- **macOS CI for the dual-format `darwin_arm64_*.S`** — The thunks and context switch now assemble as both Mach-O and ELF. Get `macos-arm64` green on the branch before merging. **Dependency:** none. **Status:** TODO.
- **Required ARM64 QEMU CI** — Drop `continue-on-error` from `linux-arm64-qemu` / `linux-arm64-bti` after N consecutive green runs. **Dependency:** branch merge. **Status:** TODO.
- **AAPCS64 stack arguments** (GA-PLAT-01, P1) — A function with 9 i64 params or 5 slice params used to compile on x64 but fail on every ARM64 target. **Status:** DONE (2026-12, `feat/arm64-stack-args`): `emit_arm64` passes and receives AAPCS64 stack arguments for script, indirect, cross-module and native calls (integer words, slices/lambdas, structs and HFAs that do not fit the remaining registers go whole to the stack, floats past `v7`, `>16`-byte aggregates by pointer); the outgoing area is reserved at the bottom of the frame by `plan_frame`. Layout in `CODEGEN_SPEC_ARM64.md` §2 "Stack arguments". Validated on QEMU cortex-a35 on the final commits (lang suite 1,724/0/0, ctest 481/481, all 16 carts match the interpreter on the console JIT prototype); the ANS13 ran the first design only (lang suite 1,722/0/0, the four carts match), and a re-run of the final commits on the device is open in TODO.md. One documented refusal, for natives only on Apple arm64: a stacked argument smaller than 8 bytes or of non-multiple-of-8 size (Apple packs stack arguments; macOS itself is not validated on hardware here); script-to-script calls use 8-byte slots on every OS.
- **Feature × platform matrix** (GA-PLAT-03, P1 for the matrix; P2 for the ports) — Add a matrix to "Platform support" covering JIT, tree-walker, regalloc, coroutines, threads, keyed, `@obf_keyed`, polymorphic, `.em` v5, bundler, VST3 and console, per target. Keyed execution and `@obf_keyed` are Win64-only today (`engine.cpp:1353-1417`). Porting them to SysV and AArch64 is the P2 follow-up. **Dependency:** none. **Status:** TODO.

### B. Correctness and safety (P0 first)

- **`throw` runs pending `defer`s** (GA-LANG-01, P0, spec change) — On x64, ARM64 and the interpreter, `throw` skips every pending `defer` (probe `q07`: 5 where 15 is expected), so `defer release(h)` leaks locks and resources. The self-hosted compiler does run them. Fix: in-function cleanups before the catch jump, plus a cleanup-only handler on `catch_bufs` for cross-frame unwinding. This changes `CODEGEN_SPEC` §13 (`:737` says "M5 does not add exception/trap unwinding"): edit it and the gotchas page, state that runtime traps still bypass defers, and test that a division by zero inside `try` still skips them and that budget and depth accounting are unchanged. **Dependency:** none. **Status:** TODO.
- **`ember test` false greens** (GA-TOOL-12, P0) — A file with an undefined name reports "ok 1/1", because unannotated files are parse-only. Fully compile them; independent of `@test` discovery (GA-TOOL-02) and `assert` (GA-LANG-08). **Dependency:** none. **Status:** DONE (2026-12): unclassified files are sema-checked; `parse_only_*` opts out.
- **Global initializers start at zero without a diagnostic** (GA-SAFE-02, P0 for the fold, P1 for the diagnostic) — By spec (`TYPE_SYSTEM` §11.5: "A plain `global` that cannot fold still starts at zero") and with no diagnostic, two cases lay down zero bytes or null handles:
  - A global aggregate initialized from a `const` aggregate, or containing one: `global g: i64[2] = Z;` reads 0 on x64, ARM64 and in carts. This is B-F9, and it is broader than `BACKLOG_2026-12-01` §3.3 records.
  - A global with a non-constant initializer (`global N: i64 = seven();`).

  First stage: fold const aggregates in `write_aggregate_init` (`globals.hpp:294-324`) and edit `TYPE_SYSTEM` §11.5 (line ~478) and §12 (lines 662-664); a specified-behaviour change with negligible risk. Second stage (P1): diagnose a non-foldable initializer as a warning by default (an error under `--strict-globals`), flipping the default only after an in-tree audit and user approval. Later, add a synthesized `__init_globals`, which the self-hosted compiler already has. **Dependency:** none. **Status:** TODO.
- **Deep constness for `const` aggregates** (GA-SAFE-01, P0, spec change) — `const T: i64[3]` can be changed with `T[0]=50`, and so can const struct fields (probes p51, p52, p56, p57, p58). Shallow constness is documented (`sema.cpp:4991-5002`: "Constness is shallow binding constness"), so this edits `TYPE_SYSTEM` §11.5. Walk Field/Index chains back to the root `const` binding, and add a sema-only read-only slice `const T[]` so `const_arr[..]` cannot reach a mutable `T[]` parameter. **Compat:** do an in-tree sweep first; error by default after it, with a warning under `--strict-const` during it. **Dependency:** none. **Status:** DONE (fix/p0-batch-2-safety): direct writes through a const chain are errors; the `C[..]` hole is closed by an interprocedural written-params check (error when a callee provably writes, warning when it cannot be ruled out) instead of a `const T[]` type, so read-only helpers keep working; the in-tree sweep found 0 const views, so no `--strict-const` transition was needed (`TYPE_SYSTEM` §11.5).
- **Writes through non-`mut` `let` aggregates** (GA-SAFE-10, decision) — `let p: P; p.x = 57` is accepted. The tree has 186 `let x: T[N]` declarations without `mut` against 134 with it, so making `let` aggregates deep-immutable has a large blast radius; a default warning would likely flood existing carts. Not queued until the user decides; measure the in-tree hit count and provide an automated `let` -> `let mut` fix first. **Dependency:** a user decision. **Status:** TODO (needs decision).
- **Shared extension `HandleTable`** (GA-SAFE-03, P0) — One table for the string, array, map, sync, thread and coroutine stores, providing:
  - per-context byte and handle quotas. A script with no permissions reached 5.2 GB RSS through string doubling (analyst-measured, not re-run).
  - a recoverable `TrapReason::OutOfMemory` in place of the silent null handle a failed allocation returns today.
  - generation-tagged handles (ATTACK_SURFACE F-4: a freed atomic aliases the next one).
  - copy-out or under-lock accessors in place of raw `slot()`/`get_bytes()` pointers (F-5/H4).

  `--mem-limit` exposes the quota on the CLI. **Dependency:** none. **Status:** DONE (fix/p0-batch-2-safety): generation-tagged `HandleTable<T>` for every store, per-context quotas (256 MiB, 2^22 handles; measured in `SAFETY_AND_SANDBOX.md` 5b), `TrapReason::OutOfMemory` (interpreter: at the native call; JIT: at the next budget check), `--mem-limit`, the RSS failsafe wired into store growth. Reclaiming handles (GA-RT-01) is still TODO.
- **Const-view tracking gaps** (GA-SAFE-11, P2; follow-up of GA-SAFE-01) — A `C[..]` view that reaches a by-value lambda capture, comes back from a call (`id(C[..])`), is written through a local aggregate that holds it (only the struct/array literal warns), or sits in a name declared twice in one fn is not tracked: the write is silent. Extend the const-view taint with call-result provenance and lambda capture. **Dependency:** none. **Status:** TODO.
- **Store quota follow-ups** (GA-SAFE-12, P2; follow-up of GA-SAFE-03) — `ember_bundle` has no `--mem-limit`; `ember live` restarts the quota every tick; the engine keyed safe-call `OutOfMemory` path is compiled but never executed by a test; the GC heap (`new Node` lists) has no per-context quota and runs to the 2 GiB RSS failsafe; `demo/game` leaks about 73 handles per tick and traps `OutOfMemory` after about 48,000 ticks at the default quota (see GA-RT-01). **Dependency:** GA-RT-01 for the last. **Status:** TODO.
- **Deterministic float→int `as`** (GA-LANG-02, P1) — For NaN and out-of-range values, x64 (`cvttsd2si`) gives INT64_MIN (and `1e30 as i32` gives 0), while ARM64 saturated with NaN→0 and the interpreter only partly did (it returned `-1` for `1e30 as i64`, a bug found while fixing this; an earlier version of this entry wrongly said it already saturated). Pocket carts were deterministic only because every Pocket target runs the interpreter; the divergence matters for the GA-IOS-02 interpreter-versus-JIT parity gate, which this must precede. Specify saturating semantics clamped to the target width, replacing `TYPE_SYSTEM.md:209-213` (or point its "checked in debug" promise at GA-SAFE-05), add an x64 fixup, and test the same values on every backend. **Dependency:** none. **Status:** C++ backends and folders DONE on `fix/p0-correctness-batch-2` (saturating at the target width on x64, ARM64, the interpreter, the tree-walker and every folder, one shared `src/num_convert.hpp`; `TYPE_SYSTEM.md` §6 rewritten; `tests/lang/valid_math_f2i_*` via the `math_semantics_matrix` ctest). The `self_hosted/codegen.ember` mirror remains.
- **Split the permission bit** (GA-SAFE-04, P1) — One `PERM_FFI` bit: printing needs the same grant as `make_executable`/`call_raw`, and hello-world needs a full grant. `--allow-io` is a documented exact alias of `--ffi` (`README.md:202-204`), so no privilege is gained without an operator grant; this is least-privilege hardening plus first-run UX, paired with GA-DOCS-01. Introduce `PERM_CONSOLE` (granted by default in `ember run/test/live`), `PERM_FS_READ`/`WRITE`, `PERM_PROCESS`, `PERM_NATIVE_CODE` and `PERM_THREAD`. `PERM_FFI` stays as an all-of alias, and the `--ffi` help text is fixed now. **Compat:** `--ffi` keeps its full meaning; `--allow-io` narrows to console plus FS and native code needs `--allow-native-code`, after a one-release deprecation warning when a script reaches a native-code native under `--allow-io`. Embedders keep secure-by-default. **Dependency:** none. **Status:** TODO.
- **`ssa` pass VReg range and `sccp` guard regression** (GA-COMP-01/02, P1; they fail closed with a compile error, and they gate `-O2`) — Both are pre-existing on master and still present on the loop-opt branch:
  - `--passes ssa` fails on `self_hosted/codegen.ember` `cg_eval_callexpr_core` ("VReg out of range"), the same class of bug as cc1fb5a's LSR fix.
  - `--passes forward,copyprop,sccp` rejects `valid_fix3_passes_guard_copied_handle.ember`, a CallTargetGuard regression of R3-1.

  Pin both under the full pipeline. **Dependency:** none; natural follow-ups to `feat/thinir-loop-opts-linux-bench`. **Status:** TODO.
- **Checked arithmetic mode and integer semantics** (GA-SAFE-05, P1) — The specs promise "checked overflow in debug", but no such mode exists. Add `--checked` / `CodeGenCtx::checked_arith` / `@checked` with `TrapReason::IntegerOverflow`, defaulting on in `ember test` and IDE dev runs; release builds keep wrapping. Define narrow `MIN/-1` (trap, as i64 already does) and shift-count masking, and add a distinct `DivOverflow` trap reason. **Dependency:** none. **Status:** DONE on `fix/p0-correctness-batch-2` except `@checked` and debug-by-default for `ember test`/IDE (decided: OFF by default). Shipped: `--debug` / `CodeGenCtx::checked_arith` / `SemaLimits::checked_arith`, `TrapReason::IntegerOverflow` (guard op `IntOverflowCheck`) and `DivOverflow`, narrow and i64 `MIN/-1` and `MIN%-1` trap `DivOverflow`, `.em` header flag bit 1. Shift-count masking is documented (count mod 64, unchanged), not changed.
- **Byte-based stack limit (TC43)** (GA-SAFE-06, P1) — Add `context_t::stack_limit` and a check in every prologue, then relax the depth clamp, which cuts recursion to 2-5 calls on 512 KiB threads: DAW audio threads and iOS secondary threads. **Dependency:** none. **Status:** TODO.
- **Signed IR modules and an IR provenance verifier (D1)** (GA-SAFE-07, P1) — Add an Ed25519 block to `.em` v5/v6, reusing the console's RFC 8032 code and keyring. Add a typed verifier covering frame, globals and slice provenance, displacement bounds, and BoundsCheck dominance for IndexAddr/MakeSlice. Run it at load and after passes. This is the prerequisite for distributing precompiled modules (Market, iOS). **Dependency:** none. **Status:** TODO.
- **Secure-by-default embedding facade** (GA-EMBED-01, P1) — An `ember::Engine` / `Module` facade that owns the trap stub, checkpoint, allowlist, globals layout and lifecycle, and returns `CallResult{ok,trapped,value,trap_loc}` on every JIT target. It replaces the roughly 150-line recipe that at least 9 hosts copy today. As part of it, make a missing indirect-call allowlist (D8) an error unless the host opts in explicitly. **Compat:** the low-level API stays; `CodeGenCtx{}` defaults change only behind a deprecation window. **Dependency:** none. **Status:** TODO.
- **Reclaim string, array and map handles** (GA-RT-01, P1) — The stores only grow: one f-string per frame in `ember run --tick`, `live`, bundles or game hosts leaks about 170 B per string forever (533 MB after 3000 ticks). Make handles GC-traced or scope-released. Stop allocating a new handle for every string-literal evaluation, and replace the process-wide store mutex. **Dependency:** GA-SAFE-03. **Status:** TODO.
- **Audit-backlog ledger** (GA-SAFE-09, P1) — Neither ROADMAP nor TODO references any `BACKLOG_2026-12-01` ID. Open items: D1, D8, TC43, RV18, B-F9, B-F10, B-P9, F-4, F-5, F-6, M1, H5/B-R7. Keep a closure ledger in `docs/audit/` (ID → fixing commit → regression test), mark B-F8 closed (it no longer reproduces), and re-verify OPT C1/C2/C4-C10 against the current `ext_opt.cpp`. **Dependency:** none. **Status:** TODO.
- **Hardening leftovers** (GA-SAFE-08, P2) — Four items:
  - RV18: clear `xmm0..3` in the six x86 raw, keyed and re-entry thunks.
  - M1: reject source-level calls to `__ember_*` natives (`__ember_gc_alloc_env` leaks heap addresses).
  - B-R7: `thread_quiesce()`, with `thread_reset` joining instead of detaching.
  - add a threads guide page on legacy-worker serialization.

  **Dependency:** none. **Status:** TODO.
- **GC-box view use-after-free** (batch-3 review finding, P0/P1) — A view of GC-box contents outlives its box: `let v = (*p)[..]` (and the new sub-slice `(*p)[a..b]`) stays usable after `delete p` or `p = null` plus `gc_collect()` and reads reused memory (`design/probes/p17_gc_delete_view.ember` returns 99). It predates batch 3; the sub-slice form inherits it. See `docs/planning/plan_TYPED_CONTAINERS.md` section 1.3 (probes p16/p17). **Dependency:** none. **Status:** DONE (`fix/gc-box-view-uaf`): rejected in sema, not rooted (`delete` frees at once, so rooting could not cover p17). A view of a fixed array or bounded list whose storage is inside a GC object is an error (deref, field through `*S`, element, ternary arm; see `docs/spec/TYPE_SYSTEM.md` section 4); a bounded `x[..n][i]` and `pop(*q)` stay allowed (the plain `x[..][i]` and `pop(L)[..]` on GC storage are rejected: review fixes GCV-1/2), a view of an element reached through such an indexed view (`p.rows[..2][1][..]`) is rejected too (review fix GCV-5), and views of slices are never rejected. Fixtures `sema_invalid_gc_view_*`, `valid_gc_view_*`, `runtime_trap_gc_forin_*`. Follow-ups: (1) lift the rejection by rooting a view's box, or by a GC-aware view type, when GC-owned containers (typed-containers phase 5) need it; (2) the Win64 tree-walker does not root the base of a GC access across a collecting index/RHS (`g.a[f()]`, `g.parts[f()]`, `g.n += f()` read or write a reused block); DONE (`fix/tw-gc-base-rooting`): `valid_gc_index_call_collect` is now in `tests/lang/` (ctests `ember_passes_gc_index_call_collect_*`, `tw_gc_rooting`); (3) the interpreter drops the length of `h.s = ga[..]` through a GC struct (TODO.md); DONE (`fix/thinir-gc-crashes`).
- **Win64 tree-walker: root the base of a GC access across a collecting index/RHS** (P0 safety, GC-view review finding GCV-3) — The tree-walker (`src/codegen.cpp` `emit_place_impl` and the compound-assign paths) keeps the base of a GC access as an interior address on the native stack, which the precise collector does not scan, so `g.a[f()]`, `g.parts[f()]` and `g.n += f()` read or write a reused block when `f` drops the last reference and collects (Linux `--backend tw` harness; confirm on Windows). Fix: root the base `*T` in a GC frame slot for the statement, as `thin_lower` does, then move `tests/ir_only/valid_gc_index_call_collect.ember` back to `tests/lang/`. **Dependency:** none. **Status:** DONE (`fix/tw-gc-base-rooting`): Root `*T` owners and parked GC values in statement-scoped `__gcroot$` frame slots (registered in the same `GcFrameMap` as `__newobj$`; only when `use_gc_env` and a sub-expression can collect: `expr_may_collect`). Class A (owner of a held place): fixed-array/slice index, `ViewExpr` lo/hi and compound assign/`++`/`--` root the deref/`*S`-field owner. Class B (parked GC value): call operands and lambda env words stashed across later collecting operands, struct-arg GC words, pooled-temp reuse, the stored value of a plain assign whose target collects, a return value across defers, and the `==` lhs across a collecting rhs. Slots are zeroed at statement end, before returns and at function entry (an out-of-line zeroing stub), matching `thin_lower` `stmt_gc_temps`. GC-off code is byte-identical. Fixtures `tests/lang/valid_gc_root_*` (index_view, compound, values, lambda_env) and the moved `valid_gc_index_call_collect`; the `tw_gc_rooting` ctest runs them on the tree-walker (Linux `math_matrix_runner --backend tw`), the interpreter and the JIT; Windows CI runs them through the tree-walker. Follow-ups found by the audit and review, queued in TODO.md: (1) DONE (`fix/delete-eval-once`): `delete` evaluated its operand twice on both backends and with a collecting index freed a reused box; both backends now evaluate it once, read the pointer, null the place, then free it. (2) DONE (`fix/delete-eval-once`, generalised on `fix/thinir-gc-crashes`), pre-existing `--passes ssa` host SIGSEGV (the same promotion bug as the `delete` global no-op): ssa promoted the durable copy of a call result whose GC-rooted home the lowering clears after its last use (names do not matter, only frame layout); `opt_ssa.cpp` `find_promotable_slots` now refuses to promote a slot copied from a value whose home another instruction writes (the forward/copyprop rule); `gc_root_homed` plus the general producer-home rule; fixtures `valid_fix_ssa_sibling_gc_struct_locals`, `valid_gc_root_ssa_call_result_copy`, `gc_root_ssa_copy_*` ctests and a hand-built-IR check in `passes_fix_regression_test`. (3) DONE (`fix/thinir-gc-crashes`), pre-existing interpreter SIGBUS/SIGSEGV with `licm` before `gvn`: licm hoisted the lowering's root-clear zeros, gvn merged them into one value, and the interpreter's plain-i64 `StoreFrame` re-homed that shared value at the first rooted slot it was stored to; the adoption is removed (a StoreFrame never re-homes its source); fixture `valid_gc_root_licm_gvn_forin` and an `interp-lg` config in `tw_gc_rooting`. (4) Minor: the entry-zero stub still runs for param-only frame maps (about 3% on a call-heavy loop; skip param home slots), `release_temp` and `__newobj$` leave stale pointers in rooted slots (false retention), the AssignExpr write barrier passes the interior address as the owner (harmless for the non-generational collector), `expr_may_collect` treats every native as collecting (add a per-native no-GC flag), and the Linux `math_matrix_runner --backend tw` harness has no context register (no try/catch) and no coroutine/thread natives. Fixed on this branch: ThinIR `acquire_value_temp` now roots a reused pooled temp's GC words (`valid_gc_root_pooled_value_temp`), and a function with an empty frame map no longer pays the entry-zero stub jumps. (5) Nit: ThinIR field-place `delete p.nx;` costs 56 frame bytes per statement against 40 before the eval-once fix (a function with about 2500 of them hits the 131072-byte frame limit); skip the durable address slot when the place cannot collect (TODO.md). Follow-ups from the ssa/interp crash fixes (also in TODO.md): (a) DONE (`fix/gc-root-arg-snapshot`): `thin_lower` snapshots an already-evaluated rooted `*T`/lambda operand into a rooted `__argsnap$` temp when a later operand assigns the variable, and ARM64 `plan_frame` adopts x64's `overlaps_gc_root` rule, so every backend is left-to-right like the tree-walker (was: ARM64 gives GC-root-homed values an unrooted private home (`thin_emit_arm64.cpp` ~1616-1620) while x64 excludes them (`thin_emit.cpp:1506`); pick one rule and pin it; this is a cross-backend wrong result (P1): `two(p, (p = mk(5)))` with a rooted `*Box` local `p` gives 60 on the x64 JIT and the interpreter but 40 on the tree-walker and the ARM64 JIT (left-to-right), and for a lambda argument reassigned by a later argument (`take2(f, (f = mkl(mk(5))))`) x64 and the interpreter give 60 against 40 on the tree-walker, while the ARM64 JIT splits the pair (new body, old env: a wrong result, or a host SIGSEGV when the two capture layouts differ), so ARM64 is not the reference for lambdas (P1, host crash on ARM64; TODO.md has the repros). (b) DONE (`fix/gc-root-arg-snapshot`): the adoption was dead (0 of 8456) and is removed; `forward` is now pair-aware (was: the interpreter's lambda-pair `StoreFrame` adoption (`thin_interp.cpp` ~1233-1239) has the same re-homing shape; no failing probe yet, audit it under licm/gvn). (c) DONE (`fix/thinir-gc-crashes`): the interpreter's plain-word `LoadFrame` `gc_root_slot(off + 8)` test took any word next to an unrelated root for a lambda slot word and tracked the live slot (observable: `let p = mk(7); let mut y = 3; y + (y = 5)` gave 107 not 87, and the root cause of the `h.s = ga[..]` bug and of an ssa-only 251 vs 37); a plain word is now homed at its slot only when the slot is itself a root; fixtures `valid_gc_root_plain_word_after_ptr`, `valid_gc_root_copybytes_field_snapshot`. Also DONE: the registered `cse` pass kept a representative past the clear of its GC-rooted home (`valid_gc_root_cse_home_clear`; `writes_value_home` guard; open gap (e) below), and `ssa`'s producer-home rule now treats a struct-return destination as written from its base up. (d) The tw harness has no budget check, so fuzz programs that hit the budget give 124 there (see item (e) of the tree-walker follow-ups). (e) Hand-built IR only, no source-level case found: `cse` checks the home write only before a merge (a duplicate defined before the clear is still merged and `replace_uses` renames later uses past it), and `gvn` has no producer-home check; add the forward scan to both and the IR blocks to `passes_fix_regression_test` (TODO.md). (f) `cse`/`gvn` pair-awareness and producer-home checks (hand-built IR); (g) skip the operand-snapshot analysis when no operand assigns; (h) audit ARM64 `adopt_home_if_unhomed`; (i) port the `EMBER_CHECK_ROOTHOME` invariant into a CFG-aware debug verifier (all in TODO.md).
- **Interpreter drops the length of `h.s = ga[..]` through a GC struct** — With `struct H { s: i64[]; }`, `let h = new H {}; h.s = ga[..];` (ga a global array) gives `h.s.len == 0` in the ThinIR interpreter (x64 JIT gives 4); via a local it works. Found by `valid_gc_view_slices_in_gc_objects`. Fix in `src/thin_lower.cpp` or `src/thin_interp.cpp` and check ARM64. **Dependency:** none. **Status:** DONE (`fix/thinir-gc-crashes`): the interpreter's plain-word `LoadFrame` of a len word next to an unrelated root (`gc_root_slot(off + 8)` hit h's root) erased the pair's value-table word, so `read_slice_vreg` read len 0; the erase is removed so a pair is read from its own definition. Fixture `valid_gc_root_slice_field_assign` and the `valid_gc_view_slices_in_gc_objects` workaround dropped; ARM64 was already correct.
- **`delete` of a global `*T` is a no-op under `--passes ssa`** — `global g: *Box; g = new Box(); h = g; g.x = 7; delete g; return h.x;` traps (use-after-free, exit 70) with no passes but returns 7 once `ssa` runs, so a use-after-delete through an alias of a global is not caught (probes m14, m16, m17 in the GC-view review; the same with `ssa,constprop,forward,copyprop`). Find which SSA step drops the store/free of the global and keep it. **Dependency:** none. **Status:** DONE (`fix/delete-eval-once`): cause: `ssa` promoted the unrooted i64 `__delptr$` slot and forwarded a `LoadGlobal` whose GC-root home the lowering zeroes after its last use, so `delete` freed null. `find_promotable_slots` now refuses slots stored from a GC-root-homed value (`gc_root_homed`), and the lowering roots `__delptr$`. Fixtures `runtime_trap_gc_delete_global_alias`, `_global_callee`, `_field_alias` under `ssa`, `ssa,constprop,forward,copyprop` and the full spec. Follow-up DONE (`fix/gc-root-arg-snapshot`): ThinIR `p == (p = mk(2))` on a GC local was true (cli/interp 52, tw 42) because a root-homed LoadFrame had no snapshot; the `==`/`!=` lhs is now copied to a rooted `__argsnap$` temp when the rhs assigns it.

### C. Language — ease of use without new paradigms

- **Namespaced structs and enums** (GA-LANG-03, P1) — `let p: M::P`, `M::E::B` and even bare `P` inside `namespace M` all fail, although Namespaces is marked ✓ above. Parse qualified type names and resolve bare names to the namespace first, then to the top level. **Dependency:** none. **Status:** Merged 2026-12-17 (PR #37).
- **Slice length and sub-slicing** (GA-LANG-04, P1) — Add `len(x)` and `.len` on slices, fixed arrays (folded to a constant) and string literals; the self-hosted compiler already accepts both. Add `s[a..b]`, `s[a..]` and `s[..b]`, each checked once against the length and keeping the base's escape provenance, and make bounds-elim recognise `i < s.len`. **Dependency:** none. **Status:** Merged 2026-12-17 (PR #37).
- **Numeric literal fixes** (GA-LANG-05, P1) — `1.5e3` is rejected with a parse error: the exponent is not consumed after a fractional part because of the `!isfloat` guard at `lexer.cpp:298` (`1e3` works). Fix it. Add `0b` literals, `_` digit separators, a `'c'` char literal typed u8, and `\xNN` escapes, in both the C++ lexer and `self_hosted/lex.ember`. **Dependency:** none. **Status:** PARTIAL: `1.5e3` / `2.5E-3` / `6.02e+23` DONE on `fix/p0-correctness-batch-2` (C++ lexer); the `self_hosted/lex.ember` mirror, `0b`, `_` separators, `'c'` and `\xNN` remain.
- **Constant expressions adapt to narrow types** (GA-LANG-06, P1) — Today `let c: i32 = -1;`, `0 - 1` and `2 * 3` are rejected (B-F10). Fold integer constant expressions first, then fit-check them against the target type, with errors like "constant 300 does not fit u8". **Dependency:** none. **Status:** DONE 2026-12-23 on `feat/urgent-fixes`.
- **Exhaustive `match`/`switch` and richer patterns** (GA-LANG-07, P1, top of the P1 list) — Report missing typed-enum or bool variants when there is no `_` arm (a warning first; shipped); a new variant used to fall through silently and return the wrong result. Treat an exhaustive all-returning match as terminating; today it is rejected with "not all paths return". Add `A | B =>` and `lo..=hi =>` patterns. A match expression is an optional follow-up. **Dependency:** none. **Status:** stage 1 (the missing-variant warning) SHIPPED on `fix/p0-correctness-batch-2`; the exhaustive return analysis is DONE 2026-12-23 on `feat/urgent-fixes`; the `A | B` / range patterns remain TODO.
- **Language-level `assert`** (GA-LANG-08, P1) — `assert(cond[, "msg"])` traps with `TrapReason::AssertFailed` and reports file and line, the same way on the CLI, the console, WASM and bundles. Remove the WASM host's no-op `assert_eq_*` stubs, which currently make failing asserts pass silently. **Dependency:** none (GA-DIAG-04 for richer locations). **Status:** TODO.
- **Self-hosted and native accept one language** (GA-LANG-09, P1) — The self-hosted compiler accepts `let` reassignment and implicit fallthrough, and miscompiles struct `==` by comparing only the first field. Add reject fixtures, fix or reject struct `==`, and run `tests/lang` through the self-hosted preview in CI as a differential gate with an in-subset allowlist. **Dependency:** GA-LANG-01, GA-LANG-04. **Status:** TODO.
- **Fixed arrays by value** (GA-LANG-10, P2) — Allow `T[N]` parameters and returns through the struct hidden-pointer ABI, and allow array literals in struct-literal fields and call arguments. Today these are rejected (see `fixed-array` above at Tier 2), contradicting TYPE_SYSTEM §3. **Dependency:** none. **Status:** TODO.
- **Numeric conversion completeness** (GA-LANG-11, P2) — Add unsigned↔float casts on all backends; a checked `x as E` for typed enums; `f64_bits`/`f64_from_bits` and the f32 equivalents; and rejection of decimal literals above `i64::MAX`. **Dependency:** GA-LANG-02. **Status:** PARTIAL: unsigned↔float casts DONE on `fix/p0-correctness-batch-2` (x64, ARM64, interpreter, tree-walker, folders; single rounding, u64 ≥ 2^63); the rest remains.
- **One callable type for APIs** (GA-LANG-12, P2) — Make fn handles widen implicitly to lambdas (`{slot, env=null}`), and remove the whole-program pre-pass that silently upgrades `fn(..)` parameters to lambdas, which breaks unrelated call sites. **Dependency:** none. **Status:** TODO.
- **Tagged unions (payload enums)** (GA-LANG-13, P2) — `enum Shape { Circle { r: f32 }, Rect { w: f32, h: f32 }, Empty }`: a tag plus the largest payload, value-type, with payload fields reachable only through exhaustive `match` destructuring. There are no vtables and no inheritance. The non-goal text below now says a manual tag enum plus `match` is today's pattern. **Dependency:** GA-LANG-07. **Status:** TODO.
- **Typed built-in containers** (GA-LANG-14, P2) — Growable lists of any POD element (structs, floats, typed enums) and typed maps, as compiler-known types in the same category as `T[]`. User-defined generics stay a non-goal. **Spelling decided 2026-12-17: A1**, `T[..N]` bounded lists, `T[..]` growable lists and `map[K]V` maps, a closed set of compiler-known types (`docs/planning/plan_TYPED_CONTAINERS.md`). **Dependency:** none for phase 1 (bounded lists); GA-SAFE-03 for phases 2–3; GA-RT-01 for string keys. **Status:** phase 1 (bounded lists, `[v; N]`, zero-default globals, named-const sizes) done on `feat/typed-containers-phase1`, PR #41, merging after batch 2 (PR #39); follow-ups in TODO.md under GA-LANG-14; phases 2–3: design settled 2026-12-24 (`plan_TYPED_CONTAINERS.md` §4.2 to §4.14, commits and tests in §9); growable lists and maps built on `feat/growable-lists-maps` 2026-12-24 (open points in TODO.md). **String keys (`map[string]V`) built 2026-12-25 on `feat/map-string-keys` (plan `plan_MAP_STRING_KEYS.md`; GA-RT-01 was not needed: the map owns its letters, it never holds a string handle).** Cut: `map[K]string` values, a `string` handle as a key; due at landing: the web modules.
- **Typed errors** (GA-LANG-15, P3) — Allow throwing a typed-enum value and add `catch (e: ErrKind)` filtering; untyped `catch (e)` stays. **Dependency:** GA-LANG-01; GA-LANG-13 for payload errors. **Status:** TODO.
- **Small conveniences** (GA-LANG-16, P3) — Range `for (i in a..b)`, struct field defaults, f-string format specifiers (`{x:.2}`, `{x:x}`, `{x:>8}`), enum variant names in f-strings, and a decision on parameter mutability. **Dependency:** none. **Status:** item 0 (`[v; N]` repeat literals and zero-default globals) done in typed containers phase 1 (PR #41); the rest TODO.
- **Opt-in C-compatible struct layout** (GA-LANG-17, P3) — `@layout(c)`: natural alignment and padding; packed stays the default. Structs are tightly packed today, so an i64 after a u8 sits at offset 1. **Dependency:** struct annotations. **Status:** TODO.
- **Win64 tree-walker CI run for `len`, sub-slice and namespaced-type fixtures** (batch-3 follow-up, P1) — Only Windows CI executes tree-walker calls, globals and SEH trap reporting; batch 3 was verified locally by emit-only plus `ms_abi` leaf execution. Wire typed `globals_offsets` into `tw_emit_only` so the global-array sub-slice fixtures are covered too. **Dependency:** a Windows CI run. **Status:** TODO.
- **bounds-elim for `i < s.len` loops and sub-slice checks** (batch-3 follow-up, P2) — Prove `0 <= a <= b <= len` and `i < s.len` loop indexing from the shared counted-loop range analysis, fold named-const bounds (`a[N-3..N]`) as exact, and give `prepass_path_type` the interned slice type for a view of a fixed array. Benchmark-gated like the other loop passes. **Dependency:** none. **Status:** TODO.
- **Namespace follow-ups** (batch-3 follow-up, P3) — A `::P` spelling for a top-level type shadowed by a same-named namespace type, nested namespaces (`A::B::P`), the f-string sub-parser discarding a lambda's synthetic fn (pre-existing), and an audit of `lower_constexpr_calls_stmt` for the guard/struct-pattern/try/throw cases Pass 1.7 now covers. **Dependency:** none. **Status:** TODO.
- **`len` shadow rule scope-aware, slice `.len` in `constexpr fn`** (batch-3 follow-up, P3) — The shadow rule is function-wide (one `let len = <callable>` disables the builtin for the whole fn, and a lambda body is disabled if any fn has one); make it block-scoped, and fold a slice `.len` inside a `constexpr fn` instead of leaving a runtime call. **Dependency:** none. **Status:** TODO.
- **Batch-3 test hygiene** (batch-3 follow-up, P3) — Register `test_retain_slice` in `ember_cli` so `sema_invalid_local_slice_native_retain.ember` (and a sub-slice twin) test the C3 retain rule end to end; the const flip landed with batch 2 (`sema_invalid_subslice_const_interplay.ember`); relabel the `thin_interp_test` `[39]` message ("ns types" also prints for the len fixtures). (The `test_imports` recursive cleanup was replaced by per-file removal.) **Dependency:** none. **Status:** TODO (the const flip is done).
- **Fn handles to namespaced functions** (batch-3 review finding, P2) — `&M::f` from outside gives `cannot resolve module 'M'`, and `&f` inside `namespace M` gives `not a script function`. Predates batch 3. **Dependency:** none. **Status:** TODO.
- **`x.len()` with a user `fn len`** (batch-3 review finding, P3) — `s.len()` gives `function 'len' expects 1 args, got 0` while the docs present it as a spelling of `len(x)`: either call the user fn with the receiver or document that only `len(x)` is taken over. **Dependency:** none. **Status:** TODO.
- **Typed-enum gaps** (batch-3 review finding, P2) — `sizeof(E)`, int-to-enum casts and `static_assert(E::B as i64 == 2)` are rejected for top-level and namespaced enums alike. Decide with GA-LANG-11's checked `x as E`. **Dependency:** GA-LANG-11. **Status:** TODO.

### D. Diagnostics and tooling

- **Import-aware positions everywhere** (GA-DIAG-01, P1) — After `import`, diagnostics report shifted lines and no file name, because `import.cpp` inlines text without a line map. Port the web IDE's segment map and print `path:line:col` in every native tool. **Dependency:** none. **Status:** Implemented on branch feat/lang-ergonomics-batch-3 (awaiting merge).
- **Unified diagnostics** (GA-DIAG-02, P1) — One renderer printing `path:line:col: error[E0301]: msg` with a caret excerpt, plus `--diagnostics=human|json|tsv` and stable codes for `// expect-error:`. Today there are four or more formats and no columns. **Dependency:** GA-DIAG-01. **Status:** TODO.
- **Fewer cascades, better hints** (GA-DIAG-03, P1) — A poison type to stop errors cascading from `void`. Did-you-mean for names, functions, fields and natives. Fix-its for `let mut`, PERM hints, C-style declarations and `if (x = 5)`. Clearer wording: "immutable binding" instead of "const variable", "literal 300 does not fit u8", and the full top-level keyword list. Acceptance: one unknown identifier produces exactly one diagnostic. **Dependency:** none. **Status:** PARTIAL (2026-12-24, `feat/lang-front`): poison type, one report per unknown name per function, did-you-mean for names / functions / natives / fields / structs, `as` / literal / `!= 0` hints, "N does not fit T (range; what to write)", `let mut` hint done; keyword list and `if (x = 5)` fix-its still open.
- **Runtime trap locations** (GA-DIAG-04, P1) — A per-function pc→(line, col) table from both emitters. Trap output should read `file:line:col in fn` and include operands (index/len, thrown value) plus a short frame-pointer backtrace. The interpreter already records the location. Expose it as `context_t::last_trap_loc`. **Dependency:** none. **Status:** Done on branch feat/debug-trap-locations (awaiting merge after PR #39); follow-ups in TODO.md: .em debug section, --debug crash handler, pipe/live/bundle, inlined frames, more operands.
- **CLI budget control** (GA-TOOL-01, P1) — Add `--budget N|unlimited` and `--max-depth N` to run, bench, test, live and pipe, plus a `// flags:` header. The trap message should say "raise with --budget". `ember bundle` records the budget so `run` and `bundle` agree; today a 30M-iteration loop traps after 13 ms under `run` but runs as a bundle. **Dependency:** none. **Status:** TODO.
- **`@test` discovery** (GA-TOOL-02, P1) — The false-green fix is GA-TOOL-12 (P0). Add `@test fn` discovery with named TAP output, and keep the filename conventions behind `--lang-suite`. **Dependency:** GA-LANG-08. **Status:** TODO.
- **Language server `ember lsp`** (GA-TOOL-03, P1) — On `ember_frontend`: diagnostics, hover, definition and references, completion, symbols and semantic tokens. `--profile cli|console|vst3` selects the native set. The VS Code extension, which only ships syntax highlighting today, spawns it. **Dependency:** GA-DIAG-01/02. **Status:** TODO.
- **Generated editor grammar** (GA-TOOL-04, P1) — The tmLanguage misses 9 lexer keywords (`namespace`, `try`, `catch`, `throw`, `yield`, `new`, `delete`, `null`, `static_assert`) and still lists `auto`. Generate the keyword list from `lexer.cpp`, add a CI drift check, and attach a `.vsix` to releases. **Dependency:** none. **Status:** TODO.
- **Generated native reference** (GA-TOOL-05, P1) — `ember natives --md|--json` dumps the live `NativeSig` tables with one-line docs. About 110 of 239 public natives are undocumented, including the Tier 0 string natives. Generate the guide API pages and IDE completion data from it, with a drift check. **Dependency:** none. **Status:** TODO.
- **Optimizer differential testing and per-function rollback** (GA-COMP-03, P1) — `ember test --passes|--profile|-O<n> -j N`, plus CTests comparing O0, O1 and the full pipeline across `tests/lang` and `self_hosted`. Add `CheckedRunOptions::on_invalid = rollback_function`: restore that function's IR and warn instead of failing the module. **Dependency:** none. **Status:** TODO.
- **Speed-only `-O` levels** (GA-COMP-04, P1) — Every production entry point compiles at -O0 today, and every named profile is an obfuscation recipe. Add `-O0|-O1|-O2` across the CLI, bundler, VST3 manifest and Engine API:
  - `-O1`: regalloc + constprop, copyprop, instcombine, dce, simplifycfg. It had 0 mismatches over 347 lang tests and gives about 21% on loops.
  - `-O2`: `-O1` + inline, forward, licm, gvn, sccp, lsr, bounds-elim, tco, and ssa once GA-COMP-01 is fixed.

  `-O1` becomes the default once rollback lands. **Compat:** `-O0` and every obfuscation profile are unchanged, and `--passes` still overrides. **Dependency:** GA-COMP-01/02/03. **Status:** TODO.
- **Obfuscation growth-ceiling floor (B-P9)** (GA-COMP-05, P1) — `--profile balanced` fails small valid programs, depending on the seed, at "21 > 20". Set a per-function floor of `max(initial*10, 256)`, keep pre-obfuscation IR for any function that hits the cap, and add a CI sweep of 3 seeds × 3 profiles. **Dependency:** none. **Status:** TODO.
- **Execution-differential fuzzing** (GA-COMP-06, P1) — A type-directed program generator, with the interpreter as the oracle, run against x64 and ARM64 (QEMU) across no passes, `--passes`, and the profiles × seeds, with automatic reduction. Add an independent verifier for every BoundsCheck that bounds-elim removes, in place of trust-by-pass-name (`ember_pass.cpp:360-367`). **Dependency:** GA-IOS-02. **Status:** TODO.
- **Warning tier** (GA-DIAG-05, P2) — `-W<name>`, `-Wno-<name>` and `-Werror`, with stable codes and `@allow(W…)`. Warnings: unused locals, params and imports; discarded non-void results; shadowing; read-before-assign; lossy constant `as`. Also make unreachable code after `return`/`throw` a warning; today it is a hard error. **Dependency:** GA-DIAG-02. **Status:** TODO.
- **Unknown annotations** (GA-DIAG-06, P2) — `@realtme` silently drops the `@realtime` contract. Add a registry of known annotations plus host-registered tags or a namespaced `@host.x` form, and report did-you-mean. **Compat:** warning first, error after a grace period. **Dependency:** none. **Status:** PARTIAL (2026-12-24, `feat/lang-front`): a name within a typo of a known annotation is an error with the nearest name and its line; a far-off name is a warning; the host-registered tag list and the `@host.x` form are still open.
- **Pass-author tooling** (GA-COMP-07, P2) — `ember passes`, showing name, kind, description and profile membership. Accept both `-` and `_` spellings. Move the branch's `--dump-ir` into `ember run`, and add `--print-after`, `--print-changed`, `--time-passes` and `--verify-each`. **Dependency:** the in-flight `--dump-ir`. **Status:** TODO.
- **CLI ergonomics** (GA-TOOL-06, P2) — `--version`, `ember help <cmd>`, did-you-mean for unknown commands, `ember check` (parse and sema only), strict numeric flag parsing, `run --print-result`, and installing as `ember` with an `ember_cli` alias. **Dependency:** GA-DIAG-02. **Status:** TODO.
- **`ember fmt`** (GA-TOOL-07, P2) — A trivia-preserving formatter with one fixed style and `--check`. It must be idempotent and keep the parse equivalent over `tests/lang` and all carts. **Dependency:** none. **Status:** TODO.
- **Project layout** (GA-TOOL-08, P2) — `--import-path` / `EMBER_PATH`, an ember-source `std/`, an optional `ember.toml` (entry, permissions, passes, paths), and `ember new --template script|cart|vst3|host`. **Dependency:** GA-TOOL-06. **Status:** TODO.
- **Native debugging and profiling** (GA-TOOL-09, P2) — `EMBER_PERF_MAP=1` for perf and samply, then the GDB/LLDB JIT interface with the line table, and `--trace-calls`. **Dependency:** GA-DIAG-04. **Status:** TODO.
- **Browser playground, tour and REPL** (GA-TOOL-10, P2) — A script mode on the existing WASM interpreter that shows print output and supports share links, hosting the doc-tested tour. `ember repl` comes later. **Dependency:** GA-DOCS-05. **Status:** TODO.
- **Self-hosted guards and bootstrap** (GA-TOOL-11, P2) — Emit budget, depth and division guards from `self_hosted/thin_ir.ember`, add narrow integer types, and add a tracked stage-2 bootstrap milestone: emberc compiles its own sources, with output matching the C++ build on the differential corpus. **Dependency:** GA-LANG-09. **Status:** TODO.
- **GA-DIAG-04: reuse `src/source_map.hpp` for debug-build trap `file:line:col`** (batch-3 follow-up, P1) — Map the debug-only pc-to-line table through `SourceMap` so a trapped import reports the original file, line and column. **Dependency:** batch 2's `--debug` mode. **Status:** done on branch feat/debug-trap-locations (awaiting merge after PR #39).
- **Remaining plain-`line N` diagnostic printers** (batch-3 follow-up, P3) — `demo/hotreload/hotreload_demo.cpp`, `src/hot_reload.hpp:135` and `src/keyed_hot_reload.cpp:533` (in-memory sources) and `ember_wasm`'s stdin path still print `line N`; convert if a file-based path appears. A `MAX_IMPORT_TOTAL_BYTES` failure in the root file has no failing-import position. Build and run `console/tests/import_diff_harness.cpp` with the web modules (the import text is byte-identical by construction). **Dependency:** none. **Status:** TODO.
- **Import-error wording** (batch-3 review finding, P3) — A missing import inside an imported file prints a relative importer path with an absolute target path and repeats the word (`import error: missinner.ember:3: import: cannot open '/abs/.../gone.ember'`). Use one path style and drop the doubled "import". **Dependency:** none. **Status:** TODO.

### E. Efficiency (runtime and compiler)

- **Loop header compare fusion and latch Move coalescing** (GA-PERF-01, P1) — The known remaining gap after `feat/thinir-loop-opts-linux-bench`: the not-not-lt double compare in the loop header and the latch Moves, with `loop_overhead` still about 6x g++ -O2. **Dependency:** that branch merged. **Status:** TODO.
- **Emitter instruction selection** (GA-PERF-02, P1) — After regalloc, x64 still routes binops through `push rax; …; pop rax` (`thin_emit.cpp:3769-3776`), emits `jcc`+`jmp` to the very next block, and puts trap stubs inline. Four changes, mirrored in `emit_arm64`:
  - register/imm operand selection.
  - Cmp+Branch fusion.
  - fallthrough block layout.
  - cold trap-stub tails.

  Gate: at most 12 instructions per `loop_overhead` iteration. (R1 and I1 above are marked SHIPPED for the IR and peephole levels; this is the emitter half.) **Dependency:** none. **Status:** TODO.
- **Wider register pools** (GA-PERF-03, P1) — Allocate caller-saved registers to intervals that cross no call: SysV `rsi`/`rdi`/`r8`/`r9`, ARM64 `x12-x15`. The SysV pool is 4 registers today, so loop accumulators spill. **Dependency:** GA-PERF-02 for the full benefit. **Status:** TODO.
- **Float register allocation** (GA-PERF-04, P1) — Floats are never allocated to registers (`regalloc.cpp:134`), so a one-pole DSP filter runs 7x slower than g++ and passes gain 0%. Add xmm/v-register pools and register-operand float ops, plus an `fdsp` bench path. **Dependency:** GA-PERF-02. **Status:** TODO.
- **Interpreter rewrite** (GA-PERF-05, P1, keystone) — Per-call `unordered_map` VReg state and its allocations take more than 60% of cart time, and ThinInstr is 232 B. Pre-decode each validated function once into compact 16-24 B instructions with dense slot indices, one reusable VM stack, computed-goto dispatch natively and switch dispatch on wasm, and cmp+branch superinstructions. ThinIR stays the verified source. Gate: at least 5x on microkernels, with frame hashes and unit counts byte-identical. **Dependency:** none. **Status:** DONE (pre-decoding 2026-12-17; operands read where they lie, call plans and fused instructions 2027-01-01, measured on the carts: `docs/planning/plan_INTERP_SPEED.md`).
- **Perf passes for console carts** (GA-PERF-06, P1) — Run one fixed, versioned perf pipeline in console `compile_inner` with per-function rollback; it cuts interpreter time 15-32%. Budget units are identical (charges are baked at lowering), and the pipeline version is recorded in cart metadata. **Dependency:** GA-COMP-03. **Status:** TODO.
- **Budget metering charges real copies only** (GA-PERF-07, P1) — `a[i]` is charged `sizeof(a)/8`, so 1000 reads of a `u8[4096]` use 54% of a cart's 1M-unit tick budget (the budget is 2M since 2026-12-22, so 27%). Charge aggregate copy cost only where a copy actually happens, in `thin_lower`, `codegen.cpp` and the interpreter together. **Compat:** trap points move, so re-baseline the unit goldens; frame hashes are unaffected. Document the change in the console guide. **Dependency:** none. **Status:** DONE 2026-12-23 on `feat/urgent-fixes`.
- **Guard cost** (GA-PERF-08, P2) — Keep the budget counter in a register inside a function, write arguments straight into ABI registers, and let callers pre-charge leaf callees. Gate: safety-on overhead ≤5% with identical unit totals. **Dependency:** GA-PERF-02/03. **Status:** TODO.
- **Code density** (GA-PERF-09, P2) — Use short immediate encodings at emit time; `movabs` everywhere is about 190 B of x64 per source line. Add a `ZeroFill` op (`rep stosq` / `stp xzr` loop) in place of unrolled zero-init, which turns a 32 KB local array into 57 KB of code. **Dependency:** overlaps GA-PERF-02. **Status:** TODO.
- **JIT code arena** (GA-PERF-10, P2) — Bump-allocate per module or hot-reload generation with one seal per arena, in place of one `mmap` per function, which uses 4.0x the memory on 16K pages (Apple Silicon and iOS dev builds). **Dependency:** none. **Status:** TODO.
- **ARM64 emitter quality gate** (GA-PERF-11, P2) — imm12 forms, no redundant bool normalization after `cset`, and an aarch64 `bench_codegen_paths` with a deterministic instruction-count mode under QEMU. Real-hardware timing on an R36S and an M-series machine. **Dependency:** GA-PERF-02, ARM64 branch merge. **Status:** TODO.
- **Benchmark gates and refreshed evidence** (GA-PERF-12, P2) — Deterministic CI gates (IR count, code bytes, dynamic instruction count), a nightly per-platform timing job, a fixed `constprop_fold` baseline, and new paths: fdsp, string literals, handle arrays, console tick, compile throughput. Refresh the "Codegen optimization" evidence table above, and record the commands and outputs for the analyst-measured figures in this section. **Dependency:** none. **Status:** TODO.
- **Compile throughput** (GA-COMP-08, P2) — The no-pass compile spends 47% in the allocator and 20% in `dynamic_cast`. Add Expr/Stmt kind tags, arena allocation, dense VReg vectors and bitsets in passes and regalloc, a module-level inline cache (today every caller re-lowers its callees), and cached dominators and loop info. Gate: no-pass compile at least 30% faster, and the full pipeline at most 2x no-pass. **Dependency:** none. **Status:** TODO.

### F. CI, embedding, platform reach, docs

- **Required Linux x64 CI job** (GA-CI-01, P1) — No CI job executes JIT-compiled code on Linux x64 (`emit-em` and `fuzz_compile` only compile): `sanitizer-linux` is frontend-only, and the `ci.yml` header still says the host "cannot run JIT code at all". The required job runs full `ctest` (same excludes as macOS), `ember_cli test tests/lang --trust-test-flags`, `run_lang_tests.sh`, and `optimization_validation`. It also switches `sanitizer-linux` to executing scripts (ASan, UBSan and LSan) and registers `thin_interp_test` on every host. **Dependency:** none. **Status:** TODO. **Follow-ups from the 2026-12-18 merge train (TODO.md):** a `--debug` lang-suite CI step with a `// release-only` header for the 15 release-wrap fixtures, and the GuardRails false positive on `Checker::warn` (rename to `sema_warn`). Under an emulator the per-test timeouts are now 3x native (at least 600 s), wall-clock asserts in tests scale by `EMBER_TEST_TIME_SCALE=10`, the advisory `linux-arm64-qemu` job limit is 120 min and `linux-arm64-bti` 90 min with a 3600 s lang-suite budget (`sema_fix`, `self_hosted_correctness` and `ember_test_cli` timed out, `sema_fix`'s 120 s rotation bound took 146 s, and the BTI lang suite reached fixture 982 at its 1500 s limit).
- **ThreadSanitizer job** (GA-CI-02, P1) — Over the thread, sync, coroutine, hot-reload, keyed and `ext_string` concurrency tests. **Dependency:** GA-CI-01. **Status:** TODO.
- **Port Windows-only harnesses** (GA-CI-03, P2) — The features already work on Linux; only the harnesses are Windows-only. Port `bundler_test`, `ember_cli_pipe_live`, `binding_abi` (SysV and AAPCS64 variants) and a POSIX W^X check (`/proc/self/maps`, `MAP_JIT`) to a portable spawn helper. **Dependency:** GA-CI-01. **Status:** TODO.
- **Type-deduced native binding** (GA-EMBED-03, P1) — A header-only `ember::bind<&fn>(builder, "name", perm)` that deduces the `NativeSig` from the C++ signature, so a declared signature cannot drift from the function. Designed in BINDING_API §7 but never built. This is a host-side C++ helper; it adds no templates to the language. **Dependency:** none. **Status:** TODO.
- **Embedder packaging** (GA-EMBED-04, P2) — Public headers under `include/ember/`, tests and examples built only when `PROJECT_IS_TOP_LEVEL`, `install(EXPORT)` + `emberConfig.cmake` + pkg-config, and per-platform SDK archives. **Dependency:** GA-EMBED-01/02. **Status:** TODO.
- **VST3 distribution** (GA-PLAT-04, P2) — Every release target sets `EMBER_BUILD_VST3=OFF`. Make `vst3-windows` required once it is green, ship `ember_vst3` and the example bundles in the Windows release, then add macOS (hardened runtime with `allow-jit`) and Linux VST3. **Dependency:** none. **Status:** TODO.
- **Module-level hot reload** (GA-RT-02, P3) — Move the console's keep/add/reset global migration (`console_runtime.cpp:428-490`) into a core `HotReloadDomain` module reload, and use it in `ember live` and VST3. Add POSIX non-blocking keypress handling to replace the `_kbhit` stubs. **Dependency:** none. **Status:** TODO.
- **MSVC / clang-cl** (GA-EMBED-05, P3) — Move the Win64 B1, keyed and re-entry thunks from GNU inline asm into an assembler file, as Linux and Darwin already do, and add a `windows-msvc` library CI build. **Dependency:** none. **Status:** TODO.
- **First-run path** (GA-DOCS-01, P1) — Fix hello world, which fails today (`print_*` needs `--ffi` and `print_str` does not exist), along with 13 of the 15 complete guide programs and two README `ember live` quickstarts. Rewrite getting-started around `ember run hello.ember` and add a CI doc-test that compiles and runs the guide and README snippets. **Dependency:** GA-SAFE-04. **Status:** TODO.
- **Guide and spec contradictions** (GA-DOCS-02, P1) — Six docs claims contradict the compiler:

  | Docs say | Compiler does |
  |---|---|
  | "switch falls through like C" (`50-gotchas.md:72`, `30-statements.md:101`) | implicit fallthrough is a compile error |
  | "explicit `as bool`" | rejected |
  | `3u`, `0xFFu8` | literal suffixes are a lex error |
  | `auto` is soft-deprecated | `auto` is removed |
  | unreachable code is not an error | it is |
  | overflow "traps in debug" | there is no debug mode |

  Also document deterministic zero-init of locals. **Dependency:** none. **Status:** TODO.
- **Stale-caveat sweep and doc lint** (GA-DOCS-03, P1) — Sweep these locations:
  - README: no Linux; "no interpreter"; "ARM64 has no regalloc"; `--passes` is a no-op.
  - code comments: `platform.hpp` "UNTESTED", `engine.cpp` F190, `safety.hpp:36`.
  - specs: `CODEGEN_SPEC_ARM64.md:567-571`, `MEMORY_AND_GC.md:97-101,366-368`, `COMPILER_PIPELINE.md:296,476-480,778`.
  - `WASM_PROGRESS.md:399-420` and `LINUX_HANDHELD.md` (`.sav` vs `.epsav`, "7 carts" vs 14).
  - the ROADMAP lines listed in the gap document §5.

  Add a lint gating guide `### native` headings against the registered natives and stale "UNTESTED / not yet on ARM64" phrases. **Dependency:** the ARM64 branch already fixes three of these. **Status:** TODO.
- **README refresh** (GA-DOCS-06, P1) — Quickstart for each OS, a platform matrix, links to Ember Pocket, the web IDE and the Market, a pass list generated from `ember passes`, and one version source (CMake, then `--version`, then README). Today it says "v1.2", "23 passes", and gives no Linux instructions. **Dependency:** GA-TOOL-06 for `--version`. **Status:** TODO.
- **Guide rewrite** (GA-DOCS-05, P1) — A doc-tested tour; a per-feature reference covering enums, lambdas, try/catch, namespaces, coroutines, import/link, new/delete, and threads; an "Embedding ember" guide built on the facade; and a cart-author path. Regenerate `ide_docs_data.js` and drop the staleness notices that have been there since July. **Dependency:** GA-TOOL-05, GA-DOCS-01. **Status:** TODO.
- **Normative language reference** (GA-DOCS-04, P2) — `docs/spec/LANGUAGE_REFERENCE.md` as the single grammar and semantics document, with a CTest that fails when a `lexer.cpp` keyword is undocumented. The current grammar omits `let mut`, `*T`, `new`, lambdas, try/catch, yield, namespace, f-strings and patterns. **Dependency:** none. **Status:** TODO.

### G. User decisions and work queue (2026-12-17)

The user decided the following on 2026-12-17. Where these differ from the proposals in sections B–F, these win.

- **Integer division follows C, with defined traps** (GA-SAFE-05):
  - `x/0` and `x%0` trap `DivByZero` at every width, as today.
  - Signed `MIN/-1` and `MIN%-1` trap a new `DivOverflow` at every signed width. Today i8, i16 and i32 wrap (and `MIN%-1` gives 0), while i64 traps but reports `DivByZero`.
  - Truncation toward zero and the remainder taking the dividend's sign are unchanged; both already match C99.
  - Every signed width traps because Ember has no implicit promotion (`TYPE_SYSTEM` §6), so each width stands where C's `int` does: C leaves `MIN/-1` undefined and x86 faults on it.
- **Debug mode** (`--debug`, GA-SAFE-05):
  - Signed `+ - *`, unary minus, `++`/`--` and `+= -= *=` trap a new `IntegerOverflow` when the result does not fit the declared width.
  - Unsigned arithmetic keeps defined wraparound, and release keeps two's-complement wrap.
  - It is off by default everywhere this batch, `ember test` included.
  - Debug mode is part of the module cache key and the `.em` format, so code compiled in one mode is never reused in the other.
- **Float→int `as` saturates on every backend, in both modes** (GA-LANG-02):
  - NaN becomes 0, out-of-range values clamp to the target type's range, and everything else truncates toward zero.
  - x64, ARM64, the interpreter, the Win64 tree-walker and every compile-time folder share one helper. The "checked in debug" text in `TYPE_SYSTEM` §6 is replaced.
- **Runtime trap locations are debug-only** (GA-DIAG-04): line tables and `file:line:col in fn` trap reports are produced only under `--debug`. Release builds stay trim, with no extra tables or code. Implemented: tables and capture calls exist only under --debug; release JIT and emit-em output verified byte-identical.
- **Typed built-in containers are approved** (GA-LANG-14; question 3 of the gap review): improve maps and arrays with typed keys and elements beyond `i64`, `u8` and `f32`.
  - The spelling must not read as user-defined generics, because the templates non-goal below still stands.
  - A design note with spelling options comes first, for the user to pick from. **Answered 2026-12-17: A1** (`T[..N]`, `T[..]`, `map[K]V`).
- **Still open:**
  - non-`mut` `let` aggregates (GA-SAFE-10);
  - Android (GA-POCKET-12);
  - the landscape `full` layout and the R36S border scale (GA-BORDER-02);
  - making `--strict-*` and `-O1` the defaults.

**Work queue, in order.** Each row is a `TODO.md` entry.

| # | Item | IDs | Status |
|---|---|---|---|
| 1 | P0 correctness batch 1: `throw` runs defers, const global initializers, `ember test` false greens | GA-LANG-01, GA-SAFE-02, GA-TOOL-12 | **merged** 2026-12-17 (PR #35, `89995f5`); Windows CI 224/224, including the tree-walker half |
| 2 | P0 correctness batch 2: debug mode with the overflow trap, C-consistent division, saturating float→int, deep `const` aggregates, the match missing-variant warning, store quotas with an OOM trap and generation-tagged handles, and `1.5e3` | GA-SAFE-05, GA-LANG-02, GA-SAFE-01, GA-LANG-07 (stage 1), GA-SAFE-03, GA-LANG-05 | done on `fix/p0-correctness-batch-2`, merged with master and verified on x64 and ARM64 QEMU; PR #39, awaiting the user's merge |
| 3 | Namespaced structs and enums; slice `len` and sub-slicing; import-aware error positions | GA-LANG-03, GA-LANG-04, GA-DIAG-01 | **merged** 2026-12-17 (PR #37, `d56ec53`) |
| 4 | Debug-mode runtime trap locations | GA-DIAG-04 | done on feat/debug-trap-locations (PR #39 merged); awaiting PR |
| 5 | Typed maps and growable arrays | GA-LANG-14 | spelling A1 chosen 2026-12-17; phase 1 (bounded lists `T[..N]`) done, PR #41, awaiting the user's merge after PR #39; lists and maps need GA-SAFE-03 (in batch 2); string keys done 2026-12-25 on `feat/map-string-keys` (GA-RT-01 not needed) |
| 6 | Split the permission bit, and fix the first-run path | GA-SAFE-04, GA-DOCS-01 | queued |
| 7 | Byte-based stack limit | GA-SAFE-06 | queued |
| 8 | Signed `.em` modules and a typed IR verifier | GA-SAFE-07 | queued |
| 9 | `ssa` VReg range and `sccp` guard pass failures | GA-COMP-01/02 | queued |
| 10 | Budget metering charges real copies only | GA-PERF-07 | done on `feat/urgent-fixes` |
| 11 | Interpreter rewrite (keystone for the web console, the handhelds and iOS) | GA-PERF-05 | done |
| 12 | ARM64 stack arguments (AAPCS64) | GA-PLAT-01 | done (`feat/arm64-stack-args`) |
| 13 | `--budget` and `--max-depth` CLI flags | GA-TOOL-01 | queued |
| 14 | Win64 tree-walker: root the base of a GC access across a collecting index/RHS (P0 safety; found by GC-view review GCV-3) | GCV-3 | done (`fix/tw-gc-base-rooting`); `docs/ROADMAP.md#L1206` |
| 15 | Ember Pocket carts on the native JIT (user decision 2026-12-20: "They NEED TO USE JIT"): Stages 0-1 merged (PR #70); Stage 2 (post-native budget and pending-trap checks, noexcept shims), the review follow-ups and Stage 5 (JIT default natively, trust-based backend choice, quarantine marker, PERF lines, backlog clamp) | `docs/planning/plan_CONSOLE_JIT.md` | done on `feat/console-jit-default`; open: the ANS13 device run, macos-arm64 CI, D1, Stage 4, Stage 6 (see the "Carts on the JIT" status in the ANS13 section) |

### H. Ember Pocket on Steam (App ID 1462950; requested 2026-12-17)

The user asked for three things: a Steam release, Steamworks swapped in for the Cart Market API at build time, and a release package with icons and everything else Steam needs. The full plan and Valve's requirements, with sources, are in [`docs/planning/plan_STEAM_RELEASE.md`](planning/plan_STEAM_RELEASE.md). In summary:

- **SDK handling:** the Steamworks SDK is never committed, because this repo is public and the SDK Access Agreement allows only local use plus shipping `redistributable_bin`. The build reads it from `EMBER_STEAMWORKS_SDK_DIR`. Our own `SteamPlatform` interface has a fake implementation so CI needs no SDK.
- **Build-time market swap:** `EMBER_MARKET_BACKEND=http|steam|none`.
  - Workshop carts: browse, subscribe, install, favourites and publish.
  - Steam leaderboards for `lb_*`, Steam Cloud Auto-Cloud for `.epsav`, rich presence.
  - **Decided (user, 2026-12-17):** the Steam build drops the HTTP market. That avoids the 3rd-party account disclosure and the "no outside content needed to launch" rule.
- **Prerequisites from Valve's Workshop rules:** Workshop items are executable scripts, so Valve asks for an escape-proof sandbox with no native access. The sandbox items GA-SAFE-03/04/06 become prerequisites. Workshop items are source-only until GA-SAFE-07.
- **Rendering:** the overlay needs a GPU swap chain. Build on the native GLES2 display pipeline, and test GLES2/EGL against desktop GL/GLX on Linux and the Deck.
- **Steam Deck:** landscape 1280x800 layout (tied to the GA-BORDER-02 landscape decision), Deck glyphs, floating keyboard, offline first run.
- **Release package:**
  - Depots: one shared content depot plus Windows x64, Linux x64 built in Steam Linux Runtime 4.0 (steamrt4), and a notarized macOS arm64 `.app` with Steam's entitlements plus `allow-jit`.
  - SteamPipe VDFs and a CI `steamcmd` upload to a beta branch; the default branch goes live by hand.
  - Our own crash reporting, and the icon and store-asset set at Valve's current sizes.
- **Store and launch:** content survey including the Generative AI disclosure, pricing, Coming Soon for at least 2 weeks, store review (3-5 business days) and build review, then a manual "Release App".

- **User decisions (2026-12-17):**
  - Players publish in-app: the upload goes through `ISteamUGC`, then the item's Workshop page opens in the Steam overlay to finish publishing.
  - Leaderboards show Steam names through the Steamworks API.
  - Windows and Linux (including the Steam Deck) at launch; macOS later.
  - Pricing is undecided.

| ID | Phase | Depends on | Status |
|---|---|---|---|
| GA-STEAM-01 | `EMBER_STEAM` build flavour and Steamworks lifecycle in `pocket_sdl`, overlay check | native display branch, GA-POCKET-01 | TODO |
| GA-STEAM-02 | `MarketBackend` interface, build-time `http\|steam\|none`, `fake_steam` CI tests | GA-POCKET-02 | TODO |
| GA-STEAM-03 | Workshop carts: publish in-app, then open the item's Workshop page in the overlay; source-only, file allowlist | STEAM-02, GA-SAFE-03/04/06 | TODO |
| GA-STEAM-04 | Steam leaderboards with Steam names (`m_steamIDUser` + `GetFriendPersonaName`, folded to the console font), rate-limit queue, Auto-Cloud saves, rich presence | STEAM-02, GA-POCKET-02 | TODO |
| GA-STEAM-05 | Steam Deck readiness | STEAM-01, GA-BORDER-02 decision | TODO |
| GA-STEAM-06 | Release package: Windows + Linux at launch (macOS later); depots, VDFs, CI upload, steamrt4, icons, crash reports | STEAM-01, GA-POCKET-03/04/05 | TODO |
| GA-STEAM-07 | Store page and launch | STEAM-06 | user-gated |

### I. New console cart: a vertical bounce-jumper (requested 2026-12-17)

The user asked for a game in the Doodle Jump style. It will be an **original** cart in that genre, with its own name, character, art and audio and no borrowed assets or names. Working title: **Updraft**, a cinder bouncing up a chimney flue, in the console's ember palette.

- **Core loop:**
  - The player bounces automatically on landing on a ledge and steers left and right with momentum. The screen wraps horizontally.
  - The camera only moves up. Falling below the screen ends the run.
  - Score is the maximum height reached plus pickups.
- **Variety by height:** fixed soot ledges, drifting ledges, ash ledges that crumble after one bounce, bellows springs, and draft vents (updraft columns). Hazards are cold drips and soot bats, and the A button flares upward to knock them out. Pickups are sparks, a short "gust" lift and a one-hit "kindled" shield.
- **Fairness:** the generator derives its largest vertical gap from the jump physics (apex height, with a margin), so the next standable ledge is always reachable, wrap included. A bot test proves this over many seeds.
- **Console integration:**
  - `lb_*` height leaderboard and a saved best height;
  - music-kit soundtrack and sound effects, the cart icon, and a launcher entry;
  - a multi-file cart directory bundled with `tools/bundle_carts.cjs`;
  - registered wherever carts are listed (CMake, the cart tests, the headless test and goldens, the docs pages);
  - rebuilt and restamped web modules.

| Phase | Work | Status |
|---|---|---|
| Plan | Design doc: physics constants, generator rules and reachability proof, difficulty curve, art and audio list | done (plan, critique and review kept with the branch notes) |
| Build | Cart under `console/carts/<name>/`, plus every cart-list registration | done: `console/carts/updraft/`, registered like Sunward (`18fa3c0`) |
| Prove | A bot plays fixed seeds to a target height with no unreachable ledge; headless goldens; the console gate | done: `updraft_test.cjs` (64-seed fairness proof, planted violations, bots to 950 m); see "Updraft: Chimney Climb" below for follow-ups |

## What will never be added (hard non-goals)

- **`goto`** - structured control only; complicates liveness, scope,
  and `defer` emission for no benefit over `break`/`continue`/`switch`.
- **C-preprocessor** - `define`/`ifdef`/`include`/`pragma`. Use
  `engine.define` + `const`/`constexpr` + modules.
- **OOP / polymorphism (classes, inheritance, vtables, interfaces,
  mixins, templates/monomorphization)** - ember is a **C-style procedural
  language**: structs + free functions, not classes/inheritance/vtables.
  This is a deliberate design decision (2026-07-11): the struct +
  free-function pattern is ergonomic for ember's embedded-scripting +
  game-modding use case, and OOP would bring managed-reference lifetime
  complexity (vtables, dynamic dispatch, single-inheritance object graphs)
  that the GC tier exists to serve for lambdas/coroutines, not for classes.
  `fn`-typed values (`&fn`) + the dispatch-table guard cover the indirect-
  call case; struct fields + free functions cover the data + behavior case.
  If a real workload needs polymorphic dispatch, a tagged-union + match
  pattern (a manual tag enum + struct + `match` today; payload enums are GA-LANG-13) is the C-style answer, not virtual methods.
- **Multiple inheritance / diamond** - subsumed by the OOP non-goal above;
  no inheritance at all, single or multiple.
- **Self-hosting is NOT a non-goal** — it is the long-term north star (see
  the Self-Hosting section above). This entry existed in an earlier roadmap
  revision and is corrected here: the compiler staying C++ forever is NOT
  the plan. **The first self-hosting milestone is reached (2026-07-11):**
  all four compiler stages (lexer + parser + sema + codegen) are ported to
  ember (`self_hosted/*.ember`), and `full_pipeline.ember` chains them into
  an end-to-end pipeline that compiles + EXECUTES ember source via the host
  `call_raw`/`make_executable` natives. The self-hosted compiler currently
  handles a subset of ember; expanding it to the full language is the
  ongoing work (step 7 of the path above).

## Platform support (current + TODO)

**Current:** Windows x64 + macOS Apple Silicon (ARM64) + Linux x86-64 (SysV AMD64) + Linux AArch64 (glibc). The JIT emits native
machine code — x86-64 (Win64 and Linux System V AMD64 calling conventions) and
AArch64 (Apple Clang + Ninja, AAPCS64). The tree-walker codegen is Win64-only;
the ThinIR backend serves all three targets (`emit_x64` Win64/SysV and `emit_arm64`). See
`docs/spec/CODEGEN_SPEC.md` (x86-64) + `docs/spec/CODEGEN_SPEC_ARM64.md` (ARM64).

**Feature x platform matrix (`GA-PLAT-03`):**

Audited against `CMakeLists.txt`, `.github/workflows/{ci,release,filter-plugin}.yml`,
`src/`, `extensions/`, `examples/`, `console/`, and `web/console/`.

Legend: `Yes` = implemented and exercised in CI; `Yes (QEMU)` = implemented and
exercised under `qemu-aarch64` (real-hardware icache / 16K-64K page checks still
pending); `Partial` = subset, arch-neutral code without platform CI/tests, or
missing packaging/runtime pieces (see footnotes); `No` = unsupported, stubbed
fail-closed, or excluded from the build.

| Feature | Linux x86-64 | Linux ARM64 | Windows x86-64 | macOS ARM64 | macOS x86-64 | Web / WASM | iOS (`EMBER_NO_JIT`) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| JIT | Yes [^1] | Yes (QEMU) [^2] | Yes [^3] | Yes [^4] | No [^5] | Partial [^6] | No [^7] |
| Tree-walker | No [^8] | No [^8] | Yes [^8] | No [^8] | No [^5] | No [^8] | No [^8] |
| Regalloc | Yes [^9] | Yes (QEMU) [^10] | Yes [^11] | Yes [^10] | No [^5] | No [^12] | No [^12] |
| Coroutines | Yes [^13] | Yes (QEMU) [^14] | Yes [^15] | Yes [^14] | No [^16] | No [^17] | No [^17] |
| Threads | Yes [^18] | Yes (QEMU) [^18] | Yes [^18] | Yes [^18] | No [^5] | No [^17] | No [^17] |
| Keyed dispatch | No [^19] | No [^19] | Yes [^19] | No [^19] | No [^19] | No [^19] | No [^19] |
| `@obf_keyed` | No [^20] | No [^20] | Yes [^20] | No [^20] | No [^5] | No [^20] | No [^20] |
| Polymorphic | Partial [^21] | Partial [^21] | Yes [^21] | Partial [^21] | No [^5] | Partial [^21] | Partial [^21] |
| `.em` v5 | Yes [^22] | Yes (QEMU) [^22] | Yes [^22] | Yes [^22] | No [^23] | No [^24] | No [^24] |
| Bundler | Yes [^25] | Yes (QEMU) [^25] | Yes [^25] | Partial [^25] | No [^5] | No [^26] | No [^26] |
| VST3 | Partial [^27] | No [^28] | Partial [^27] | Partial [^27] | No [^28] | No [^29] | No [^29] |
| Console | Yes [^30] | Yes (QEMU) [^30] | No [^31] | Partial [^32] | No [^31] | Yes [^33] | No [^34] |

Footnotes:

- [^1]: ThinIR `emit_x64` in SysV AMD64 mode (`src/dispatch_abi.hpp:239`, `src/thin_emit.cpp:226`), `mmap`/`mprotect` W^X (`src/platform.cpp:254`), `-fcf-protection=branch` (CET-IBT, `CMakeLists.txt:173`). Tested in `linux-x64` and `sanitizer-linux` CI; shipped in `release.yml`.
- [^2]: ThinIR `emit_arm64` AAPCS64 (`src/platform.cpp:263` calls `__builtin___clear_cache`). Exercised by required (non-advisory) `linux-arm64-qemu` and `linux-arm64-bti` CI jobs and `release.yml`; real-hardware icache and 16K/64K-page validation remain pending.
- [^3]: Win64 `emit_x64` plus tree-walker fallback, `VirtualAlloc`/`VirtualProtect` W^X (`src/platform.cpp:62`). Tested in `build-test` CI; shipped in `release.yml`.
- [^4]: ThinIR `emit_arm64` AAPCS64, `MAP_JIT` with `pthread_jit_write_protect_np` and `sys_icache_invalidate` (`src/platform.cpp:153`). Tested in `macos-arm64` and `sanitizer-macos` CI; shipped in `release.yml`.
- [^5]: Unsupported host: `kDefaultTargetArch` falls through to `X64_Win64` (`src/dispatch_abi.hpp:242`), `src/em_file.hpp:296` tags `cc=unsupported-win64-on-sysv;`, and no Darwin SysV thunks exist. `filter-plugin.yml` `macos-intel` is manual (`workflow_dispatch`) with `continue-on-error: true`.
- [^6]: No native JIT (`EMBER_WASM_INTERP` forces `EMBER_NO_JIT`, `CMakeLists.txt:58`). Browser console carts compile ThinIR to WebAssembly via `src/thin_emit_wasm.cpp` and `console/core/console_wasm.cpp`, falling back to `src/thin_interp.cpp`. `ember_wasm` CLI is interpreter-only, and wasm2js disables WASM carts (`EMBER_CONSOLE_NO_WASM_CARTS`).
- [^7]: `EMBER_TARGET_IOS` / `CMAKE_SYSTEM_NAME=iOS` forces `EMBER_NO_JIT` (`CMakeLists.txt:52-56`); `src/platform.cpp:10` and `src/jit_memory.cpp:14` stub executable memory. Interpreter-only target; no CI build yet (`GA-IOS-01`).
- [^8]: `src/codegen.cpp:7458` fails closed at runtime on ARM64 and Linux x86-64 (ThinIR-only); only Win64 x86-64 uses the tree-walker fallback (for `for-each`, `match`, `defer`, `@obf*`, or when the IR backend is disabled). WASM and iOS use `src/thin_interp.cpp` (plus `thin_emit_wasm.cpp` for browser console carts).
- [^9]: `src/regalloc.cpp:284` X64 pool excludes `rsi`/`rdi` on Linux SysV AMD64 because they are caller-saved argument registers, leaving `rbx`, `r12`, `r13`, `r15`.
- [^10]: `src/regalloc.cpp:73` AAPCS64 pool uses `x20..x24` (catch-saved) plus `x25..x28` (leaf-only when `!may_unwind`), avoiding `x19` (context register).
- [^11]: `src/regalloc.cpp:47` X64 pool uses `rbx`, `r12`, `r13`, `r15`, `rsi`, `rdi` (`r15` excluded in keyed mode; `rsi`/`rdi` dropped when `may_unwind`).
- [^12]: `src/thin_interp.cpp` executes over virtual frames and `src/thin_emit_wasm.cpp` emits WASM locals; `run_regalloc` is not used.
- [^13]: `src/linux_x64_ctx_switch.S` with `extensions/coroutine/ext_coroutine.cpp` and `mmap` guard-paged stacks (`CMakeLists.txt:530`).
- [^14]: Dual Mach-O/ELF `src/darwin_arm64_ctx_switch.S` (with `bti c` landing pads on Linux) and `extensions/coroutine/ext_coroutine.cpp` (`CMakeLists.txt:523`).
- [^15]: Win32 fibers (`CreateFiber`/`SwitchToFiber`) in `extensions/coroutine/ext_coroutine.cpp` (`CMakeLists.txt:521`); keyed mode rejects `coroutine_start` fail-closed.
- [^16]: `CMakeLists.txt:535` selects `extensions/coroutine/ext_coroutine_stub.cpp` (no Darwin x86-64 ctx-switch `.S`).
- [^17]: Excluded from the build when `EMBER_WASM_INTERP` is ON (`CMakeLists.txt:512`). Note: `CMakeLists.txt:512` does not gate on `EMBER_NO_JIT`, so iOS still compiles `ext_thread`/`ext_coroutine`, though `thin_interp.cpp` has no coroutine or thread execution support (`GA-IOS-02`).
- [^18]: `extensions/thread/ext_thread.cpp` (`std::thread`, per-thread `context_t`). `in_context_threads` runs on `build-test` (Windows) and `macos-arm64` (real Apple Silicon); `linux-arm64-qemu` skips it (`tools/ci/ci_coverage_exceptions.txt:12`).
- [^19]: Win64-only today: keyed asm thunks live in `src/engine.cpp:414-1390` (`r15` route word) and `EMBER_LOADER_KEYED_CALLS=1` only on `_WIN32` x86-64 without `EMBER_NO_JIT`/`EMBER_WASM_INTERP` (`src/em_loader.cpp:49-53`). Linux x86-64, ARM64, WASM, and `EMBER_NO_JIT` take fail-closed stubs (`src/engine.cpp:1391-1645`); `src/thin_emit_arm64.cpp:5643` rejects keyed cross-module calls. Note: `src/engine.cpp:414` excludes `__linux__` without excluding `__APPLE__`, though `EMBER_LOADER_KEYED_CALLS=0` on macOS.
- [^20]: `src/thin_lower.cpp:2365` marks `@obf_keyed` as `non_serializable` (no ThinOp representation), forcing tree-walker fallback, which fails closed on ThinIR-only targets. `emit_cpuid_gate()` (`src/codegen.cpp:3421`) uses x86 `CPUID.1:EAX`; `current_cpuid_signature()` returns 0 on non-x86.
- [^21]: The polymorphic IR transforms (`extensions/obf/ext_obf.cpp`, `src/polymorphic_options.cpp`, `src/seed_derivation.cpp`, `src/thin_ir_mutation.cpp`) are arch-neutral C++ with no platform `#if` guards and are wired into `ember_cli --profile` (`examples/ember_cli.cpp:90,102-103`). However, the `polymorphic_pass` and `polymorphic_cli` ctest harnesses are `WIN32`-only (`CMakeLists.txt:3061,3079`), so non-Windows targets lack automated test coverage here.
- [^22]: `src/em_writer.cpp:397` / `src/em_loader.cpp`. Linux x86-64 (`os=linux;cc=sysv-x64;code=x64-v2`), Linux ARM64 (`os=linux;cc=aapcs64;code=arm64-v1`), and macOS ARM64 (`os=darwin;cc=aapcs64;code=arm64-v1`) support all-IR v5; Windows x86-64 (`os=windows;cc=win64-x64;code=x64-v1`) also supports explicit `allow_raw_x86=true` mixed v5. Tested across `build-test`, `linux-x64`, `linux-arm64-qemu`, `macos-arm64`, and sanitizer CI jobs.
- [^23]: `src/em_file.hpp:296` emits `cc=unsupported-win64-on-sysv;` with no supported native loader/execution host.
- [^24]: `src/em_loader.cpp` still requires native re-emit + `alloc_executable` (stubbed under `EMBER_NO_JIT` / `EMBER_WASM_INTERP`); there is no interpreter `.em` v5 load path yet (`GA-IOS-04`). `src/em_file.hpp:280` already defines `os=ios;`.
- [^25]: `ember_bundle` + `ember_stub_main` (`CMakeLists.txt:1613-1636`) are built and packaged in `release.yml` on Linux x86-64, Linux ARM64, Windows x86-64, and macOS ARM64. `bundler_test` is `WIN32`-only (`CMakeLists.txt:1696`); `bundle_stack_overflow` and `ember_selfhost_preview` skip `APPLE` (`CMakeLists.txt:1645,1704`).
- [^26]: Excluded under `EMBER_WASM_INTERP` (`CMakeLists.txt:584`); `ember_stub_main` relies on `load_em_bytes` + executable memory, unavailable under `EMBER_NO_JIT`.
- [^27]: `examples/vst3_wrapper/CMakeLists.txt` builds self-contained with MIT-compatible `vst3_abi.hpp` (no external SDK required) and optionally with `-DEMBER_VST3_SDK_DIR=...`. Built in `linux-x64` (`EMBER_BUILD_VST3=ON` default), `vst3-windows` (skips `vst3_abi_validator` and `vst3_soak`), and `filter-plugin.yml` (Windows, macOS ARM64, Linux x86-64). `release.yml` currently sets `-DEMBER_BUILD_VST3=OFF` on all desktop release jobs (`GA-PLAT-04`).
- [^28]: Linux ARM64 CI and release pass `-DEMBER_BUILD_VST3=OFF`, and `examples/vst3_wrapper/CMakeLists.txt:94` hardcodes `Contents/x86_64-linux` for non-Windows/non-Apple targets. macOS x86-64 `filter-plugin.yml` job is manual `continue-on-error: true`.
- [^29]: Excluded under `EMBER_WASM_INTERP` (`CMakeLists.txt:584`); desktop VST3 bundles are not built for Web/WASM or iOS.
- [^30]: `ember_pocket_native` (SDL2 + OpenGL ES 2.0 display shaders) + `console_run` with native JIT (`console/core/console_jit.hpp:19`) and interpreter fallback. Tested in `linux-console` (plus `handheld-export` for the glibc 2.28 ArkOS/EmuELEC binary) and packaged in `release.yml`.
- [^31]: Excluded by `CMakeLists.txt:3494` (`EMBER_WASM_INTERP OR APPLE OR EMBER_POCKET_NATIVE_ON`) and `console/core/console_jit.hpp:19` (Windows tracked by `GA-POCKET-03`; macOS x86-64 unsupported).
- [^32]: `ember_console_core` + `console_run` with AArch64 JIT build and run in `macos-arm64` CI and `release.yml`; no `ember_pocket_native` `.app` bundle yet (`GA-POCKET-04`).
- [^33]: Shipped in `web/console/` (`ember_console.js` + `ember_console_js.js` wasm2js fallback) using the interpreter plus background `thin_emit_wasm.cpp` compilation (except wasm2js). Tested by `wasm`, `console-web-modules`, `console-docs-insert-fuzz`, `console-romis-castle`, and `page-checks` CI jobs.
- [^34]: No native iOS app build yet, and the web PWA is unvalidated on WebKit (`GA-IOS-03`).

**Shipped platform ports:**
- **Windows x64 (Win64)** — the original target. Tree-walker + ThinIR
  backends; Win64 ABI, shadow space, `r14 = context_t*`.
- **macOS ARM64 (Apple Silicon)** — ThinIR-only, AAPCS64, `MAP_JIT` W^X
  (`pthread_jit_write_protect_np` + mandatory `mprotect(PROT_READ|PROT_EXEC)`
  + `sys_icache_invalidate`, 16 KiB pages). Full CFG-aware linear-scan register
  allocation (`x20..x24` catch-saved + `x25..x28` leaf-only, plus hot loop-carried
  scalar frame-slot promotion); `x19 = context_t*`, never `x18`. Host thunks in
  `darwin_arm64_thunks.S`;
  coroutines via a hand-written AAPCS64 context switch
  (`darwin_arm64_ctx_switch.S`, no `ucontext`). Self-hosted codegen emits
  AArch64 via `cg_target`/`CG_TARGET_ARM64`. **56/56 CTest, 471/471 lang_suite**
  — language parity (AAPCS64 stack arguments landed, GA-PLAT-01) except Win64-only keyed/`@obf_keyed`/polymorphic (GA-PLAT-03) + self-hosted ARM64 codegen + coroutines.
  Implementation record: `docs/planning/MACOS_ARM64_PROGRESS.md`; plan:
  `docs/planning/plan_MACOS_ARM64.md`.
- **Linux x86-64 (SysV AMD64) — ✓ SHIPPED** — ThinIR-only (`emit_x64` SysV mode),
  full psABI §3.2.3 struct classification (`sysv_x64_classify.cpp`), `mmap`/`mprotect`
  W^X, `-fcf-protection=branch` (CET-IBT), `r14 = context_t*`, host thunks in
  `src/linux_x64_thunks.S`, native coroutines via `src/linux_x64_ctx_switch.S`,
  unkeyed cross-module fn handles, and `CG_TARGET_X64_SYSV = 2` in `self_hosted/codegen.ember`.
  **154/154 CTest, 612/612 lang_suite**, ASan+UBSan clean, `GNU_STACK RW`.
- **Linux AArch64 (glibc, AAPCS64) — QEMU-VALIDATED ONLY (not yet validated on real hardware)** — ThinIR-only `emit_arm64` (same code
  bytes as macOS; `.em` ABI differs only by `os=linux`). Shared host thunks and coroutine
  ctx switch (`src/darwin_arm64_*.S`, now dual Mach-O/ELF, `bti c` landing pads, optional
  BTI/PAC GNU property note, never GCS), `mmap`/`mprotect` W^X + `__builtin___clear_cache`
  in `platform::protect_rx`, `x19 = context_t*`, x18 never used. Validated under
  `qemu-aarch64 -cpu cortex-a35` (ctest, lang_suite, `ember test`); QEMU caches are
  coherent, so real-hardware icache maintenance (`__builtin___clear_cache`) and 16K/64K
  page kernels (qemu-user cannot change page size) are still PENDING; run hello,
  optimization_validation and the lang suite on an RK3326 device (or any aarch64 Linux
  box, ideally 16K/64K pages) before advertising the PortMaster bundle as JIT-capable.
  BTI landing pads are present but enforcement is validated only by the advisory
  `linux-arm64-bti` CI job / `console/linux/test_bti_aarch64.sh` (`-cpu max`). Run QEMU with a
  coherent runtime only (multiarch host: no `-L`; otherwise `-L /usr/aarch64-linux-gnu
  -E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib`; never plain `-L`).

**TODO (platform ports):**
- **Intel macOS (`x86_64-apple-darwin`, SysV ABI)** — different ABI (SysV, not
  Win64) on a same-ish ISA; YAGNI for now. Add later if ever needed.
- **Windows ARM64 (`arm64-windows`)** — different ABI again from AAPCS64; not
  yet targeted.
- **`arm64e` (Apple pointer authentication)** — PAC adds signing/signing-key
  concerns; a later target, not this effort.
- **32-bit x86 (x86)** — the codegen emits 64-bit instructions (REX.W prefixes);
  a 32-bit port needs a separate emitter (32-bit calling convention, 32-bit
  registers, no REX prefixes).

The thin-IR backend (Stage A/B/C) is designed to be backend-agnostic — the
ThinOp IR can be lowered to any target. The ARM64 port proved this:
`emit_arm64` consumes the same `ThinFunction` as `emit_x64`, and the
optimization passes are arch-neutral (they transform the IR, not the emit).
The tree-walker codegen is x64-specific and is a hard compile error on ARM64.

## Re-evaluation cadence

This roadmap was originally revisited after the v0.5 benchmark milestone
(`planning/DESIGN.md` Section 9) — the first point with real performance data and
real usage to tell which deferrals were actually blocking real scripts
vs. speculative. The v1.0 concurrency + Tier 2 batch (commit e5d1814)
followed exactly that re-evaluation: `enum`, first-class function refs, sync
queues, and context thread-safety all moved from tracked deferrals below
into shipped after the v0.6 integration surfaced concrete demand (a per-frame
tick loop with per-thread state, and the host↔script coordination pattern the
sync primitives serve). Going forward the same trigger-driven rule applies:
adding features driven by measured need, not speculative demand, is the
whole point of the staged plan.

## SHIPPED — first-class struct / aggregate (was HIGH PRIORITY; shipped 2026-07-10)

**Status: SHIPPED (2026-07-10).** The re-entry trigger had fired: the
2026-07-10 multi-file demo (`demo/`) and the game-sim/compiler/hot-reload/
concurrency demos surfaced this as the single biggest ergonomic blocker to
writing real ember programs — every non-trivial module fought it. The pass
closed all four concrete gaps in a single coordinated chunk (c1 struct-literal
return + struct-by-value-arg temps; c2 array literals; c3 aggregate globals),
then validated the result by marking each demo's workaround kinks RESOLVED,
documenting the four features in `spec/TYPE_SYSTEM.md` §12 and
`spec/CODEGEN_SPEC.md` §16, and re-running all four demos (game / compiler /
hot-reload / concurrency) green.

**Shipped (2026-07-10), four sub-features:**

1. **Struct-literal return** — a fn may now `return V3 { ... };` directly.
   Codegen materializes the struct literal into a compiler-hidden temp frame
   slot, then copies it through the Win64 hidden return pointer. Regression:
   `binding_abi_test` probe [2c] (`V3{1,2,3}.x+y+z==6.0`, host reads fields
   directly — non-circular). Docs: `spec/CODEGEN_SPEC.md` §16.
2. **Struct-by-value-arg temporaries** — a struct-by-value arg may now be a
   struct literal, a struct-returning fn call, or a bare local. Codegen
   materializes a general-expr struct arg into a distinct compiler-hidden
   temp frame slot (one distinct temp per arg, never reused within a call) and
   copies bytes into the arg-stash slot. `v3_dot(v3_up(), v3_up())` now works.
   Regression: `binding_abi_test` probes [2d] (`v3_dot(v3_up(),v3_up())==1.0`)
   and [2e] (nested `v3_shift(v3_up())==(1,1,0)`). Docs: `spec/CODEGEN_SPEC.md` §16.
3. **Array literals** — `[a, b, c]` is a first-class expression constructing a
   fixed array (`let arr: i64[3] = [10, 20, 30];`) or a slice (`let s: i64[] =
   [1, 2, 3];` — allocates a backing store, yields ptr/len). Declared type
   required (no inference); count and element type checked; empty `[]` rejected.
   Regression: `array_lit_test` probes [1]-[8] (fixed-array + slice construction,
   full-i64 storage pinned via the direct C read path). Docs:
   `spec/TYPE_SYSTEM.md` §12.1, `spec/CODEGEN_SPEC.md` §16.
4. **Aggregate globals** — `struct`/`array`/`slice` globals ship with typed
   per-global offsets/sizes (slices 16 bytes ptr+len, structs/arrays their full
   layout, 8-byte alignment), const-foldable struct/array/slice initializers
   baked at load, and correct `.em` round-trip (slice relative-ptr relocation).
   Regression: `aggregate_global_test` probes [1]-[8] (struct/array/slice global
   read + by-value arg/return + `.em` round-trip). Docs: `spec/TYPE_SYSTEM.md`
   §12.2, `spec/CODEGEN_SPEC.md` §16.

**Verification (the synthesizer's final gate):** full `ninja` rebuild clean
(c1+c2+c3 compile together); ctest 22/22 (was 20, +1 `array_lit`, +1
`aggregate_global`; `binding_abi` carries c1's [2c]/[2d]/[2e] probes); lang suite
241/0/0; all four demos green (game exit 1 / clean 20-tick run, compiler exit 0,
hot-reload v1→v2→v3 PASS, concurrency shape A + shape B PASS); the four headline
probes ([2c] `V3{1,2,3}`, [2d] `v3_dot(v3_up(),v3_up())`, c2 `[10,20,30]` sum,
c3 `cfg.name_id==42`) each confirmed non-circular (each fails with its fix
reverted).

---

### Historical record — what "first-class struct/aggregate" meant (the concrete gaps, now closed)

The re-entry-trigger narrative and the concrete-gaps text below are preserved
as the audit trail of what was fixed and why. Nothing here is still open; it is
the shipped contract described as it was when it was the open roadmap item.

**Priority (at time of deferral):** HIGH. The re-entry trigger had fired: the
2026-07-10 multi-file demo (`demo/`) and the game-sim/compiler/hot-reload/
concurrency demos surfaced this as the single biggest ergonomic blocker to
writing real ember programs. Every non-trivial module fights it.

**What "first-class struct/aggregate" means (the concrete gaps to close):**

1. **Aggregate global initializers** (audit M11, currently rejected in sema):
   `global cfg : Config = Config { name_id: 42, scale: 2.0f, ... };` and
   `global arr : i64[4] = [1, 2, 3, 4];`. Today globals accept only scalar
   initializers; aggregates must be initialized in a fn. Requires the
   global table to allocate typed offsets/sizes (slices need ptr+len;
   structs/arrays need their full layout) and complete init/load/store —
   the codegen work M11 flagged, not just a parser/sema relaxation.

2. **Array literals** (`[1, 2, 3]`) as expressions, for fixed arrays AND
   slice construction. Today arrays must be initialized element-by-element.

3. **Struct-literal return** — let a fn `return V3 { x:..., y:..., z:... };`
   directly. Today sema rejects this: "a return of struct must be a plain
   local variable or a call to a function with the same struct return type"
   (a Win64 hidden-pointer-ABI restriction). Workaround today: store the
   literal in a local first (`let r: V3 = V3{...}; return r;`).

4. **Struct-by-value argument temporaries** — let a struct literal or a
   struct-returning fn call be passed directly as a struct-by-value argument.
   Today sema requires "a plain local variable." Workaround: introduce a local.

   Items 3 & 4 are the Win64 hidden-pointer struct-return/arg ABI: the named
   slot IS the hidden pointer, so the compiler today requires a named local.
   The fix is to let codegen allocate a hidden temp for struct-literal returns
   and struct-by-value arg temporaries. This is a real codegen change to the
   struct ABI surface (M10-adjacent), not a parser tweak — but it's the change
   that turns ember from "verbose for any vector-math-style API" to ergonomic.

**Why HIGH (at time of deferral):** these four together are the difference
between a language where `v3_dot(v3_up(), v3_up())` and `global cfg =
Config{...}` work (every real program) and one where every struct must be
hand-shuttled through named locals. The demos proved the workarounds are
pervasive and error-prone.

---

---

## CLI tooling (Families A–D shipped)

### Family A — compute-engine CLI (no new natives; shipped/next)

- **`ember bench`** — ✓ SHIPPED (2026-07-10). Microbenchmark
  the entry fn: warmup + N timed iterations, each under its own fresh
  checkpoint. Reports min/median/mean/p99/max/stddev/CV% + the return value +
  machine/compiler/date provenance. **Closes the 07-09 §6.1/§6.3
  benchmark-methodology gap** (was: one mean, no variance/CI, no machine
  metadata, report written as a test side-effect; bench writes to stdout on
  request only, never as a side-effect). Zero new natives.
- **`ember test`** — ✓ SHIPPED (2026-07-11). A native test runner over a
  directory of `.ember` files classified by expected outcome (mirroring the
  `tests/run_lang_tests.sh` convention). `ember test [dir]` (default
  `tests/lang/`) classifies each file: a `// expect: N` comment → RUN, expect
  exit N; `runtime_trap_*` → RUN, expect 70; `invalid_*` → parse-only,
  expect fail; `sema_invalid_*` → sema-only, expect fail; `sema_valid_*` →
  sema-only, expect OK; `parse_only_*` → parse-only, expect OK; everything else
  → sema-only (full compile front end, no execution), expect OK (GA-TOOL-12: was
  parse-only, which reported a file with an undefined name as green). It reuses the
  per-file compile flow factored into a reusable `run_one_file` helper (with
  `sema_only`/`parse_only` modes), resets extension state between files, prints
  a `N/M passed` summary, exits non-zero on any failure, and is wired as the
  `ember_test_cli` ctest target. The bash `run_lang_tests.sh` stays as the
  `lang_suite` ctest fallback. Zero new natives. Per-file directives
  (security fix rounds): `// expect-error:` / `// expect-error-count:` pin a
  negative fixture's diagnostic, `// expect-trap:` pins which trap ended a
  run, and `// flags: --gc-env | --ffi` asks for run options. A flag that
  widens permissions (`--ffi` / `--allow-io`: PERM_FFI, which also gates
  `call_raw`) is honoured only with the operator's `--trust-test-flags`
  (otherwise that file is `not ok` and is not run), so a directory of
  untrusted files cannot grant itself raw native code
  (`docs/spec/SAFETY_AND_SANDBOX.md` §6).

### Family B — ember as a scripting language with real I/O (SHIPPED 2026-07-11)

✓ **SHIPPED.** The `io` extension (`extensions/io/`, `ext_io.cpp` +
`ext_io.hpp`) is registered in the CLI and provides the core I/O surface a
scripting language needs. API (11 natives): console output `print(s)`,
`println(s)`, `print_i64(n)`, `print_f64(n)`; console input `read_line() -> s`;
file I/O `file_read_bytes(path) -> array<u8> handle`, `file_write_bytes(path,
buf) -> i64`, `file_exists(path) -> i64`; path ops `path_exists(p) -> i64`,
`path_basename(p) -> s`, `path_dirname(p) -> s`. Text natives take/return
ember `string` handles; byte natives use `array<u8>` handles (ext_io calls
into ext_string + ext_array, one-directional coupling).

**Gating — ALL 11 natives are `PERM_FFI`-gated.** A module compiled without
the FFI permission bit has every I/O call site rejected at sema time (before
codegen — zero runtime cost, no bypass path; see `SAFETY_AND_SANDBOX.md` §6).
The CLI grants the bit via `--ffi` / `--allow-io`; without it the natives are
registered but not callable (security by default). This is the
deliberate-for-the-core-subset posture: the full plan ungates `print`/
`println` as output-only (no security surface), but the core subset gates
everything so a host that has not opted into I/O at all sees a uniform
permission wall. A host that wants ungated print can register its own ungated
print native (the extension is the menu, not the mandate). Two layers of
defense: (1) registration — a host that does not call `register_natives` has
NO I/O surface (a script calling `print` gets "unknown function"); (2)
permission — `PERM_FFI` even when registered. The extension provides RAW
CAPABILITY, NOT POLICY: it does not sandbox paths, restrict `read_line`
(blocking stdin), or rate-limit; a host that wants policy wraps the natives
or configures the process environment.

**Design rationale (preserved from the deferral):** this turns ember into a
usable scripting language and unlocks arbitrary CLI tools (data processing,
code-gen, templating, build helpers). It was deferred because it is a
language feature + a security decision, not just a tool — the re-entry
trigger was a demo or real use genuinely blocked on output beyond the exit
code, which fired (the `io` extension is now also listed in the Tier 0
standard addon set above). See `extensions/io/ext_io.hpp` for the full
scope/state notes and `planning/plan_OS_IO_EXTENSIONS.md` for the
full-plan extension surface (directory listing + subprocess execution as
separate sub-registration functions; since shipped).

### Family C — ember as a unique compute module/pipeline tool (SHIPPED)

- **`ember pipe`** — **✓ SHIPPED.** A dataflow pipeline runner: load several
  `.em` modules, wire their functions into a directed stage graph
  (`A.process -> B.reduce`), run a stream of i64 values through it, report the
  transformed result. Exercises the bundler + module linking + the array/sync
  extensions. Implemented in `examples/ember_cli.cpp` (the `ember pipe
  <config>` action); pipeline config files use the `.pipe` extension (see
  `tests/features/pipe_2stage.pipe`, `pipe_3stage.pipe`, `pipe_a/b/c.ember`).
  Pinned by `examples/ember_cli_pipe_live_test.cpp` (ctest
  `ember_cli_pipe_live`).
- **`ember live`** — **✓ SHIPPED.** A live-coding/reload runner: `--tick` +
  hot-reload watching a `.ember` file, recompiling on change, showing the tick
  output evolve (the `HotReloadDomain` + `ExecutionGuard` machinery, `src/hot_reload.hpp`).
  Implemented in `examples/ember_cli.cpp` (the `ember live <file.ember>`
  action). Pinned by the same `ember_cli_pipe_live` ctest +
  `tests/features/live_tick.ember`.

### Standalone exe bundler — SHIPPED

- **Standalone exe bundler** — **✓ SHIPPED (v1.0, `ember bundle` CLI in v1.1).**
  Bundle a `.ember` script + the ember runtime + the JIT'd code into a single
  self-contained `.exe` that runs without a separate ember install. The
  `ember bundle <input.ember> <output.exe>` CLI subcommand + hardened
  `ember_bundle.exe` + `ember_stub_main.exe` runtime stub are shipped and
  tested (7 ctest tests). Release packaging script at `scripts/package_release.sh`.

### Family D — VST3 audio plugin wrapper — ✓ SHIPPED (plan at `docs/planning/plan_VST3_EMBER_WRAPPER.md`)

A VST3 plugin wrapper that lets users write audio plugins **fully in ember**.
The C++ wrapper IS the VST3 plugin (loaded by DAWs), delegating DSP to
precompiled ember functions. Showcases ember's pipelines, hot reload,
high-throughput f32/f64 data flow, and embedding — while providing a genuinely
useful starting point for VST plugin development.

**VST3 SDK 3.8.0 (October 2025) — MIT licensed.** No license barriers.
Vendored as `thirdparty/vst3sdk/`.

Goals: real-world use case showcase, pipeline showcase, hot reload bootstrap
(iterate on DSP without restarting the DAW), hot reload showcase, high data
flow stress test (48kHz real-time audio), language/tooling improvement
revelation, optional visual node graph editor, full VST API exposure.

**Phases:**
1. Research + SDK pin + architecture document (plan written)
2. Headless realtime DSP harness + `@realtime` sema checker
3. Minimal VST3 effect: stereo f32 gain plugin
4. Typed audio pipeline + sample-accurate parameter automation
5. Background compilation + atomic hot reload + state migration/crossfade
6. MIDI/instrument, sidechain, f64, latency/tail, presets
7. VST3 Validator + pluginval + DAW test matrix + stress suite
8. Example plugins (gain, delay, filter, synth) + release packaging
9. Optional visual node graph editor for the pipeline system

**Validation:** headless DSP bit-exactness tests, realtime contract tests
(zero alloc/lock/GC in process), hot reload soak tests (1000+ reloads),
VST3 Validator + pluginval + DAW smoke tests, fuzz + soak + differential
testing.

Dep: f32/f64 support (shipped), hot reload (shipped), native binding (shipped),
standalone exe bundler (shipped). New: `@realtime` validation, typed audio
pipeline model, VST3 SDK vendoring.

---

## Ember Pocket Dynamic Audio & Procedural Music — ✓ SHIPPED

Shipped in `console/core/console_music.inc` / `console_device.cpp`, `web/console/music_kit.js`,
and `web/console/ide_music.js` (62 console natives total) with full C++/JS twin parity,
extending the sequencer beyond static loops and fixed `vary` cadences:

1. **Game-State-Driven Dynamic Audio Control**
   - Expose runtime natives so cart code can modulate music smoothly from gameplay state
     (e.g., entering stormy areas, boss/danger pressure, biome shifts, low fuel/health)
     without restarting playback from bar 0.
   - Support per-lane mute/unmute and gain scaling (`lead`, `bass`, `arp`, `drums`),
     dynamic tempo/intensity scaling (`tps` / density), runtime `vary` enable/mode/seed
     controls, and bar-quantized transition cues/stingers.

2. **Flexible Section & Piano-Roll Swapping**
   - Support named multi-section tunes and/or per-lane alternate piano rolls (e.g.,
     `intro`, `calm`, `storm`, `bridge`, `climax`) that can swap in and out seamlessly on
     bar or phrase boundaries.
   - Support both declarative section schedules (e.g., cycle/return-after-N-bars rules)
     and dynamic cart state triggers while preserving bar/beat phase and groove across
     swaps.

3. **Live Transposition, Key/Mode Shifting & Generator Re-Targeting**
   - Transpose existing piano rolls onto different root `key` signatures (semitone/key
     shift) and remap scale degrees across `mode` scales (e.g., `major` -> `dorian`,
     `phrygian`, or `minor` for stormier/tenser zones) both via runtime natives and live
     in the Music IDE panel without manually rewriting the roll.
   - Re-apply or re-target generator settings (`mood`, `seed`, `rolls`, `tps`, `lead`
     timbre, `vary` rules) onto an existing piano roll — e.g., keeping a hand-edited
     `lead` melody locked while regenerating `bass`/`arp`/`drums` or shifting harmonic
     color and tension.

---

## Last Ember ("Ember Run") Rare Power-Ups — ✓ SHIPPED

Shipped in `console/carts/last_ember/` (with Storm-Tier dynamic audio integration via
`tune_storm` `section tempest`, `music_section`, `music_transpose`, and `music_tempo`),
mirrored 1:1 in `console/tests/last_ember_bots/storm_model.cjs` / `last_ember_storm_test.cjs`
with bit-identical `< 20,000` `golden.txt` parity, plus a **Chrono Hourglass** Slow-Motion
relic shipped in `console/carts/cinder_run/`:

1. **Slow Motion ("Time Ember")**
   - Rare collectible that temporarily slows world scroll speed and all active hazard
     motion (shards, hail, waves, wisps, icicles) for ~4–6 seconds while keeping player
     jump/flare responsiveness crisp.
   - Display a clear HUD countdown bar and subtle atmospheric tint/trail feedback, ramp
     speed back smoothly when expiring so hits don't ambush the player, and optionally
     dip music `tps` tempo once dynamic audio controls land.

2. **Additional Rare Power-Ups**
   - Each uses a distinct canonical sprite, shimmering aura pulse, and pickup chime:
   - **Ash Shield**: absorbs one hazard hit without losing Heat (shatter sparks + brief
     post-hit grace).
   - **Flare Surge**: temporarily grants an extra mid-air flare / extended hang control
     to thread dense storm waves.
   - **Kindling Magnet / Overdrive**: draws nearby kindling in and temporarily boosts
     score multiplier (`2X`).
   - **Solar Pulse**: clears active on-screen hazards into ember sparks and bonus points.

3. **Rarity, Golden Parity & Cross-Pollination**
   - Keep spawn rates genuinely rare and gate drops behind Storm Tiers (`>= 20,000` pts)
     or clean post-threshold hooks so `< 20,000` `golden.txt` hashes and `last_ember_storm_test.cjs`
     golden identity stay 100% bit-identical.
   - Mirror power-up timers cleanly in `storm_model.cjs` for headless solver verification,
     and optionally bring a matching **Slow-Motion Hourglass** relic to `console/carts/cinder_run/`
     alongside its existing Shield and Magnet relics.

---

## Mosskeep: The Sunken Watch — Depth, Puzzles, Enemies & Lore Overhaul — ✓ SHIPPED

Major dungeon-crawler expansion for `console/carts/mosskeep/` adding cohesive lore,
six interconnected chambers, multi-layered puzzles, upgradeable lantern abilities,
diverse enemy encounters, a multi-phase boss, and dynamic state-driven music:

1. **Theme & Backstory ("The Sunken Watch")**
   - Cast the protagonist as **Bram, the Last Lantern-Bearer**, descending into the
     flooded ruins of **Mosskeep** to rekindle the Tide-Hearth Altar sealed by **Warden
     Vael, the Tide-Bound**.
   - Add a skippable 3-beat atmospheric prologue (`draw_prologue`), **6 Carved Lore
     Steles** (one per chamber with pause-and-read modal cards revealing the fall of the
     Watch), and a dynamic rank/epilogue screen (`SUN-BEARER` for 12/12 shards,
     `WARDEN` for 8+, else `KEEPER`).

2. **Six Interconnected 24x18 Chambers**
   - Expand from 3 to 6 handcrafted chambers (`Sunken Courtyard`, `Flooded Cloister`,
     `Ember Aqueduct`, `Mirror Archive`, `Warden's Descent`, `Heart Sanctum`), each
     preserving single-room 432-byte baked lightmaps + dynamic player lantern pools.
   - Distribute **12 Hearth-Shards (Relics)** (2 per chamber, including cracked-wall
     secrets) and **Hearth Healing Basins** (`+2 HP` once per chamber).

3. **Deep Puzzles & Permanent Lantern Progression**
   - **Runic Push-Blocks & Heavy Pressure Plates**: multi-tile glided blocks triggering
     dedicated seal gates, with hold-`B` safe block reset (`reset_hold`) and turret/bolt
     shielding.
   - **Unlit Ritual Braziers**: ignited at close range via Lantern Pulse or at range via
     the **Solar Lance** Ember Bolt (opening brazier gates and empowering the boss arena).
   - **Timed Retractable Spikes** (`SAFE` / `WARN` / `ACTIVE` 150-tick cycle) and
     **Cracked Secret Walls** concealing hidden relics.
   - Two permanent progression relics: **Solar Lance** (Room 1, ranged Ember Bolt on
     `A`) and **Tide-Ward Mantle** (Room 3, `+1` Max HP, wider stun pulse, full dash
     i-frames).

4. **Six Enemy Archetypes & Multi-Phase Boss (`Warden Vael`)**
   - Expand enemy roster to **Moss Golem** (`2 HP` patrol/LoS chase), **Ember Turret**
     (`2 HP` stationary telegraphed projectile obelisk blocked by walls/push-blocks),
     **Cinder Stalker** (`2 HP` aggressive pursuer with lunge bursts), **Obsidian
     Charger** (`3 HP` frontal-armored bull-rammer that self-staggers on wall impact),
     **Tide Wraith** (`2 HP` blink-teleporting mage with telegraph rings and twin bolts),
     and **Aegis Sentinel** (`3 HP` shield bearer vulnerable to Lantern Pulse / flanking).
   - Culminate in **Warden Vael** (`9 HP`, 3 escalating phases): Crag Charge wall/pillar
     self-stagger counterplay and 4-Brazier **Hearth Convergence Beam** synergy (`2 HP`
     burst + stagger), shattering the Sanctum Seal to reveal the Tide-Hearth Altar.

5. **Dynamic Game-State Music**
   - Upgrade `tune_explore` with multi-section composition (`main`, `depths`, `boss`,
     `sanctum`) and drive `music_section`, `music_transpose`, `music_tempo`, and
     `music_lane` directly from chamber progression, boss phase HP, and Sanctum victory.


### Steamworks: Round-Start Fixes, Optimization, Visual & Gameplay Overhaul — ✓ SHIPPED

Upgrade `console/carts/steamworks/` from a flat striped prototype into a rock-solid,
silky-smooth, visually rich alchemist fluid-forge puzzle game:

1. **Zero Round-Start Breakage**
   - Latch `BTN_A`/`BTN_B` release across all entry paths (`start_puzzle`, `start_sandbox`,
     `SELECT` reset, Pause resume/reset/unpause) so menu taps never dig dams or dump clay on
     frame 1.
   - Audit and seal all 10 chambers so zero fluid leaks or slumps on idle round start
     (fixing Lv1 crack, Lv2 right water wall & hood, Lv3 upper lava walls & chasm volume,
     Lv4 cauldron/turbine walls, Lv6 infinite lava spout softlock, Lv7 Gate B stone
     shoulders, Lv8 under-gate stone containment & oil ignition).
   - Remove the black-frame `draw_load_splash()` flash and move the level title toast to a
     non-blocking slim top ribbon so lower basins stay visible.

2. **3x–4x Simulation & Rendering Optimization**
   - Cache static terrain horizontal spans (`u8[1024]` with prebaked top-bevel/shadow flags
     and dirty-bit invalidation on all grid mutations) and separate awake sim flags
     (`rl`/`rg`) from occupied dynamic fluid bounds (`fx0..fx1`) auto-tightened per frame.
   - Bind all hot arrays to local slices outside loops to avoid ThinIR aggregate copy costs,
     fix CA steam-swap gas-row wakeups, and remove the choppy `g_sim_steps >= 75` throttle.

3. **Flagship Visuals & Tactile Gameplay**
   - Workshop masonry backdrop with recessed arches, iron conduits, and emissive `light()`.
   - Staggered ashlar stone blocks, pebbled sandstone dirt, molded clay, glossy obsidian,
     animated water surface meniscus/shimmer, convective molten lava glow, and detailed
     machinery sprites (pipe nozzles, brass valves, multi-frame turbines, sight-glass basins).
   - Snappier cursor repeat (`cd 5 -> 1`), live tool footprint preview (`3x3` dig vs `2x2`
     clay + linked-valve highlight), 3-cell head-pressure water leveling, 35-frame victory
     celebration beat, and clay/time 3-star HUD mastery.


4. **30 Chambers (Foundry Floor, Deep Works, Grand Engine)**
   - 20 new hand-built chambers (11-30) in three acts, each verified by `console/tests/steamworks_test.cjs`
     (idle seal, scripted win via the real menus, negative controls); per-level star pars live in the
     `g_par3`/`g_par2`/`g_cpar3`/`g_cpar2` tables (chambers 1-10 keep the original formula).
   - Paged LEVEL SELECT (10 per page, wrap across pages); star slots are append-only (chamber N in
     slot 1+N), and `load_progress` migrates old 10-chamber saves so chamber 11 unlocks.
   - Sim fix: `wake_gas` in `run_liq_row` so water crossing resting steam no longer stalls. Playtest fixes (feat/steamworks-more-levels): the sweep now jitters every action by 0-15 frames and adds a 6-24 frame reaction after each `until()`, asserts that `valve()` presses a gate and `dig()`/`clay()` start off one, resets the stress peak, compares the idle grid cell by cell and runs every negative control over 4 seeds x 2 entry parities; chambers 11 (stair ramp, 180 water, 10-wide cistern, window about 1 s), 16 (mirrored hall, new 32-cell fuse, narrow drain), 20 (no slump, full foundry), 22 (rebuilt: three lava trays, one cloud of steam, open both flues then free the flood; the old shut-in-time metering was a 2-8 frame reflex test that the sim cannot widen because a turbine deletes every steam cell in its box), 27 (tank above the sill, dirt clear of Gate A's hover box, target 28) and 30 (8 clay for two gaps: dig the aqueduct bridge back out to reclaim it) were reworked, hints 17/21 corrected, LEVEL SELECT got page pips and SELECT flips the page. Queued, with reasons, in TODO.md: the shallow-sheet stall in `run_liq_row` (and chamber 15, which only works because of it), chamber 22's original metering idea, the chamber 12/28 near-duplicate, chamber 30's timed lava step, the chamber 18/24/26 mash plays and the 5-10% `wake_gas` frame cost (chamber 10 peaks at 705k units of the real 1,000,000 budget). A second playtest review queued more, also in TODO.md: chamber 30's reclaim step is optional (pit-floor clay skips it, and the result depends on entry parity through the sheet stall), chamber 11's Gate B-then-A play skips the shut, chamber 16 is still chamber 12's hall mirrored, chamber 22 has no timing decision, and negative controls should report near misses and run with the sweep's lag. Its mechanical findings were fixed in place: chamber 16's empty x=50 column, the menu run now asserts 3 stars for chambers 11-30, and stale comments in the test and solutions. Follow-up round (feat/steamworks-followups): the four independent water stalls were fixed in the sim (a lone cell hops to a random side instead of shuttling back; a cell the scan just emptied reads as blocked at a full row's surface; a gas row keeps itself awake while it holds fresh steam; moving gas wakes the liquid row beside it), which also let `run_liq_row` drop its `wake_gas` (average sim cost about 5-14% lower, chamber 9 about 317k vs 367k units per tick; chamber 9's dig-tick peak is still about 710k of the 720k test ceiling, queued); chambers 11, 15 and 30 were re-laid (11: Gate B alone starves the cistern, so open A, wait, then drop B; 15: two dead caves under the lower road take 8 clay; 30: a timed lava step with a 2 s window after the crucible fills), 16 rebuilt with new rows and proportions, 28 re-laid (a full-height drain plug, turbine target 48: draining the boiler before the spark leaves the turbine at 73% or less of its target, while spark then drain at once also wins), 22 documented as a breather before 23, 26 needs a clay bridge over a lava-channel gap, and 18/24/26 retuned; the harness now runs every negative control with the sweep's lag, react and jitter, prints its final goals, fails a control that reaches 90% of a goal it should starve, and fails when a chamber's sweep thresholds differ from the g_par tables. Still queued in TODO.md: the metered boiler (needs a new sim feature) and the chamber 18/24 mash plays; also the chamber 26/29 near-twin left halves, and the thin-sheet front now runs away from nearby water so shallow sheets advance (chamber 18's turbine target retuned 40 -> 34).

### Cinder Run: Perspective Scaling, Corner-Turn & Groove-Locked Audio Overhaul — ✓ SHIPPED

Overhaul `console/carts/cinder_run/` (`Ember Run` 3D volcanic temple runner) to deliver
silky perspective scaling, cinematic 90-degree corner turns, and beat-locked music:

1. **Continuous Fixed-Point Perspective Scaling & Anti-Pop**
   - Replace the oscillating 6-slice draw loop with a 64-slot slice-bound back-to-front
     depth-sorted draw list including `ITEM_RUNNER` at `z_fp = 0` for true foreground occlusion.
   - Project all pillars (`g_scroll % (PILLAR_STEP * FP)`), obstacles, pickups, and turn
     geometry in full `z_fp` fixed-point precision using unified `s_fp`, continuous 1px width
     centering (`x0 = (cx_fp - (w_px << 7) + 128) >> 8`), floor-anchored heights, and
     fixed-count proportional features (no threshold/teeth count jumping).
   - Raise `OBS_HIGH` lintels (`wy = 14..30`) + lower slide camera height (`~12`) and clip at
     `dz_fp < 6 * FP` (`wz_fp < -30 * FP`) so overhead beams and jump-arc gems rush cleanly
     past the camera without mid-screen vanish pops.
   - Upgrade silhouettes: faceted diamond ember-gems, tapered torch braziers from `Z_FAR`,
     emissive `light()` glow on lava/torches/gems/chevrons, and clean horizon portal fade.

2. **Cinematic 90-Degree Corner Turns**
   - Add an early turn input buffer (`tz in [19..80]`) that pivots cleanly at the archway
     mouth (`tz <= 18`), plus an **Apex Turn** (`tz in [-4..18]`, `PERFECT TURN +300!`,
     pushes Sentinel back) reward.
   - Execute a smooth 16-frame 90-degree yaw/pan sweep: old dead-end wall & corner pillars
     whip smoothly off-screen opposite the turn while backdrop peaks, ceiling ribs, and
     caldera glow parallax-pan, and the new curved wing unwinds smoothly straight ahead.
   - Bound approaching turn wing floor scanlines to `proj_x(±(ROAD_HW + 90)*FP, wz)` with
     recessed side archways and glowing chevron floor runes.

3. **Beat-Locked Audio & Reactive Music Intensity**
   - Remove `music_duck()` and polymetric 4-tick jingles from `sfx_turn_ok()` (and mid-run
     relic/zone/stumble/shield accents), replacing turn feedback with a crisp harmonized
     `E5 -> A5` (`659 -> 880 Hz`) whoosh-chime that never drops drums or skips a beat.
   - Transition smoothly from `chase` to `vault` at `650m` on a bar boundary via
     `music_section("vault", 1)` and drive reactive `music_lane()` intensity from combo and
     Sentinel proximity.


### Ridge Run Multi-Stage Expansion & Arcade Dynamic Audio — ✓ SHIPPED

- **Ridge Run (`console/carts/ridge_run/`)**: Added 3 unlockable stages (*Alpine Ridge* `1x`,
  *Low-Grav Crater* `2x` at 600c, *Basalt Bridge* `3x` at 1800c) in `stages.ember` with distinct
  gravity/grip/drag physics, terrain generators, backdrops, stage selector UI, and dynamic
  `music_section`/`music_lane`/`music_tempo`/`music_transpose` scaling during Nitro Overdrive,
  low fuel, and air-time combos.
- **Arcade Cart Dynamic Audio**: Adopted bar-quantized `music_section` swaps and reactive
  `music_tempo`/`music_transpose`/`music_lane` scaling across `blaze_maze` (`section solar` +
  low-pellet urgency), `ember_pinball` (`section multiball` + 1X–6X multiplier climb), and
  `ember_pong` (`section clutch` Match Point + rally intensity).


### Web IDE Visual Tilemap Editor — ✓ SHIPPED

- Added a lazy-loaded `#btnMap` (`Alt+M`) + `#tilemapPanel` visual tilemap editor
  (`web/console/ide_tilemap.js`, `web/console/ide_tilemap_ui.js`, `console/tests/ide_tilemap_test.cjs`)
  supporting 3 zero-VM-change tilemap shapes: canonical `// @map` fenced blocks, row-loader
  functions (`Mosskeep`/`Blaze Maze`), and raw string/grid arrays, with brush/fill/line/rect/pick
  tools, grid resize, tile legend editing, and lossless source round-tripping.


### Tidewatch: Abyssal Salvage (Flagship Non-Volcanic Cart) — ✓ SHIPPED

- Built a cool slate/mist/tide deep-sea submarine salvage & exploration handheld cart
  (`console/carts/tidewatch/`, 9 modular `.ember` files + 24x24 `icon.bmp`), featuring 4 `32x24`
  depth sectors authored as canonical `// @map` blocks, `backlight()`/`light()` headlamp and
  sonar lighting, a 4-bay Drydock upgrade shop, 16-Relic Cabinet, 3-phase Pelagic Warden
  Leviathan boss fight, multi-session saves, and `@tune harbour` + 4-section `@tune dive`
  dynamic music.


### Sunward: Citadel Tactics (Flagship Grid Tactics Cart) — ✓ SHIPPED

- Built a sunlit ivory/sage/cerulean highland sky-citadel turn-based tactics cart
  (`console/carts/sunward/`, 9 modular `.ember` files + 24x24 `icon.bmp`), featuring 8
  handcrafted `10x8` (`tile=14`) battle arenas authored as canonical `// @map` blocks,
  deterministic enemy intent telegraphing, push/pull/vault/chasm ring-out & wall-slam combos,
  Chronos turn rewind, a 3-tab Sky-Camp (`WAR MAP`, `ARMORY`, `CODEX`), 2-phase Eclipse Colossus
  boss fight, multi-session saves, and `@tune camp` + 4-section `@tune battle` dynamic music
  with `music_queue()` and bar-quantized `music_cue()` stingers.


### Updraft: Chimney Climb (Endless Vertical Bouncer Cart) — ✓ SHIPPED

- Built an original endless vertical bouncer (`console/carts/updraft/`, 10 `.ember` files + 24x24
  `icon.bmp`): Flick, a living cinder, bounces up a round chimney flue (left and right wrap), through
  five sections (THE HEARTH to CHIMNEY CROWN). Ledges: brick lips, drifting damper plates, crumbling
  ash, bellows pads, draft vents; pickups: sparks, gusts, ember shells; hazards: soot bats (stomp or
  flare them) and cold drips; the flare is A. Local best and `lb_*` leaderboards, dynamic music.
- The level is a pure function of the run seed and is proven fair: every ledge keeps a standable
  successor reachable from every landing position and speed, every route corridor holds no hazard,
  and every boost has a recovery ledge. `console/tests/updraft_test.cjs` checks 64 seeds against an
  independent model, plants violations, checks retunes (G 25, VB 640), runs planner bots through real
  button masks (including real flare knockouts) and replays under the real tick budget.
- Hazards are optional rather than forced: sparks and the ember shell hang as bait inside bat lanes and
  drip columns (the route itself stays hazard-free).
- Deferred follow-ups: the exclusion-zone logic (`in_zone`) is not exercised by any negative control;
  the bat is faint on the SOOT STACK / CHIMNEY CROWN bricks; the flare jet and shield ring are not drawn
  twice at the wrap seam; the scoreboard overlay on game over draws the HUD strip; `SECT_RIM_M` (open sky)
  is still 1200 m. Supported remix range: bounce apex 27..63 px and `VXMAX` <= 448.


### Cart Market API, Signed Official Releases & Bootloader Self-Update — ✓ SHIPPED

- **Market API, Signing & Deployment (`tools/market/`, `functions/api/v1/[[route]].js`, `market/carts/`)**:
  Versioned HTTP JSON API (`/api/v1/index.json`, `/api/v1/carts`, `/api/v1/carts/<slug>.json`,
  `cart.ember`, `icon.bmp`, `POST /api/v1/carts`) with RFC 8032 Ed25519 canonical signing
  (`ember-market-sig-v1`), SHA-256 integrity, anti-rollback (`409`), anti-hijack (`403`),
  unsigned-bootloader rejection (`403`), static catalog builder, zero-dep Node reference
  server, and Cloudflare Pages Functions adapter.
- **Core Crypto, Runtime Version & Host Bridges (`console/core/console_market.{hpp,cpp}`, `console/linux/market_client.hpp`, `web/console/cart_market.js`)**:
  In-core FIPS 180-4 SHA-256 + `ember::ed25519::verify` + non-destructive dry-run compile
  gate, `runtime_version()` / `runtime_draw_version()` (`1.2.0` / `10200`), strict bootloader-mode
  `market_*` isolation, zero-new-deps native Linux/ARM64 HTTP/HTTPS client with `launcher.booting`
  crash-watchdog fallback to embedded `launcher`, and Web `EP.CartMarket` integration with
  save-preserving cart updates.
- **Bootloader Market Browser (`console/carts/launcher/market.ember`)**:
  Chord-safe `LIB`/`MKT` mode switcher (`SELECT` when `market_available() != 0`, pixel-identical
  offline default), `24x24` icons, `[GET]`/`[UPD]`/`[PLAY]`/`[OK]`/`[INST]`/`[RT!]` badges,
  `OFC`/`SYS`/`COM` trust indicators, progress bar, newer-runtime alert banner, and one-press
  Install & Launch.





---

## Remaining Roadmap Checklist

Unchecked items (`- [ ]`) below are tracked by the workspace `Stop` hook
(`.agents/hooks/check_todos_on_stop.py`) after `TODO.md` is cleared. Deferred
hardware-gated platform ports (Intel macOS, Windows ARM64, `arm64e` PAC, 32-bit
x86) remain documented above rather than queued here.

- [x] **ThinIR `--passes` Parity for `slice_bounds` & `string_decrypt`** (`bench/bench_codegen_paths.cpp`): lift the remaining two `ir_safe = false` benchmark paths to full ThinIR `--passes` support (slice index/bounds lowering & inline-XOR string decryption) with CTests and benchmark verification.
- [x] **ARM64 Linear-Scan Register Allocation** (`src/thin_emit_arm64.cpp`, `src/regalloc.cpp`): wire the CFG-aware linear-scan register allocator into the ARM64 backend (`x20..x24` catch-saved + `x25..x28` leaf-only, `catch_bufs[0][48..79]` unwind preservation, and hot loop-carried scalar frame-slot promotion) so ARM64 matches x86-64 register allocation under `--passes`.
- [x] **Self-Hosted Compiler Full-Language Expansion** (`self_hosted/`): extended `parse.ember`, `sema.ember`, `codegen.ember`, `full_pipeline.ember`, `emberc.ember`, and `extensions/call_raw/ext_call_raw.cpp` with by-ref lambda captures (`[&x]`), cooperative coroutines/`yield` (`coroutine_start`/`coroutine_next`/`coroutine_done`/`yield` across Win32 Fibers and Linux x64 / macOS ARM64 `ember_ctx_switch`), annotations with full `@realtime` contract & cycle validation, namespaces & cross-module `link` resolution with `priv` enforcement and `static_assert`, and a self-hosted ThinIR backend (`self_hosted/thin_ir.ember`: lowering, const-fold/copy-prop/DCE passes, structural/frame-span validator, IR dump, and 3-ABI native codegen) verified by `self_hosted_{lex,parse,sema,codegen,thin_ir,full_pipeline,correctness}` (60 positive + 14 reject, 0 skipped).
- [x] **OS I/O Extension Sub-Registrations (Directory Listing & Subprocess Execution)** (`docs/planning/plan_OS_IO_EXTENSIONS.md`): added granular `PERM_FFI`-gated sub-registrations (`register_console`, `register_file`, `register_path`, `register_dir`, `register_exec`, `register_spawn`, `register_process`, `register_all`) with directory listing (`dir_open`/`dir_next`/`dir_close`/`dir_create`/`dir_exists`) and subprocess execution (`exec`/`exec_read_bytes`/`spawn`/`spawn_detach`/`proc_status`/`proc_wait`) in `extensions/io/ext_io.{hpp,cpp}`, `@realtime` denylisting in `src/sema.cpp`, and `ext_io` CTest (`examples/ext_io_test.cpp`).
- [x] **VST3 Ember Audio Plugin Wrapper — Later Phases (MIDI, Sidechain, Presets & Example Plugins)** (`docs/planning/plan_VST3_EMBER_WRAPPER.md`): complete MIDI/instrument event I/O, auxiliary stereo/mono Sidechain bus routing (`@sidechain` + `audio_get_num_sidechain_channels`/`audio_load_sidechain`/`audio_load_sidechain_f64`), f64 processing, latency/tail reporting, factory preset management (`@preset(...)`, `EMBER_VST3_PRESET`, v3 backward-compatible state serialization), and 13 example Ember plugins (gain, delay, filter, synth, sidechain compressor, chorus, reverb, limiter, etc.) verified by `vst_dsp_harness`, `vst3_abi_validator`, `vst3_stress`, and `realtime_sema`.
- [x] **Remove Deprecated `auto x = expr;` Syntax** (`src/parser.cpp`, `src/sema.cpp`, `self_hosted/parse.ember`): removed the deprecated `auto` type-inference alias (keeping explicit negative parser errors and `invalid_parse_auto_removed.ember` / `invalid_parse_for_auto_removed.ember` coverage) so `let x = expr;` is the sole inference form.
- [x] **Glacier Slide 1.1: 40 Stages, Gusts/Portals/Ice Blocks & Stage Select** (`market/carts/glacier_slide/`, `console/tests/glacier_slide_test.cjs`; user-requested 2026-12-18): grew the community cart from 8 to 40 hand-designed stages in five worlds (stages 1-8 byte-identical to 1.0.0). New tiles: start marker, gust (L/R/U/D), ice block (kick it, it fills the first hole) and portal pairs, each introduced by a trap-free 2-3 move tutorial stage; every stage has a name. Added a stage select (continue on the latest unlocked stage; SEL resumes the stage in progress) with saves: slot 0 best score unchanged, slot 1 open-stage count, slots 2-3 par-star bits; old 1.0 saves keep working and open the 8 old stages. Every par is the BFS optimum over the full state (gems, cracked ice, holes and blocks); `glacier_slide_test.cjs` reads LV/PAR from the committed cart, re-solves all 40 stages, plays each solution through the committed WASM module, fuzzes against a JS model and checks the saves; registered in `tools/check_console_web.sh`. Version 1.1.0 (110); no web module rebuild. Open: STORM EYE (24) is softer than stages 21-23 and PATCHWORK (35) has a first move whose only exits are a hole or B; both need a hand redesign.

## Steamworks Overhaul: Challenge and Performance (user-requested 2026-12-19)

1. **Why.** The user's verdict after the 30 chambers and their follow-ups: Steamworks "still has performance issues
   sometimes", and "It's just not fun. It is not challenging. Half of the puzzles are just clicking on two valves in any
   order to fill a hole." Every chamber passes its bot tests and mash controls, so those tests do not measure challenge.
2. **Audit.** Classify all 30 chambers by the decision each asks for (an order that matters, timing, a scarce resource,
   a trap, routing, a chain of reactions) and list every chamber that is order-free or only two valves.
3. **Redesign.** Rebuild around mechanics that force decisions: a scarce clay and dig budget with trade-offs, reactions
   whose order matters (water and lava make steam or stone), timed gates, chains, and traps that punish the obvious
   move. Give it a real difficulty curve, with breathers marked as such. Fewer, harder chambers beat 30 easy ones.
4. **Tests.** Every chamber that is not a breather gets order-swap controls (its solution with the valve or dig order
   swapped must lose) and obvious-play controls, alongside the mash controls. A challenge review, playing like a
   person, comes before the bot sweep.
5. **Performance.**
   - Reproduce the slowdowns on the user's device and browser, and check whether it ran wasm or the wasm2js
     fallback.
   - Cut the dig-tick peak; `render.ember` rebuild_terrain_spans is about 350k of the 712k units.
   - Cut the cost of settled pools that keep shimmering.
   - Set a ms-per-tick budget on wasm2js and a slow device, not only the 2,000,000-unit ceiling.
6. **Schedule.** Starts after Romi's Castle. It folds in the open playtest follow-ups (2), (5), (12), (13) and (14).
7. **Global Scoreboard.** The Steamworks board lands with this overhaul, so its metric survives the redesign: board `main` =
   chambers cleared plus par stars, or the overhaul's own skill metric; tag in save slots 58..63 after checking its saves.
   See "Global Scoreboards for Every Game".

8. **Status 2026-12-23 (branch feat/steamworks-overhaul).** Built on the pressure simulation: 21 chambers in three acts (19 after the finish round below)
   (chamber 6 of the plan was dropped, chambers 1 and 2 are breathers). The plan is `docs/planning/plan_STEAMWORKS_OVERHAUL.md`.
   - Rules changed by the challenge review: a clay placement is one lump that costs 4 whatever its size; a chamber can set its own
     hold time (`hold(n)`); chambers 15 (hold 90), 18 (copper kettle) and 19 were tightened; savery heats harder.
   - The player sees the physics: brass pressure gauges on closed spaces, a lift line where the pressure would stand the water, signs for
     BURST, SPILLED and STEAM LOST, a info bar with HOLDS or BEARS for the plug under the cursor, a HINT in the pause menu, par moves and
     time, marks up to 1000, stars 1 to 3, undo (SELECT tap) and instant restart (SELECT hold), and a blinking STUCK note after 2 s idle.
   - The Steamworks board is `main` = the sum of the best marks of all chambers (tag in save slots 58..63, shared overlay v3, the cart's
     own palette). Old 30-chamber saves are converted in place (their stars shown as OLD STARS, act 2 or 3 opened, one note).
   - Tests: `console/tests/steamworks_test.cjs` (cart equals reference; every solution wins, every try loses; human-hands runs; dull players:
     open everything, dig everything, plug everything, wait, known exploits, random players; console ABI with real masks and saves),
     `console/tests/steamworks_bots/` (`chamber.cjs`, `dull.cjs`, `sweep.cjs`, `diff.cjs`, `pics.cjs`), pins in `steamworks_pins.json`.
   - Open design problems of the first build, kept as `open` marks in the reference and printed as OPEN by the test (all closed or parked by the
     finish round below): chamber 10 (one_bang) and 11 (water_lock) are parked; chamber 17 (savery) was reworked; chambers 9 and 12 were
     reworked in the fix round and keep smaller open points (see TODO.md). The 900k per-tick cap is missed on several chambers (worst 1.23M units with drawing; the 2M limit is not
     near). Missing: the whistle and rumble sounds, the quiet-frame render skip, the handheld run of the final build.
   - Fix round 2026-12-23 (after a blind play-through of all 21 chambers; user wish: steam pressure pushing other fluids, which the
     pressure simulation already does and chambers 4, 8, 9, 13, 16, 17, 19 teach). DONE: the goal meter works in every chamber (`gl_pct`
     is set by `sim_goals_update`; percent bar with a letter for every goal, label under the basin, gold at 100, the wheel says `done` and
     shows the pressure it needs, a ring at the right end of the bar fills over the 60-step hold; a test reads it through the console ABI).
     Chamber 17 starts at rest (no copper that touches gas is cold at the start) and C is needed; chamber 12 has one small tank of lava, so
     the fire must get its lava before the seal (B, then A); chamber 11 starts with a dry bend and a standpipe at its end (no SPILLED on the
     winning line, B first and the dig later than about 2 s loses); chamber 9 has a spout valve A and a pressure goal (28 oil in the cup,
     then shut A so the tank holds pressure 20). The idle test now compares the grid; a take back clears the old sign. Small: oil is drawn
     as a brown body, the lab pause menu says NO HINT IN LAB, chamber 13 is called WHEEL FIRST.
     (Superseded by the finish round below: ONE BANG is out of the game.)
   - Finish round 2026-12-23 (main session decisions). (1) ONE BANG (any wait wins) and WATER LOCK (a one-in-two guess with free order) are
     taken out: their level sources are kept in `console/tests/steamworks_ref/parked.js` (not loaded by `levels.js`, no test plays them) and
     their analysis stays in TODO.md. The game has 19 chambers, numbered without a gap (old 12 to 21 are 10 to 19): hints, stars (57 at most),
     the board `main` (at most 19,000) and the level-select pages (10 + 9) follow `NUM_LEVELS`. Saves: slot layout unchanged (stars from slot 2,
     marks from slot 24), new magic; the unreleased 21-chamber build is converted (each chamber keeps its stars and mark, the two parked ones
     are dropped, the open count shifts); the released 30-chamber save is converted as before (act 3 now opens at chamber 11). (2) Chamber 15
     (PULL, THEN PUSH, was 17): one copper cell cools the vessel, so the suction needs about 4 s and C, A, B pressed quickly loses; waiting for
     the gauge to fall wins; C, B, A at half a second still wins (2 of 6 orders). (3) Chamber 9: the layers of the tank tell the three windows
     apart (gas, oil, water); no text. (4) The order was checked with the dull-player tool (orders that win and random wins per chamber,
     gap 15 and 30 steps); the opening stays: two breathers, then LEVEL BEST (3 of 6 orders, 0 random wins) and COLD PRESSURE (a real order).
     No change of order, nothing was clearly better. (5) feat/urgent-fixes was merged (26 games, ROOM 404); the unit pins were measured again.

## Romi's Castle: New Flagship Cart With Four Wings (user-requested 2026-12-19)

The user asked for a new game called "Romi's Castle" and, when asked which styles the library lacks, chose
all four gaps ("do all of these"), and asked that the rhythm one be a piano-tile game, paraphrased here so the
word lint can read this section: light and dark tiles laid out like a piano keyboard. Romi is the hero, and Romi
is a fairy (user, 2026-12-19).

1. **One embedded cart, four wings**
   - `console/carts/romis_castle/` (bundle `console/carts/romis_castle.ember`). Romi is the player character
     in every wing. The castle platformer is the hub; each wing awards a crest, and the finale needs all four.
   - Saves: one 64-slot layout shared by every wing, with spare slots left free.
2. **The wings**
   - *Castle platformer (hub):* side-view run-and-jump exploration, room by room; new abilities open locked
     wings; enemies, secrets, save rooms and bosses.
   - *Rhythm hall:* piano-key lanes scroll toward a hit line; dark keys must be hit on time and light keys
     never. The mechanic only: original name, look and music, nothing taken from any existing tile game.
   - *Castle defence:* place walls, archers and traps on the ramparts against waves, with upgrades between nights.
   - *Shoot-'em-up:* a scrolling shooter over the castle towers with power-ups, patterns and bosses.
3. **Process**
   - A read-only design workflow first (beat clock, lane mapping, frame cost per wing, save layout, the
     apostrophe in the title, Docs Insert fuzz time), then the hub and saves, then one wing per step.
   - Every wing gets its own bot test that plays it through the console ABI, with mash plays as negative
     controls (near misses reported) and no outcome depending on entry parity, and its own review. A wing
     that fails its second review is locked in the hub and queued, not flattened.
   - New-cart checklist: the Updraft PR (#40) file list: bundle, CMake embed, headless/live/QEMU scripts,
     the cart name lists in the tests, the Docs Insert fuzz pin, docs UI, leaderboards, the gate block,
     the market index, the cart guide list, and the rebuilt web modules and docs bundle.
4. **Plan** (`docs/planning/plan_ROMIS_CASTLE.md`, revision 2 after its review)
   - The trimmed scope is the default (22 hub rooms, 8 defence nights, 2 shooter stages), because the measured
     budget of the fuller draft exceeds the fuzz-time size ceiling; the defence wing is named the Lantern Wall.
5. **Progress**
   - Step 1a done: a title-only stub (NEW GAME shows "TO BE CONTINUED"; SELECT opens the `main` board from tick 2 of a
     cold boot), the save layout with its checksum, the input layer, registration everywhere (checklist items 1-19 and the
     `console-romis-castle` CI job) and `romis_castle_test.cjs` in the gate's third wave.
   - A6 is a go: a scratch bundle padded to 450,022 bytes with real code compiles in 285 ms (wasm), embeds in both web
     modules, boots under QEMU aarch64 and fuzzes in 1,458 CPU-s (2,534 for 492,665 bytes of code). Numbers and the small
     deviations are in `docs/planning/plan_ROMIS_CASTLE.md` section 16.
   - Step 1b done: Romi's 16-frame bank (drawn over every real background; renders in `docs/planning/romis_castle_renders/`),
     the intro, options, wing select, the title and castle tunes and the SFX; the hub engine at its final physics, rooms
     G0, G1 and H0 with the Foyer's save lantern and a sealed arch, the pause menu and the map; the erase prompt now needs
     A held for 90 ticks on YES; the test harness `romis_castle_bots/lib.cjs` and a hub section with 0 wipes across the
     whole mash family. Numbers and deviations are in `docs/planning/plan_ROMIS_CASTLE.md` section 16.
   - Step 1b review fixes (2026-12-20): the G0 Dustling turns at the hedge, the room-name card and toasts moved to the HUD band,
     room flips spread over two frozen ticks, a dim lantern until first used, jump buffer 6, the wake point from the saved
     rooms, and the Docs Insert fuzz made 9.5 times cheaper (a quadratic regular expression in the test helper); details in
     `docs/planning/plan_ROMIS_CASTLE.md` sections 9.2 and 16.
   - Step 1b second review fixes (2026-12-20): the G0 Dustling now patrols x 0..28, west of every landing of the hedge jump, so the
     correct jump is never hit and the fight is a separate decision after landing; a press made on a frozen flip tick fires on the first
     live tick; the two flip ticks are even (about 25-26k units, 7.4 ms or less on wasm2js); Romi wakes in the intro when A finishes the
     typing; stale text corrected. Details in `docs/planning/plan_ROMIS_CASTLE.md` section 16.
   - Step 1b third fixes (2026-12-20): every room edge gives 30 ticks of i-frames and G0's Dustling keeps clear of the west door; the hedge moved two
     tiles east so the landing strip is 19 px deep (LEFT let go up to 12 ticks late is safe); the flip and per-tick budget controls read the flips from the
     room changes; a mash-walker margin report; G1's top rung is queued for 2a. Details in `docs/planning/plan_ROMIS_CASTLE.md` section 16.
   - Step 2a done (2026-12-20): the four abilities (Flutter and Glide granted at shrines, Dash and Hover in code), the seven enemies, rooms G2, H1, H2, H3, B2, L1, L3, L4 with the Flutter and Glide shrines,
     the map scroll, lantern 2 and a sealed Glasskey door; `romis_castle_hub_test.cjs` (a JS replica of the physics equal to the cart over 9,366 ticks, an enumerated reach search with cart replays, a
     search-based route bot from TITLE through Glide with a save and resume, controls with margins, a lag and offset sweep); the fuzz re-measured (about 470 CPU-s projected at 435 KB); bundle
     141,495 bytes. Numbers, deviations and the open lag-4 item are in `docs/planning/plan_ROMIS_CASTLE.md` section 16.
   - Step 2a review fixes (2026-12-20): the QEMU hub spec (the clean hash is `1b77cacf`), L4's ping-pong and Glide bypass (the shelf is 7 tiles up; an edge-cell lint; per-gate graph assertions), Guards that face Romi and lunge, tougher Rattlepots, a real
     control family from entity-keeping starts, the B2 safe point, the gate cut from 10 min 12 s to 8 min 42 s and the hub test split in three parts. Open (TODO): the lag-3 and lag-4 sweep, the per-tick headroom over the wasm2js cutoff, L1's web being a lesson only, L4's second stack. Details in `docs/planning/plan_ROMIS_CASTLE.md` section 16.
   - Step 2a redesign (2026-12-20, after the second review rejected the first fix pass): the Thimble Guard rebuilt (a 20-tick tell from 56 px, wary and spent states so each approach earns one opening, damage only while open, facing at any height, the patrol-limit ratchet fixed), L1's webs now gate the jump until burnt, H3's Rattlepots aim their hop at where Romi stands, B2's pit is five tiles wide and its safe point snaps to a floor, the hub test is 17 parts of at most 90 s plus a lag/offset sweep (default {0,2,4} x {0,1}, full 0..4 x 0..15), the bot fights by reaction, the tick bounds are back at 28,000 (play max 25,384, flip max 26,115) and every new control has a recorded mutation that fails it. Full mode (105 jobs): 88 pass; not met, reported and not relabelled (TODO): L4's two guarded stacks (and with it every lag 1 sweep cell, s16..s31), B2 as a real decision (its full-mode walker control wins 6 of 32), I5 from H2's west door. Details in `docs/planning/plan_ROMIS_CASTLE.md` section 16 "Step 2a redesign".
   - Step 2a fix round 3 (2026-12-20, after the two reviews of the redesign): the five binding room rows restored (no breather labels), L4 rebuilt with a floor guard, a five-tile stack guard and a Flutter-only leak scan, an H2 pillar so the guard cannot be passed, guards that re-aim at Romi and see farther (I5 up to 20 ticks of latency on H2 east and L4 floor), the sweep passes 80 of 80 full-mode cells with 0 deaths, play ticks cut to 27,785 units at most. Open for the user (TODO.md): B2's run-up window against walkers (part k full mode fails by design), L4's second stack (options A, B, C), sign-off on the new Guard and Rattlepot numbers, H2 west-door I5, the H3 positive leg. Details in `docs/planning/plan_ROMIS_CASTLE.md` section 16.
   - Step 2a fix round 4 (2026-12-21, after the two reviews of round 3; step 2a is NOT done): the Thimble Guard is a solid body and H2 is a two-tile tunnel under a pillar (a LEFT-held A or A+B rhythm reaches L1 in 0 of 42 runs, was 41 of 41; the round-4 claim that the west landing is outside the guard's reach was false: the tell starts inside the 30 px reach, see round 5); guard I5 is a grid of lag 0..4 x total latency {0,4,8,12,16,20} with a step-back member (identical to the standing member on H2 east and L4 floor, so 26 distinct cells run twice; the model was narrowed and fails when it steps back, see round 5); a Flutter shrine is learned by kneeling (UP held 40 ticks, standing still) so a masher or blind walker is not taught by chance; plan 2.5 numbers corrected (wary within 80 px, lunge 60 px/s). Open for the user (TODO): L4 has one stack, not two (options A glide gate into L3, B roof or spike cap over a second stack, C change a plan 2.3 number); the H3 plank-drop play is not built (no tested positive leg); B2's pit is unchanged and the kneel is the only guard against a blind walker (sign-off on the kneel, or the pit changes); a random legal walker (N60 s11) kills the H2 and L4-floor guards in full mode (hit points 2 to 3, or a longer rest: your pick); H2's mote may be tanked; I4 one-tick facing flip; L1-PIXEL-SENSITIVE; the L3 main-path drip.
   - Step 2a fix round 5 (2026-12-21; step 2a is NOT done): L3 holds the glide-only far shelf, L4 two guarded stacks, B2 redesigned with a kneel rider; H3, the H2 guard fairness items and the full-mode budget remain open. Details in `docs/planning/plan_ROMIS_CASTLE.md` section 16.
   - Next: a second look at the 2a rooms after these fixes, then step 2b (the Castle complete and the scope decision point).

**Series decision (user, 2026-12-21: "yes you should be doing them one at a time. Release them as four seperate games in one \"series\"").** Romi's Castle stops being one cart with four wings. It becomes a series of four separate games, built and released one at a time: (1) **Romi's Castle**, the Castle platformer (the hub's 22 rooms, 4 abilities, 2 bosses), released as a complete game with its own ending; (2) Glasskey Hall, the rhythm game; (3) the Lantern Wall, castle defence; (4) Spire Flight, the shooter. Each later game is its own cart, cart id, save and leaderboard, and starts only after the one before it ships. Step 2a is unchanged. Step 2b becomes "the Castle complete and released": it needs an ending that needs no wing crest (the Gloam finale as planned needs all four), a decision on the wing doors (sealed doors that name the coming series games, or no doors), the Castle-only leaderboard (`main`), and a size budget re-derived for one game rather than four. Steps 3-6 become the plans of the three later games. The launcher and the Market get a way to show the four games as one series.

**Playtest feedback (user, 2026-12-21, on the branch preview):** "the first three levels do not have enough variation. it is sparse, monotonous, plain and boring style background and arangement. Needs more depth, more hazards, more routing, more horizontal and vertical variation in various directions. Just needs.... MORE. right now it is just climb climb climb climb." The first three rooms are G0 Moat Garden, G1 Garden Gate and H0 Foyer. The feedback sets a room-richness standard for every room of the series. Each room needs: visual depth (layered backgrounds, decor, light, more than flat tiles on a plain fill); routes that run both across and up and down, not a one-direction climb; more than one way through, or a side path with a reward; hazards that ask for timing or a choice; and a layout unlike its neighbours. The work: a design pass with before-and-after renders of G0, G1 and H0 plus the visual style, signed off by the user before it is built, then the same standard applied to every 2a and 2b room.

**Playtest 2 (user, 2026-12-21, on the device and the preview, build 719f05c):** "Played some more romis Castle and it is pretty fun, but the top rooms exit kills you, and the little knight guys are too hard to time the kill on and not very clear on how they work. Also where the hell are the keys". Findings so far: (1) the exit deaths are being reproduced over every edge transition, with a regression sweep; (2) the Thimble Guard only takes a hit in a 26-tick open window after its lunge, while a bolt from 48 px needs 24 ticks to arrive, so the real input window is about the 8-tick thrust; a hidden rule also makes it skip its next opening when it sees a cast; the redesign target is a long, unmistakable opening, no hidden rule (or a visible one), a teaching encounter, and mashing still losing; (3) nothing in the game is a key: the title's wing select shows three padlocked wings ("GLASSKEY HALL / KEYS AND LIGHT"), the intro says to light four crests, and the Rattlekey enemies are living keys, so the player hunts for keys that do not exist. Under the series decision the Castle needs its own goal shown in the game, the padlocked wing cards gone or reworded, an intro for the Castle alone, and an ending of its own (options go to the user). Investigation results: a folder outside the repository (exits.md, guard.md, keys.md and their patches).

**Room-richness v2: the user's decisions (2026-12-21, after the before/after sheet):** (1) "Build v2": the v2 G0 Moat Garden, G1 Garden Gate, H0 Foyer and restyled G2 (stone-wall backdrop, moon and towers, platforms brighter than the wall, red only for harm; each room crossed sideways with two routes) are built after round 5 and the playtest-2 fixes, and every other room is then held to the same richness checklist (design notes and renders: a folder outside the repository, draft cart romis_castle_v2draft.ember). (2) "Accept 5 frames": a room change freezes 5 frames (about 83 ms) instead of 2, so the layered decode spreads over four ticks; revisit only if it feels bad on the device. (3) "Gentler": the first room's moat bramble has thorns only right above it, so any normal jump clears it. Defaults taken without asking (the designer's recommendations): the Paper Kite stays as G0's high timing threat (it can only touch the last climb), mote 0 moves into G0's moat on the lower route, Dustling A stays on G1's upper route as the first fight, the size is freed with the available trims (about 1.7 KB of comments, about 600 bytes of tower and tree art, about 190 bytes from one shared balustrade). Open: the main cart test (romis_castle_test.cjs) needs its tutorial walkthrough rewritten for the new rooms (23 checks script the old layout); the wax drip's warning (about 23 frames) and the wall and light levels get a device check.

**Romi's Castle: fix round 6 (2026-12-21) and what stays open.**

**Round 6 results (default mode all green except where listed).** Built: the cast-tick cost cut (a small-frame bolt foe test and foe loops that stop at the room's entity count); the Thimble Guard's stuck spear from the playtest-2 diagnosis (one 20-tick tell, a 60-tick opening while the spear is stuck, a visible 124-tick red alarm instead of the hidden wary and spent rules, the LET IT STRIKE and WAIT OUT RED toasts, PRUNE_N 32); GUARD_LAND (the guard tells only at a Romi who has stood on its floor 24 ticks, so a Romi who steps away from the H2 west landing is unhurt); the H1 snail patrols shortened so each plank has a free end and the route bot's leap foe-reach cap 12 (the route used to lose 5 hearts and die in H1; now 0 deaths and at most one heart in any room); L4 I5, the 20 px I2 check and `leaveStack` restored with the kneel rider; hub parts m, n, o; an L3 positive leg and no-wait control; the toast and west-landing controls; wall-clock median 4 ms. Every control but one was shown to FAIL on a scratch copy with its fix removed (the alcove-plank mutant still leaves part m passing, so that single control is NOT proved; see plan 16 "Step 2a round 6").

**Open, with measurements, for the user (not decided here).**
- **L4 unsafe stack I5 fails by design (L4-CHOICE-NOT-REAL).** The west stack's guard stands 8..15 px from every landing against a wall, so no spot 28 px or more away exists and the intended play cannot kill it unhurt (130 of 130 cells: all five players; 26 of 26 was first written and was wrong). The east stack's guard is 44..48 px from every landing, so it is scenery. Options: (a) make the east guard patrol onto the landing band so the choice is real, (b) widen the west stack so a standing spot exists, (c) waive I5 on the unsafe stack and call it a pure hazard. A design call.
- **H2west: walkers take the secret unhurt (full mode: walker N4 s7, s9, s10, s13, s16 and N15 s13, s15).** Measured with GUARD_LAND removed too, so it is not the grace. Options: guard HP or rest, or whether the mote may be tanked (the mote is 52 px from the west landing).
- **H2west mote pickup tick costs 28,482 units in full mode (walker N4 s9, tick 336)** against the 28,000 bound: the base tick is about 24.3k and the pickup's `sv_commit` adds about 4.2k. Options: split the commit over two ticks (a save-consistency risk), or cut the H2 west base cost.
- **Segment budget at lag 4 (parts s4, s5): "Flutter to the second lantern (L3)" took 3633 and 3634 ticks against the 3,600 bound at round 6 (3617 and 3618 were first written from an earlier snapshot). FIXED in round 7: the bot, not the room (see round 7 below).** Cause measured: the H1 snail patrol shortening (80..86 and 44..52) lengthens the bot's hunt of the second snail at lag 4 by 352 ticks (3281 with the old patrols). The old patrols fix s4 but lose 2 hearts in H1 on the route (my own one-heart-per-room bound fails). Patrol table (snail 1 / snail 2 -> s4 ticks, route hearts in H1): 80..86 / 44..52 -> 3633, 0 hearts lost beyond 1; 80..92 / 44..52 -> 3247, 2; 80..96 / 44..52 -> 3249, 2; 80..100 / 44..52 -> 3281, 2; 80..100 / 32..52 -> 3281, 2; 80..86 / 32..52 -> 3729, ok; 80..86 / 44..60 -> 3631 but the route dies 12 times; 80..86 / 36..44 -> 5345. The bot, not the room, is the next place to look.
- **H3 plank-drop leg (H3-ROW-NOT-BUILT):** no model passes; not built.
- **Room richness (ROOM-RICHNESS-OPEN):** held for the v2 build the user chose; L3, L4 and B2 to be held to the checklist afterwards.
- **B2 Kite wait barely matters, and the shelf mash can reach the dais:** a design call.
- **H2 west landing geometry:** the landing is inside the guard's reach; GUARD_LAND (24 ticks) is a partial fix.
- **Blind spear caster, residual risk:** a Romi who casts while a guard's spear is stuck cannot see the alarm until the bolt clinks. Options: (a) the toast (done), (b) the whole thimble turns red, (c) unseen casts during a jab (breaks the metronome bound).
- **L1 pixel sensitivity, the exits patch (a folder outside the repository, B2 safe point and thorn loop) and the keys patch (`keys.patch`): not applied.**
- **The guard's new row text and numbers (tell 20, open 60, rest 30, hide 124, bang 24, land 24) need the user's sign-off.**

**Romi's Castle: fix round 7 (2026-12-21, after review 6) and what stays open.** Only the route bot and the docs changed (the cart, the modules and their stamps are as at round 6).

- **Fixed: parts s4 and s5 (the lag-4 segment "Flutter to the second lantern (L3)").** The cause is the bot, not the H1 snails: its leap run-up used a pixel-exact tap loop (`walkTo` until `floor(px)` equals the target), which at lag 4 overshoots and re-taps for 100 to 600 ticks per leg (measured with a per-leg log: walks of 249, 321, 354, 374, 392, 405 and 627 ticks on 10 to 40 px). `walkTo` now takes a tolerance and `tryLeap` stops within 1.5 px when the lag is above 0 (a leap is searched again from the exact position and pixels beside the stand are tried, so the takeoff needs no pixel-exact stand); at lag 0 the route is byte for byte the same (part d: 5,216 ticks, 0 deaths, play max 24,755, flip max 27,202). Results seen: s4 3,461 and s5 3,462 ticks (bound 3,600, not raised); s0 to s3 and the 16 lag-4 full cells s64..s79 PASS. Mutation: the previous `walkTo` (the committed code before this fix) FAILS s4 at 3,633 ticks. The patrol table above stays as measured; the H1 patrols were not touched.
- **Measured and left for the user (no cart change, nothing waived).** (1) L4 I5 on the unsafe stack and L4 safe I2 in full mode (tell from 42.5 px against the 44 px bound, closest landing 46.0): both belong to the L4 choice (options a, b, c above; hold-the-post during GUARD_LAND was tried on a scratch copy: it moves the safe stack to tell from 46.0 and closest 49.5 in default mode, but the unsafe stack then gets 3 landings against the 5 the check needs, so it changes the L4 climb and goes with the L4 decision). Part n therefore stays red in both modes: CI job console-romis-castle fails on hub:n until the L4 call is made. (2) H2 west landing: a Romi who lands 16.6 to 23.6 px from the guard and steps away on the SEEN tell is unhurt only up to a total latency of 10 ticks (hurt 16 of 16 at 12 to 20); with the guard holding its post during GUARD_LAND (scratch copy) it is unhurt to 10 and hurt in 1, 8, 12 and 16 of 16 at 12, 14, 16 and 18. The landing is inside the 30 px reach by geometry (16.6 px at the nearest), so the options are: move the guard's patrol limits east or the shaft west, or lengthen the tell when Romi starts inside the reach (the playtest asked for one tell length). (3) The H2 mote from the L1 shelf: RIGHT off the shelf, LEFT, B on a period takes the mote in 120 of 120 runs with no heart lost in 80 of 80 where Romi moves within 24 ticks: options are the chalk and mote on the guard's east side, or the user's written statement that the mote may be taken without the fight. Part l full shards 2, 4, 5, 6, 7 stay red (not re-run this round: the cart and test are unchanged). (4) The 28,482-unit mote pickup tick (walker N4 s9, 6.99 ms on wasm2js): options are cutting the H2 west base tick or splitting the save commit. (5) GUARD-SLOW-METRONOME-WINS: a fixed-period B press, 36 to 48 px from the guard and never looking at it, kills the H2 guard with no heart lost in 4 of 4 phases at every period from GUARD_HIDE (124) to 320 ticks; periods 100 to 123 never win. The rule was sized to the control (the longest member is 120). Options: a cast outside the thrust and stuck states that the guard answers with a lunge that reaches the caster, a longer alarm that grows with each miss, or a shorter open share of the cycle. Until the user chooses, the metronome members are not extended (they would fail the part), and the constant pin `GUARD_HIDE > 120` is the only check. (6) H3 plank-drop leg, room richness v2 (G0, G1, H0, then L3, L4, B2 to the same checklist), B2 Kite wait, the H1 plank-drop trap (DOWN+A from x 40..50 hurt 20 of 20), the guard residuals (a hopping Romi is never attacked, LET IT STRIKE shown to the wrong player, a 1 px shield bar, retreat to the door exits the room) and the vacuity check that is off in sharded runs: all queued, none built this round.
- **Corrected in the docs:** plan 2.2's H2 row (the stuck spear replaces the 18-tick window and the strike from behind; the six guard numbers await the user's sign-off), plan 8.9's part list, plan 16's m shard 7 note, the route (5,216), s4 and s5 (3,633 and 3,634 at round 6), and L4unsafe I5 (130 of 130).
- **Honest status:** step 2a is NOT done. Seen this round in default mode: parts a to m and o and s0 to s5 PASS, part n FAIL (1, the L4 call).


**Romi's Castle: playtests 2 and 3 on the ANS13 (2026-12-21) and the device-draft line.**

The user's decisions after playtest 2 are recorded verbatim in TODO and plan 16:
- the ending is The Throne;
- keys are added without redesigning rooms, with padlocks only where a key really opens something;
- the Glasskey door stays as the game-2 link, with no padlock and a balcony reward;
- the guard's mash-then-rest case is accepted.

Playtest 3 showed the draft fails the player on clarity:
- The build ends after two gifts and six stars with no notice; the star count read 5.
- Every visible arch looks locked and nothing opens it.
- Key-shaped enemies stand in front of one arch.
- Entering B2 from H1 with RIGHT held costs a heart.

The fix is draft 3, built off-branch and installed on the device for the user:
- a real key and door with a reward;
- the Rattlepot redraw;
- the Glasskey teaser;
- an end-of-build card and a pause goal line;
- a safe B2 entry.

The sweeps that missed the B2 heart counted only deaths and double hits. From now on the edge sweep reports every entry that costs any heart.

Order from here:
1. Port draft 3 and the room-richness v2 rooms onto feat/romis-castle.
2. Take L4's two-stack row and H2's west approach, which have failed two or more review rounds, to the user with renders and options.
3. Only then run another review round.

Port of draft 3 (2026-12-22), done on this branch (plan 16 "Port of draft 3"):
- origin/master merged first; the draft's cart ported with three branch fixes kept (the guard landing delay `GUARD_LAND`, the shorter H1 snail patrols, the cheaper bolt box), the wall fix and its stone test, the Banner Hall doorway fix (addendum 4: the pots sleep in the west doorway; draft 3c is the reference), `PRUNE_N` 24 for the one H2 tick over budget, and the comments trimmed so the cart is 195,467 bytes (pin 196,000).
- The core test was rewritten for the v2 G0, G1 and H0: each old check kept its meaning, and the checks that had gone empty now measure something (the Kite, the pinned hedge window 80 to 94, both G1 doors, five frozen flip ticks).
- The edge sweep runs in parts a to d plus the modes foes and glide, prints the crossings that cost any heart, and pins that H1 to B2 costs none.
- The CI job is split into three; no test was cut.
- Red until the user decides, never waived: L4's two guarded stacks (hub part n) and H2's west approach (a guard 17 to 23 px from the landing). Options are in the TODO and in the plan, with renders in a folder outside the repository

## Procedural Music: Modern Generation Techniques for `vary` (user-requested 2026-12-20)

1. **Why.** The user asked for more advanced, more modern ways to generate the piano rolls that `vary` produces
   ("when we do the scramble"), with research into recent music-generation techniques, while keeping the music API
   the same. They want to apply the techniques to Last Ember, the endless runner.
2. **Today.** `vary_generate_bar_sec` in `console/core/console_music.inc` rewrites one written 16-step bar at a time
   with fixed rules. `scramble` shuffles the bar's pitches or swaps its 4-step cells and snaps strong beats to the
   chord; `motif`, `ornament`, `fill` and `drift` are similar per-bar edits. Nothing remembers earlier bars, there is
   no phrase structure or tension arc, and nothing is learned from a style. The web Music tool holds a byte-for-byte
   JS twin of this code (`varyBar` in `web/console/music_kit.js`, pinned by `console/tests/music_kit_test.cjs`) and its
   own generator for new piano rolls (`generate`, `reroll`); both are in scope.
3. **Research (done 2026-12-20).** `docs/planning/research_MUSIC_GENERATION.md`: six ranked changes, designs,
   stages S0-S8 and 8 questions for the user (its section 10). Sound is judged by ear: a listening review comes next.
4. **Constraints.**
   - The API stays the same: `vary LANE every X [for Y] [mode M] [seed S]`, `music_vary()`, and the tune, `section`
     and `order` syntax. Better output behind the same modes is the goal; any new mode number is an addition, never a
     change.
   - Output stays deterministic across x64, ARM64, wasm and wasm2js: integer math and the seeded RNG only.
   - The core and its JS twin change together and stay equal bar for bar.
   - Each generated bar has a fixed cost bound inside the audio tick, and any tables or weights have a byte budget.
   - A varied bar stays recognisable as its written bar.
   - `console/tests/music_kit_test.cjs` pins are changed on purpose, after a listening review, never just re-pinned.
5. **Last Ember.** Apply the chosen techniques to its `title`, `play` and `storm` tunes so the music grows with
   distance and speed and does not loop audibly, keeping its `< 20,000` golden hash parity.
6. **Tests.** Property checks in `music_kit_test.cjs`: determinism per seed, scale and chord membership on strong
   beats, a similarity band to the written bar, no exact repeat within N bars, and the per-bar cost bound.
7. **Schedule.** The code waits until Romi's Castle merges (it rebuilds the web modules PR #57 rewrites). Side
   findings in TODO.md: Sunward's victory fanfare never plays; Last Ember's tier-3 key stays +1 (question 7).

## Global Scoreboards for Every Game (user-requested 2026-12-20)

1. **Why.** The user asked to add the global scoreboard to the endless runner, Last Ember, and to every other game
   that lacks one.
2. **Have one.** `ember_pinball`, `cinder_run`, `blaze_maze`, `ridge_run` and `updraft`.
3. **Missing.**
   - Console carts: `last_ember` (first), `ember_pong`, `iron_crater`, `tidewatch`, `sunward`, `steamworks`,
     `mosskeep`, `homefire` and `warmlings`.
   - Market carts: `glacier_slide`, `star_hopper` and `ember_spark`.
   - Romi's Castle already plans its boards (`main`, `keys`, `wall`, `flight`) in `plan_ROMIS_CASTLE.md` on
     `feat/romis-castle` (PR #57).
4. **Metric.** Each game needs a score that rewards skill and cannot be farmed: distance for runners, a points or
   time score for arcade and puzzle games, and a run or completion score for the explorers and the life sim. The
   chosen metric per cart (built on `feat/scoreboards-every-game`, 2026-12-20; every cart has one board `main` unless
   noted, and the tag takes save slots 58..63 unless noted; each score is final at the moment named, and a run posts at
   most once):
   - `last_ember`: `g_score`, final at the hit that ends the run. The longest idle run seen ends in 354 ticks.
   - `ember_pong`: a 1P win only, scoring tier (1000 / 2000 / 3000 for the three AI levels) + 150 per point the AI did
     not score + 5 per second under the tier's `LB_TIME_PAR_SECS[g_opt]` of unpaused play ticks (`g_match_ticks`, reset
     by every match, so a rematch counts only its own ticks). A loss or a 2P match never submits. The pars are measured
     (2026-12-21, user: "Measure first"): simulated practiced players (a seeded model: 6, 8 or 10 ticks of latency on
     the ball, a smash 30% of the approaches) played until each tier had 36 wins (36, 60 and 160 seeds), whole seconds:
     SPARK P50 83, P75 97, fastest 36, slowest 157; FLAME P50 437, P75 499, fastest 191, slowest 862; INFERNO P50 413,
     P75 529, fastest 223, slowest 854. A first-time model (14 ticks of latency, no smash) wins SPARK 27 of 32 and
     neither upper tier (0 of 32 each), so practiced players are the ones who post there. Rule B: par = min(P75
     rounded up to 5 s, fastest win + 199 s rounded down to 5 s), so the fastest measured win of a tier earns under 1000
     speed points and, in that simulated sample, no speed bonus lifts a win over the next tier's base (a real win faster than the fastest simulated one can; nothing in the formula caps it): `LB_TIME_PAR_SECS = [100, 390, 420]`. The
     median practiced win then scores 2035 (SPARK), 2450 (FLAME) and 3450 (INFERNO). The clamp makes FLAME's par
     (390) fall below its median win (437), so fewer than half of FLAME wins earn a speed bonus; plain P75 (rule A) would
     give 100, 500 and 530 and let a very fast FLAME win score about 1,545 speed points, more than the tier step. That
     choice is the user's; a switch is a recompute from the committed rows (`pars.json`) and a rebuild. The ceiling is
     4050 + 5 x (420 - secs) for INFERNO (about 6,080 at a theoretical 14 s; the fastest measured INFERNO win, 223 s,
     earns 985 speed points). The measurement lives in `console/tests/scoreboards/pars/` (`calibrate.cjs`,
     `human.cjs`, `pong_bot.cjs`) and `console/tests/scoreboards/pars.json`; the Ember Pong spec pins the par to its
     rows and replays the shortest practiced win of each tier exactly. Changing a par after the boards are live
     rescales the scores already posted. **The board ships dark until the user chooses the rule** (A plain P75
     `[100, 500, 530]`, B the clamp `[100, 390, 420]`, or C a capped speed term in `lb_match_points`, the only option
     that enforces the under-1000 bound for real players): `EP_PAR_MEASURED` is 0, a won match scores 0 and posts
     nothing (`chkUnmeasured` in the spec, with a control; every other check runs with the gate switched on). The
     measurement is also not yet checked against real players: the practiced model wins SPARK slower than the first-time
     one (P50 83 s against 49 s, flat shots make long rallies), so players who angle their shots may win FLAME and
     INFERNO faster than the sample; the plan's handheld check (3 matches per tier) and an off-centre practiced variant
     are still to do (TODO). Rule B's FLAME and INFERNO pars come from one fastest seed each (without it 400 and 445).
   - `iron_crater`: the 1P campaign `g_score`, final at game over or the stage 5 victory. 2P never scores. Crates cannot
     respawn, so it cannot be farmed.
   - `tidewatch`: campaign time to the Warden plus relics: 1000 + 10 per second under `TW_PAR_SECS` (3600, not
     measured: the board is switched off in code, `TW_PAR_MEASURED` 0, so the cart scores 0 and posts nothing until it is) of dive time + 250 per relic, posted once per save when the Warden falls (final in `dive_finish`, and
     never lower than the value saved at the kill, so time spent after the kill does not cost points). The
     clock is saved in slot 9 as ticks + 1. While a dive runs it is saved 1,200 ticks (20 s) ahead of the live clock, at
     the dive's start, at every `save_progress` in it and every 1,200 ticks, and the dive's end saves the exact value, so
     the saved clock is never behind the live one: a reload in the middle of a dive can cost up to 20 s of par (at most
     200 points) and can never refund time. That is one file write per 20 s of a dive on the handheld, not one a second.
     A legacy save (progress, slot 9 empty) is untimed and posts nothing. While the board is dark (`TW_PAR_MEASURED` 0)
     the kill saves nothing in slot 10 but still sets the zone unlock bit, so `boss_init` never runs again for that save;
     so the kill always saves a marker (slot 11, `SAV_WARDEN_TICKS`: the campaign ticks + 1 at the kill, none for an untimed
     save; slot 12, `SAV_WARDEN_MASK`: the relic mask + 1 then) and the end of the Warden's dive saves its clock and relics
     (slots 13, 14), and every boot with `TW_PAR_MEASURED` 1 makes the score from those pairs (the larger of the kill's and
     the dive end's, as a flag-on build keeps it, never from relics collected in later dives; it overwrites a stale slot 10)
     and offers it on every boot and title entry until a post is accepted, which clears slots 10 to 14; while the flag is 0 nothing is offered or re-armed. The three dark carts
     (Ember Pong: the speed-bonus rule is not chosen; Tidewatch and Mosskeep: pars not measured) hide the
     `SEL: GLOBAL SCORES` title hint and their title SELECT opens no board (it does what it does offline); the run-end
     screens (Tidewatch's victory, Mosskeep's over and sanctum, Ember Pong's end) do the same. The Warden's score is also saved in slot 10
     where the Warden falls (`boss_take_hit`, so a reload before the dive ends still has it) and again, final, when the
     dive ends, until the board accepts a post of it, and the title offers it again (after a reload or on the way back;
     SELECT opens initials entry, the hint reads `SEL: BOARD <score>` and is the plain hint once nothing is waiting), so
     leaving the victory screen, being offline there or a failed post does not lose it. A post that is still in flight
     when a new dive starts is followed by the cart's own flag (`g_wd_wait`), because a new dive clears the overlay's
     wait: an accepted answer clears slot 10, an error keeps it (and on the title offers it again at once). The dive
     score is not ranked, because zone hopping farms it.
   - `sunward`: the campaign total of the best victory score of each stage, kept in new slots 9..16. A victory raises that
     stage's best and posts the new total; a defeat posts nothing. The stage 7 per-turn +50 is capped at `MAX_TURNS`, which
     lowers local scores on long boss fights. Existing players start at 0 until they replay stages.
   - `mosskeep`: one-time progress built from state (`mk_board_score`: rooms, plates, braziers, steles, relics from the
     `rm_*` done flags and counts, never `g_score`; kills respawn and are not counted), plus 1000 + 150 per heart + 5 per
     second under `MK_PAR_SECS` (1800, not measured: the board is switched off in code, `MK_PAR_MEASURED` 0, so the cart scores 0 and posts nothing until it is) for a sanctum clear. A flame going out posts the state reached.
     The end panel shows `g_score`, which differs from the posted number, so its hint names the board score.
   - `homefire`: four boards, one per dream game (`main` stars, `sheep`, `fireflies`, `pillows`), each the round's
     `dr_pts`, final when the dream ends; a slip (early B, 0 points) never posts. Online, the result card waits up to 20 s
     for SELECT while the score can still be posted (5 s offline, and once it is posted). The tag takes slots 57..62,
     because slot 63 is the save checksum.
   - `warmlings`: the score of a won house including the hug bonus, final at the live end of the house (a resumed result
     never posts; a lost house posts nothing). The tag takes slots 57..62. The results name the posted total: the hint reads
     `SEL: BOARD <total>` online (plain `SEL: GLOBAL SCORES` after a loss), and Cuddle Time's first line is `SCORE`
     counting up to the total, where it used to repeat `MOVES LEFT` (still on the Glints beat).
   - `glacier_slide` (market, 1.2.0): campaign efficiency, the sum over cleared stages of max(10, 100 - 10 * (best moves -
     par)), at most 4000, final at each stage clear. Best moves per stage are in new slots 4..11; a 1.1.0 save migrates
     once at boot. Gems, B resets and replays cannot raise it. The client sends no time, so the board's own tie rule applies.
   - `star_hopper` (market, 1.2.0): the run score `sc`, final in `die()`.
   - `ember_spark` (market, 1.2.0): the run score `sc`, final in `go_over()`.
   - Where the run-end screen shows a different number from the one the board takes (`ember_pong`, `mosskeep`,
     `tidewatch`, `sunward`, `glacier_slide`), the hint there reads `SEL: BOARD <score>` online (`lb_end_hint` in each
     cart). After a post the `POSTED! RANK` banner shows only on the board the score went to.
   - Offline, the overlay draws nothing and SELECT keeps its old job (the overlay shows only when `lb_available() != 0`),
     and most of what the player sees, hears and has saved is as before (checked on the 11 carts against the commit
     before the branch, 2 seeds, 6,000 ticks of random input including SELECT), but not everything: Sunward writes its
     stage bests to slots 9..16 and caps the stage 7 per-turn +50 at `MAX_TURNS`, so a long boss fight scores less than
     it did; Glacier Slide writes best moves to slots 4..11 (and migrates a 1.1.0 save once at boot); Tidewatch writes
     the clock to slot 9 (at the start of a dive, at its saves, every 20 s of a dive and at its end) and, once its par is
     measured (`TW_PAR_MEASURED` 1), the Warden score to slot 10; Ember Pong counts a match clock that is never drawn; and Warmlings' Cuddle Time beat now draws `SCORE`
     where it drew `MOVES LEFT` (2026-12-21, online and offline). The identity check above was re-run on 2026-12-21 for
     Warmlings, Ember Pong, Tidewatch and Mosskeep (6,000 ticks, seeds 1 and 2): the first three are identical and
     Tidewatch differs only in its slot 9 clock; random input never reaches Warmlings' results, so Cuddle Time is
     covered by `chkEndHint` only.
   - Follow-ups: migrate the five v1 carts (`ember_pinball`, `cinder_run`, `blaze_maze`, `ridge_run`, `updraft`) to overlay
     v2 for its per-run latch; measure `TW_PAR_SECS` and `MK_PAR_SECS` (Ember Pong is done above; Tidewatch and Mosskeep
     need campaign bots that were not built: Tidewatch navigation, the drydock economy and the Warden fight, Mosskeep six
     chambers of puzzles, combat and Vael; until then those two boards, and Ember Pong's (its rule is the user's decision; the reviewer recommends option C: cap the speed term in the formula, with plain-P75 pars `[100, 500, 530]` and more wins per tier), post nothing (`TW_PAR_MEASURED` and `MK_PAR_MEASURED` are 0, pinned by `chkUnmeasured` in both specs with a control), and the rule for each par is the
     first-time model's P90 completion time rounded up to 60 s, in `pars/human.cjs`; only the shared helpers exist (`human.cjs`, `completionPar`): the bots, the `*_main.cjs` entry points and the pins are still to write, and a measured par flips the constant to 1 and changes the spec's gate patch); a Tidewatch NEW GAME option on the
     title behind a confirm, so a second campaign can post (a first one is now kept until it posts); and fix Sunward's
     victory fanfare, whose second drum bar holds an invalid `----` (the cue is rejected and never plays).
   - Warmlings' size, decided 2026-12-21 (user: "Increase the size budget tbh, seems arbitrary"): with the overlay and the
     results change the cart compiles to 28,351 ops and 13,887 literal bytes. The budget is raised, nothing is trimmed:
     `WAVE_BUDGET` in `console/tests/warmlings_test.cjs` is 29,000 ops and 15,000 literal bytes and the final cap is
     30,400 ops and 24,000 literal bytes, so wave 4 keeps its planned 1,400 ops (decision 9.9 of
     `docs/planning/plan_CART3_WARMLINGS.md`, which also records the compile times measured on node 22: 107 ms on wasm EH
     (over the 100 ms gate, at machine load 5.8) and 269 ms on wasm2js (about 9.5 ms per 1,000 ops, not the estimated 7),
     against the 100 ms and 350 ms gates of a cart under 30,000 ops; re-measure on a quiet machine with node 26 before
     wave 4 and switch to the 130 / 450 ms class past 30,000 ops: TODO). The earlier trims (a
     single-buffer `lb_submit`, folding the constant `LB_BOARDS > 1` branches; about 315 ops) were not applied.
5. **Constraints.**
   - Reuse the shared overlay and initials entry from `console/carts/cinder_run/scoreboard.ember`, with its offline
     fallback.
   - The tag uses save slots 58..63; check each cart's own save slots for clashes first.
   - Call `lb_submit()` only on a run's end, never unconditionally in `@on_tick`.
   - Keep Last Ember's `< 20,000` golden hash parity.
   - The Steamworks board must survive the Steamworks overhaul, for example chambers cleared plus par stars.
   - Re-bundle the carts, rebuild both web modules and re-stamp, and keep the docs fuzz pins.
6. **Tests.** Each cart's tests cover the metric, a submit at game over only, the overlay opening and closing, and
   offline play.
7. **Schedule.** Starts now (2026-12-20) on its own branch, Last Ember first; the next master-to-Romi merge rebuilds
   the web modules as usual. The Steamworks board lands with the Steamworks overhaul, not before.

## Ember Pocket on the ANS13: Carts on the JIT and Tick-Timed Audio (user-reported 2026-12-20)

1. **Why.** The user played the ANS13 build (`feat/ans13-port`) on the device on 2026-12-20. Overall it plays
   smoothly, but:
   - the audio is "slightly chunky";
   - Last Ember ("Ember Run") and Ridge Run (the hill climb) are "quite slow".

   **User decision, verbatim: "They NEED TO USE JIT".** Console carts must run on the native JIT, not the ThinIR
   interpreter.
2. **Speed findings (measured on the device).**
   - **Timings.** Headless, 1,800 ticks with scripted play, against a 16.7 ms budget:

     | Cart | ANS13 | Desktop x64 |
     |---|---|---|
     | `last_ember` (game state not checked) | 4.0 ms/tick | 0.15 |
     | `cinder_run` | 31.8 ms/tick | 1.15 |
     | `ridge_run` (a frame dump confirms gameplay) | 59.8 ms/tick | 2.14 |
   - **Hardware.** A plain C loop is only 4.9x slower on the device, but the carts are about 27x slower.
   - **The cause.** Every cart runs in the ThinIR interpreter on every platform (`interpret_thin_i64_safe`,
     `console/core/console_runtime.cpp`). No executable anonymous mapping exists on the host or the device.
   - **Not the GPU.** The live quality ladder tried a lower display level in both slow carts and went back.
   - **Slow motion.** The frontend runs at most 4 ticks per frame, with `dt` capped at 0.1 s, so an over-budget cart
     plays in slow motion.
3. **Carts on the JIT (plan first).**
   - **Goal.** Native frontends and `console_run` run carts through the engine's JIT: x64 everywhere, and ARM64 on
     Linux (ANS13), macOS and the ARM64 QEMU CI. The web keeps the interpreter, because WASM cannot allocate
     executable memory.
   - **Contract the plan must keep:**
     - the per-tick step budget and its traps, with the same trap reasons and locations;
     - the native allowlist and memory sandboxing for untrusted Market carts: JIT code must be no less safe than the
       interpreter;
     - frame-hash parity with the interpreter and the web on every pinned golden (`fb_fnv`, the `< 20,000` Last Ember
       hashes, the audio pins);
     - hot swap (`--swap`), saves, the boot watchdog and the market's trust rules.
   - **Fallback.** The interpreter stays as a fallback where the JIT is unavailable, logged once.
   - **Done when:**
     - all three carts above fit the 16.7 ms budget on the ANS13;
     - every console test passes with both the JIT and the interpreter.
   - **Status (2026-12-21, branch `feat/console-jit-default`):** Stages 0 and 1 merged (PR #70). Stage 2 and Stage 5 are
     done on the branch, plus the PR #70 follow-ups; `docs/planning/plan_CONSOLE_JIT.md` has the deviations.
     - Stage 2: `native_budget_recheck` after every native in both emitters (pending trap, then `budget <= 0`);
       `pending_trap_flag` in the `context_t` POD prefix with one writer API; `NativeShim` noexcept wrappers on every
       console native; the RC58 tail fixtures (no expected-fail left); the `run_slot` pending-trap backstop.
     - Follow-ups: per-call fallback counter (`console_run --backend jit` exits 3), 64 KiB load-time stack slack, lerp
       in the float parity pin, headless sections renumbered 47/48, `prof_symbolize` names.
     - Stage 5: the native frontends and `console_run` default to the JIT, chosen per load at one choke point;
       community and unreadable-record Market carts stay on the interpreter; the `jit.booting` / `jit.crashed` /
       `jit_quarantine.txt` marker (two strikes quarantine a cart+source until the build changes, `--jit-retry`);
       `EMBER_POCKET_PERF=1` PERF and PERF_SUMMARY lines; the frame loop drops the catch-up backlog beyond one tick,
       which closes the audio item (5) below.
     - Review 2: the Market record file is escaped and validated (version `[0-9A-Za-z.+-]{1,16}`), never rebuilt from an
       unparsable file, fsynced, and its provisional write is checked; the shim registry is filled from the shim itself;
       the 64 KiB slack is pinned through the load path. Still open: a signature re-check at load instead of the
       installer-written `official` flag (TODO.md, "Market record integrity").
     - Review 3: the launcher retries a start that died with a signal (status above 128) or left `jit.crashed` once with
       the same options before dropping audio; `jit.booting` carries the writer's pid and start time and a marker whose
       process is still running is not a crash (a second instance); plan text fixed. Left as they are: the quarantine
       list is never removed so each start hashes the executable (about 30 ms on x64, not a bug), the native Market
       client hides catalog versions the core and the web still list, and the fallback counter is not atomic.
     - **Open:** the device run on the ANS13 (p99 under 8 ms with `EMBER_POCKET_PERF=1`; the user plays); macos-arm64 CI
       green before merge, and the macOS `ucontext` use in `console_run --test-private-stack` is unverified; D1 (the user
       decides when community Market carts may use the JIT) and Stage 4 (reserved script stack, K1 check, fuzz); Stage 6
       (CI, device scripts, gate-2 `--units-trace` and a second `std` input); a deterministic JIT hang alternates
       hang, interpreter, hang across boots instead of being quarantined (no fault, so no crash record; the options are
       counting two stale markers as a strike, or keeping the rule); no replacement for `test_live_run.sh`
       (`pocket_display_e2e` and `pocket_backends_e2e` cover the windowed binary and the shared backend code); the
       duplicate headless section 5 (not renumbered); Market item (4), shipping the JIT build as the packaged port,
       follows the device run.
4. **Measuring real play.** Add an env-gated `PERF` line to the native frontend, printed once per second: mean and
   maximum tick ms, steps per frame, and draw and present ms. Use it to check Last Ember in real play, and to decide
   whether the 4-ticks-per-frame catch-up rule should change.
5. **Audio findings.**
   - **Threading is fine.** SDL already mixes on its own thread (`SDLAudioP2`: about 5% of one core, almost no
     preemption), so a new thread would not help.
   - **The cause.** On the device, SDL calls the callback in pairs every ~21.3 ms. That is the dmix period, 1024
     frames at 48 kHz in `/storage/.config/asound.conf`, measured with a probe opened at the game's own spec.
     `AudioSynth::queue_events` (`console/native/pocket_sdl.cpp`) starts each voice at the next callback, so notes
     from ticks 16.7 ms apart land on a 21.3 ms grid.
6. **Audio fix.** Build the native twin of the web's option A: `web/console/audio.js` `startTime(frame)`,
   `plan_MUSIC_KIT.md` 2.7.
   - **Timing.** Stamp each tick's records with its frame and start every voice on its exact sample: 735 samples per
     tick at 44.1 kHz.
   - **Re-anchoring.** Re-anchor when the frame goes backward, when a start is already late, or when it is more than
     100 ms ahead. The lead must cover one device period; the web's fixed 12 ms is too short here.
   - **Voice stealing.** Steal at the start sample by the web's rule: count the voices still sounding, and take the
     oldest music voice first.
   - **Default.** On by default natively, with an env switch to turn it off.
   - **Tests.** An SDL-free scheduler test with irregular bursts (512, and 940/1024 in pairs) where onsets land exactly
     735 samples apart, plus a host run through SDL's disk audio driver. The user judges it by ear on the device.
7. **Schedule.** Both start now (2026-12-20): the audio fix on its own branch from `master`, the JIT work as a plan
   first. The EmuELEC launcher fix-up (`ports_scripts/` plus `ports/emberpocket/`, root, SDL 2.28.5, glibc 2.36)
   follows the port workflow.

## Ember Pocket on the Gaminja ANS13 (user-requested 2026-12-20)

1. **Why and the device.** The user has a Gaminja ANS13 and asked for a build and a port file for it.
   - Hardware: Rockchip RK3326, quad Cortex-A35 (aarch64), Mali-G31 MP2, 1 GB RAM, 8 GB storage, a 4-inch 720x720 square screen.
   - Firmware, measured over SSH on 2026-12-20 (it was unknown before; the SD-card backup `~/ANS13_BACKUP` only has the ROMs partition): a Gaminja ANS13,
     hostname `RuiSuo`, **EmuELEC 4.7** (Nexus nightly 20251010, `LIBREELEC_ARCH=OdroidGoAdvance.aarch64`), kernel 5.10.160, **glibc 2.36**, **SDL 2.28.5**
     (`/usr/lib/libSDL2-2.0.so.0.2800.5`), libmali (Mali-G31, GLES 3.2 through SDL), user root (no sudo, `HOME=/storage`), `/bin/sh`. EmulationStation is the
     systemd unit `emustation.service` (`KillMode=process`, `Restart=always`, `ConditionPathExists=/var/lock/start.games`). The Ports menu lists
     `/storage/roms/ports_scripts/*.sh` (run as `/usr/bin/bash %ROM% -P%SYSTEM% --core=... --emulator=... --controllers="..."`); port data conventionally lives in
     `/storage/roms/ports/<name>`. The ROMs card is vfat at `/storage/roms` and exec works there. `/usr/bin/gptokeyb` and `/usr/bin/text_viewer` exist; there is
     no PortMaster and no `control.txt`. The pad is `play_joystick` (Bus 0x19, vendor and product 0, handlers `js0`), SDL GUID `19000f6a706c61795f6a6f7973746900`
     (the name form: `play_joysti` plus NUL; the CRC field `0f6a` is what SDL 2.28 writes), and the firmware's own
     `/storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt` (257 KB) already maps it (`a:b0,b:b1,back:b8,start:b9,dpup:b14,...`). Other input devices:
     `rk805 pwrkey`, `adc-keys`, `zed_keyboard`, headset keys. Display: DSI 720x720, `/dev/fb0` 32 bpp, `/dev/dri/card0` + `renderD128`.
   - The user already played the build there (started over SSH with emustation stopped and `SDL_GAMECONTROLLERCONFIG` set from that firmware db line): GLES2 on
     the Mali-G31, the pad worked, Select+Start quit worked, "plays pretty smooth". Audio "slightly chunky" and carts slow on the interpreter are separate work
     (the "Carts on the JIT and Tick-Timed Audio" section above).
   - The release workflow's arm64 binary (Ubuntu 24.04, glibc 2.39, dynamic libstdc++) would not start on the ArkOS-class firmwares (glibc 2.28-2.30) that
     the old-glibc build also targets; the EmuELEC glibc 2.36 would run it, but one binary for both is the point of the 2.28 build.
2. **Old-glibc build.** `console/linux/toolchain-aarch64-rk3326-oldglibc.cmake` builds against a Debian 10 (glibc 2.28) arm64 sysroot.
   - Sysroot: `~/sysroots/debian-buster-arm64` (its `README.txt` has the package versions and SHA256s). Fetched from
     archive.debian.org; the `Release.gpg` signature checked with the host's Debian buster keyring, then `Packages.xz`, then each `.deb`;
     unpacked with `dpkg-deb -x` only; absolute symlinks made relative. Packages: libc6, libc6-dev, linux-libc-dev, libgcc1,
     gcc-8-base, libsdl2-2.0-0, libsdl2-dev (2.0.9) and `libgcc_eh.a` from libgcc-8-dev. Override the path with `-DEMBER_AARCH64_SYSROOT=`.
   - What the build machine's cross g++ 12 (Debian bookworm) needed, each found by a failed link or compile:
     - It hard-wires `/usr/aarch64-linux-gnu/include`, the startfiles and `-L` (glibc 2.36) ahead of the sysroot, so the toolchain
       uses `-nostdinc` with an explicit include list, `-B` and `-L` for the sysroot. Otherwise the binary asks for `GLIBC_2.34`.
     - Its static `libstdc++.a` references `__libc_single_threaded` (glibc 2.32) and `arc4random` (2.36): `console/linux/glibc_compat.c`
       (compiled only with `EMBER_GLIBC_COMPAT`, which the toolchain sets) defines them, with the reason each is safe in its header
       comment (single-threaded flag is 0, the safe answer; `arc4random*` over the `getrandom` syscall with a `/dev/urandom` fallback).
     - Its libstdc++ headers are configured for glibc 2.36 (`pthread_mutex_clocklock`, `pthread_cond_clockwait` ...):
       `console/linux/oldglibc-include/bits/c++config.h` switches those features off.
     - Its static `libgcc_eh.a` calls `_dl_find_object` (glibc 2.35), which cannot be faked cheaply because C++ unwinding depends on
       it: gcc 8.3's `libgcc_eh.a` (same `_Unwind_*` ABI, uses `dl_iterate_phdr`) is linked instead.
     - glibc 2.28 keeps `pthread_*` in libpthread: `-pthread` on every link.
     - Debian's SDL2 2.0.9 `sdl2-config.cmake` hard-codes `/usr/include/SDL2` (the build machine's x86 headers):
       `console/linux/sdl2-sysroot/sdl2-config.cmake` replaces it.
   - Result (`build_ans13/ember_pocket_native`, 6.6 MB): highest `GLIBC_` needed is 2.27 (`powf`, `expf`, `logf` in libm; the other is
     `getentropy` 2.25), no `GLIBCXX`/`CXXABI`/`GCC_`; NEEDED = `libSDL2-2.0.so.0`, `libm.so.6`, `libpthread.so.0`, `libc.so.6`,
     `ld-linux-aarch64.so.1`. No `libGLESv2` or `libEGL` is linked: the frontend resolves GL entry points through
     `SDL_GL_GetProcAddress`, and SDL itself loads the EGL/GLES driver at run time. `libdl` is not needed.
   - Only `ember_pocket_native`, `console_run`, `console_headless_test`, `console_bootloader_test` and `oldglibc_selftest` get the shim; other
     executables (`ember_cli`, the display tests) are not built in this mode.
3. **Release workflow, later.** `release.yml` job `build-linux-arm64-portmaster` (Ubuntu 24.04, dynamic libstdc++) should build
   the port zip with this toolchain and sysroot, and publish it as `ember-pocket-ans13.zip` (`tools/package_ans13.sh`, which refuses a
   binary that needs glibc above 2.28). Not changed now. The sysroot needs a reproducible recipe in CI (the pinned package list and
   SHA256s are in its README).
4. **Launcher and probe (`tools/ans13_media/`, staged by `tools/package_ans13.sh`).**
   - `Ember Pocket.sh` finds its own folder from the script path (no `/roms` assumption). Order: `<script dir>/emberpocket`, then `<script dir>/../ports/emberpocket`
     (the EmuELEC `ports_scripts/` layout of the real ANS13: the `.sh` files in `/storage/roms/ports_scripts/`, `emberpocket/` in `/storage/roms/ports/`), then
     `/storage/roms/ports`, `/roms/ports`, `/roms2/ports`, `/userdata/roms/ports`, `/mnt/sdcard/ports`; `log.txt` says which one matched. The probe launcher does the same. It sources a modern PortMaster `control.txt` when one exists, in the stock launcher's search order. Without one
     (PortMaster 2.8, EmuELEC) it runs without `pm_*`: every `pm_platform_helper`, `get_controls`, `pm_finish` call is guarded.
     `ESUDO` is `sudo` only when not root and `sudo` exists, else empty. Logs to `emberpocket/log.txt`.
   - Pad without gptokeyb: the frontend reads the SDL game controller, else the raw joystick. Mappings for the ODROID-GO driver family
     (GO-Advance, GO-Super, ODROID Go 2, RetroGame Joypad, GameForce) from SDL_GameControllerDB (commit `3fcd764`, 2026-12-17) plus bus-0x19
     lines from PortMaster-GUI (the ODROID Go 2 variant `19000000010000000100000001010000` and `zed_joystick`, the latter twice: PortMaster's GUID carries a name CRC in
     bytes 2-3, which SDL 2.0.9 does not write (checked in its `SDL_sysjoystick.c`), so a CRC-less twin is the line that can match on the old firmware) are in `gamecontrollerdb.txt`.
     SDL 2.0.9 has no `SDL_GAMECONTROLLERCONFIG_FILE`, so the launcher puts the lines into `SDL_GAMECONTROLLERCONFIG`, in this order (later wins):
     shipped db, the firmware's own db files (`/opt/inttools`, `/storage/.config/SDL-GameControllerDB` (the ANS13's), every PortMaster dir),
     an `SDL_GAMECONTROLLERCONFIG` the firmware already exported, PortMaster's `sdl_controllerconfig`.
     **The whole exported string is capped** (fix round 3, R2-M2): every part is reduced to `platform:Linux` lines (and lines with no platform field, which SDL
     also accepts: a deliberate reading of "Linux lines only", so a hand-set inherited line is not lost), bus-0x19 lines first, and the sum is held under
     120000 bytes (one environment string is limited to 131072 bytes including the `SDL_GAMECONTROLLERCONFIG=` prefix; above it `exec` fails with "Argument
     list too long"). When it does not fit, the strongest parts get the room first (shipped, PortMaster, inherited, firmware) and the output is emitted weakest
     first; `log.txt` prints kept/offered lines per part. Tested with a stub `control.txt` whose `sdl_controllerconfig` is a 470 KB db.
     gptokeyb is opt-in (an empty `emberpocket/use_gptokeyb` file; the search covers `GPTOKEYB` from `control.txt` (a multi-word command line is split, not quoted
     as one word), every PortMaster dir and `/usr/bin/gptokeyb` of EmuELEC); with no gptokeyb it falls back to PortMaster 2.8's `oga_controls <program> <device>`,
     where the device is chosen like its `PortMaster.sh` does (`anbernic`, `oga` or `rk2020` by `es_input.cfg`, `ogs`, else `chi`). Both key maps are untested on the ANS13.
   - **Safety timer (the launcher-only guarantee of an exit).** The first version armed it on every start until `pad_ok` existed, which would have killed the
     game after 90 s on the real ANS13, whose pad IS mapped (review R2-M1). Now it arms only when no connected joystick is covered by a mapping: the launcher
     computes the SDL GUID of every input device with a `jsN` handler from `/proc/bus/input/devices` (`tools/ans13_media/pad_lib.sh`: vendor/product form, or the
     name form when vendor or product is 0, like `play_joystick`) and looks it up with characters 5-8 (the name CRC) ignored, in the exported (capped)
     mapping text and in any file named by `SDL_GAMECONTROLLERCONFIG_FILE`, honouring only `platform:Linux` lines. No joystick at all, or an unreadable
     `/proc` file, arms it (the safe side). If armed, the program runs next to a counter (`EMBER_POCKET_TRIAL_SECS`, default 90, 0 = off) that sends SIGTERM
     (SIGKILL 5 s later) and logs `PAD NOT RECOGNISED`; a run that ends before that with status 0 after at least 2 s (the player left with Select+Start) creates
     `pad_ok`, which switches it off for good (also an override). Cost on an unmapped pad: the game is cut off within the first 90 seconds of a start, until
     the player has left once (README says so). Replayed with the device's real `/proc/bus/input/devices` and its real firmware db: covered, timer off
     (`tools/ans13_media/test_launcher.sh`). The probe prints the same verdict. Proven under QEMU on glibc 2.28 earlier: SIGTERM exits with status 0 and the real
     chord run creates `pad_ok`. Limits: `pad_ok` only proves that the process exited with status 0 (on a GO-Super layout the raw fallback's b6+b7 are L2+R2, so the
     file can appear with a dead D-pad); "covered" proves SDL has a mapping, not that it is the right one; and the opt-in helper's PID can be that of `sudo`.
   - **EmulationStation hand-over (decision, with the reason).** On EmuELEC the launcher does NOT run the game as a child of EmulationStation: it detects EmuELEC
     (`/storage/.config/emulationstation` exists, `systemctl` and `systemd-run` exist, `emustation.service` is known and active), starts itself as the transient
     unit `emberpocket-game` with `systemd-run` and ends at once (stage 1); stage 2 in the unit stops `emustation`, plays, and starts it again. The unit has
     `ExecStopPost=` `emberpocket/es_restore.sh` (touches `/var/lock/start.games`, which the unit's `ConditionPathExists` needs, then `systemctl --no-block start
     emustation`), so the menu returns after a normal exit, a crash, the safety timer, SIGTERM or a kill of the launcher (the EXIT trap also does it, quickly).
     Why not directly under ES: whether SDL can get the DRM display while ES holds it is NOT verified (it cannot be tried without taking the screen from a user who
     may be playing), the stop/run/start path IS (the user's SSH run on 2026-12-20), and a script that stops its own parent service would end itself. If
     `systemd-run` fails, emustation is not stopped and the game runs directly (logged). Elsewhere (ArkOS, PortMaster, PC) no `systemctl` call is made at all.
     `EMBER_POCKET_STOP_ES=0|1|auto` in `ember.conf` overrides. The environment is passed with `--setenv` (HOME, PATH, `EMBER_*`, `SDL_*` except the big mapping,
     which stage 2 rebuilds). Host-tested with stubs: argv of `systemd-run`, stop before the game and start after it, crash, SIGTERM, a failing `systemd-run`, ES not
     running, a second start while the unit runs.
   - Robustness: `ember.conf` is read through `tr -d '\r'` (a file written on a PC has CRLF line endings) with a leading UTF-8 BOM removed, `BORDER` is validated like `LOOK`; sudo is
     only ever `sudo -n`; a RAM copy is accepted only if it does not return 126/127, lives in its own `emberpocket-bin.<pid>` folder and is removed
     (file and `rmdir`) on exit; a start that fails within 8 s is retried once with `--no-audio` and once more with `--display off`.
   - A `noexec` SD mount (FAT/exFAT): the launcher copies the binary to `/dev/shm` and runs it from there.
   - `ember.conf` (shell) sets `EMBER_POCKET_DISPLAY`, `EMBER_POCKET_BORDER`, `EMBER_MARKET_URL`.
   - `emberpocket/ans13_probe.sh` (also the ports-menu entry `Ember Pocket Probe.sh`) only reads and writes `emberpocket/probe.txt`:
     os-release, `uname -a`, `ldd --version`, libSDL2 files and versions, `ldd` and `--help` of the port binary, `/dev/input` and
     `/proc/bus/input/devices` with computed (approximate) SDL GUIDs (name form: 11 name bytes and a NUL), framebuffer and DRM sizes, mounts (noexec),
     PortMaster and `control.txt` locations, `gptokeyb`/`oga_controls` in every PortMaster dir, `whoami`, memory, the last 50 lines of `log.txt`, and since
     the review: userland bitness (`od` of `/bin/sh`), `es_input.cfg` (the real SDL name/GUID and button ids), the `ports` stanza of `es_systems.cfg`
     (four EmulationStation dirs), the `ports`/`ports_scripts` layout, every firmware `gamecontrollerdb.txt` with a grep of each printed GUID, and
     "Probe written" only when the file is not empty (else it falls back to `/tmp/ember_probe.txt`).
5. **What the ANS13 will show.** `--border handheld` at 720x720 (`compute_viewport`, checked by `test_headless.sh` and by the QEMU run): the
   160x144 screen at 4x integer = 640x576, at offset (40, 72); the bezel art is clipped top and bottom (`shell=-45,-34,810`).
   Margins are 40 px left and right, 72 px top and bottom. On a 640x480 R36S the same code gives 3x = 480x432.
6. **Exit without gptokeyb.** The frontend has it: hold Select+Start for 24 ticks (0.4 s) to leave a cart, hold it again in the
   launcher to quit (Guide/Mode alone does the same). This needs a pad the frontend can read. **It is not established for an unlisted pad**:
   the raw-joystick fallback assumes the D-pad on a HAT and A/B/Select/Start on buttons 0/1/6/7, while the ODROID-GO family reports the D-pad as
   buttons 8-11 or 6-9 (b6/b7 are triggers or the D-pad). On such a pad that is not in `gamecontrollerdb.txt` there is no D-pad and the
   quit chord is on the wrong buttons. Needed frontend change (not made here; core and frontend are out of this task): when SDL gives no
   mapping, build one from a built-in table or from `SDL_JoystickGetGUIDString` and the button count, and let `EMBER_POCKET_PADMAP` (or a
   `--pad-map` option) override the raw indices (`dpup,dpdown,dpleft,dpright,a,b,select,start`); log the pad name, GUID and which path it took
   on every start so `log.txt` answers the question. Until that lands the launcher's safety timer (item 4) is what keeps the player from being locked in.
7. **Frontend finding: the boot watchdog.** The binary writes `launcher.booting` into the scripts dir while it loads a `launcher.ember` there and
   clears it after the first good tick. A start that dies in between (found by accident: `SDL_Init` failing after `BOOT launcher`) leaves it, and the
   next start renames `launcher.ember` and `launcher/main.ember` to `*.bad` as a bad override and boots the embedded launcher. The package ships
   `launcher.ember` in `scripts/`, so a failed first start on the device will do this once (harmless: the embedded copy is identical). Consider not shipping
   a launcher override at all, or not arming the marker before `SDL_Init` succeeds.
8. **Verified (QEMU 9.2 user mode, `-cpu cortex-a35`, guest root = the glibc 2.28 sysroot only; `console/linux/test_qemu_oldglibc.sh`).**
   - ELF: AArch64, highest `GLIBC_2.27`, no `GLIBCXX`/`CXXABI`, NEEDED as listed above.
   - `console_bootloader_test`: 220 passed, 0 failed. `oldglibc_selftest`: C++ exceptions through the gcc 8 unwinder (also across a
     `std::thread`), timed waits, `std::random_device`, the shims: ok.
   - `ember_pocket_native --headless` frame hashes of 8 launcher-to-cart runs equal the x64 host build's (same checkout): homefire `8450cd5a`,
     sunward `11b8348c`, tidewatch `817a2bda`, updraft `7682fdf2`, warmlings `a27e12f0`, cinder_run `7ed1396b`, ember_pinball `4a2f580c` (at that date; the pin is now `e122175c`, see the 2026-12-22 pinball section; tidewatch is `ddb88c6c` since the 18-cart launcher grid moved its launch tick to 36),
     steamworks `0801de42`.
   - The real binary with the sysroot's SDL2 2.0.9 (dummy video/audio): 720x720 window layout as in item 5 and the window hash
     `1195d2ef` equal to the host's headless window dump; SDL run == headless frame hash; the Select+Start chord goes launcher -> homefire ->
     menu -> quit.
   - `console_headless_test --repo` (all carts, bots, the committed `golden.txt` hashes made on the host): 3361 checks run, 3359 pass and every golden/frame-hash check
     passes; 2 fail, both wall-clock limits that emulation exceeds, not behaviour: "6000-global type-change swap with comments is fast" (3.46 s
     against 1.5 s) and "the budget trap takes under 200 ms" (231 ms). The same binary source passes 3361/3361 on the x64 host in 4 min 36 s; under QEMU
     the run takes 47 min 35 s. Run it as `qemu-aarch64 -cpu cortex-a35 -L <sysroot> build_ans13/console_headless_test --repo .`, with a timeout above 50 minutes.
   - The launcher in four shapes (no `control.txt`; modern `control.txt`; root without sudo; `noexec`) and the probe, with stubs on the host. After the review
     fixes, also: the `ports_scripts` layout (script in `ports_scripts/`, data in `ports/`), CRLF `ember.conf`, an inherited `SDL_GAMECONTROLLERCONFIG`, a 142 KB
     firmware db, the retry ladder, SIGTERM and SIGKILL paths of the timer, a simulated `noexec`, and the real glibc 2.28 binary under QEMU launched through
     `Ember Pocket.sh`: timer on an idle pad (status 0 after SIGTERM), chord run (`pad_ok` created, second start without timer).
   - `console/linux/test_qemu_oldglibc.sh` now pins the eight expected frame hashes (above) and fails on a mismatch with or without `--host-bin`; step 6 (the
     47 minute run) is opt-in as `--full-headless`, prints progress, and accepts a FAIL line only if it is one of the two named wall-clock checks (either may
     pass on a quiet host) and the `N checks, M failed` summary agrees with the number of FAIL lines. The default run (steps 1-5) ends `PASS (steps 1-5; step 6 skipped)`.
   - Fix round 3 (host, stubs): `tools/ans13_media/test_launcher.sh` (48 checks): EmuELEC layout stage 1 and 2, crash/SIGTERM/failing `systemd-run`/ES not running/second
     start, ArkOS layout with zero `systemctl` calls, modern PortMaster stub with multi-word `GPTOKEYB` and a 470 KB mapping (exec succeeds, only Linux lines, handheld
     first, under 120000 bytes), the timer (mapped pad off, unmapped on and fires, `adc-keys` only on, unreadable `/proc` on, `pad_ok`, `SDL_GAMECONTROLLERCONFIG_FILE`
     with a different CRC, a Windows-only line, SIGKILL after SIGTERM is ignored), simulated `noexec`, a BOM+CRLF `ember.conf`, the probe's verdict. The real device's
     `/proc/bus/input/devices` (`tools/ans13_media/testdata/`) and firmware db were replayed.
   - The modern-`control.txt` shape was re-run after the rewrite with a stub (`ESUDO`, `get_controls` setting `sdl_controllerconfig`, `pm_platform_helper`, `pm_finish`): the
     hooks fire and PortMaster's mapping is the last line of `SDL_GAMECONTROLLERCONFIG`; root without sudo (`ESUDO=""`) starts the same way.
9. **Not verified, only the device can tell (updated 2026-12-20).** Known now (item 1): the firmware, its loader/glibc 2.36 and SDL 2.28, GLES2 on the Mali-G31, the pad
   and its mapping, the playability (the user's SSH run). Still unverified: launching from the EmulationStation Ports menu while ES is running (the transient-unit
   hand-over of item 4 is designed on the verified SSH path but has itself only run against stubs; the device was unreachable ("No route to host" for
   the whole of fix round 3), so nothing of this round has run on it yet: still to do there are `systemd-run`'s `ExecStopPost` with throwaway units (exit 1, SIGKILL,
   `RuntimeMaxSec`), installing the zip, the probe and `--headless --ticks 120`); this branch's launcher and probe on the device through the menu; A/B orientation; FAT behaviour of `scripts/`
   and `saves/`; the gptokeyb route; whether SDL's KMSDRM can open the display while ES is alive (why the hand-over exists). The first device run should be the probe,
   then the launcher from the menu.

## Ember Pocket on the ANS13: Web-Parity Audio and the Market (user-reported 2026-12-21)

1. **What the user reported.** After playing the JIT preview with tick-timed audio (PR #64) on 2026-12-21:
   - "Audio is pretty good, but it still is not as clear as on the webasm version. Especially on the thunder sounds in our endless runner game."
   - "Did you move the audio processing onto its own thread yet? we have four cores on this device and should use it."
   - "some of our games are missing on the device, along with the game market. When wifi is available we should be able to use the game market same as always."
2. **Why the native audio differs from the web** (read from the code on 2026-12-21). `mix()` in `console/native/pocket_audio.hpp` is a simplified copy of `playOne()` in `web/console/audio.js`:
   - **Noise (wave 4, the thunder).**
     - The web plays a one-second buffer of uniform white noise at playback rate `f/440` (clamped to 0.05-4, ramped exponentially to `f1`), through a `BiquadFilter` lowpass at `min(6*f0, 12000)` Hz.
     - The native synth steps a 16-bit LFSR at `f` Hz and outputs +/-0.8 with no filter. A low thunder note therefore becomes a hard-edged sample-and-hold buzz instead of a filtered rumble.
   - **Oscillators.** The web's `OscillatorNode` and `PeriodicWave` are band-limited (the 25% pulse is 32 harmonics). The native square, pulse and saw are naive and alias at high pitch.
   - **Envelope.**
     - Web: a linear 3 ms attack, a hold to 70% of the note, then an exponential ramp to 0.0001 at the end, plus a 20 ms tail.
     - Native: a linear release.
   - **Output stage.**
     - The web goes through a master gain and a `DynamicsCompressor` (WebAudio defaults) at the context's sample rate.
     - The native synth hard-clips at +/-0.95 and renders at 44.1 kHz. The ANS13's ALSA `plug` then resamples to dmix's 48 kHz.
3. **Threading.**
   - SDL already mixes on its own audio thread (`SDLAudioP2`), at about 5% of one A35 core (measured 2026-12-20). The "chunky" timing came from the callback cadence, fixed by PR #64.
   - A faithful port costs more signal processing (biquads, band-limited oscillators, a compressor). So the synth moves to a dedicated render thread that fills a lock-free single-producer ring buffer.
   - The SDL callback then only copies samples, and the scheduler's clock follows consumed samples. This also uses one of the device's four cores, as the user asked.
4. **Work: native audio at parity with the web** (TODO "Native Audio: Web Parity and a Dedicated Render Thread").
   - Port the web voice graph: noise, band-limited waves, envelope, master gain and compressor.
   - Render at the device's own rate (48 kHz on the ANS13; 800 samples per tick, still exact).
   - Add the dedicated render thread.
   - **Test oracle:**
     - Feed the same audio record stream to `audio.js` in headless Chromium (`OfflineAudioContext`; `/usr/bin/chromium` exists on the build machine) and to the native synth.
     - Compare spectra and envelopes per event, with the thunder first.
     - `console_run --wav` writes a cart's audio for listening on a PC.
   - On the device, measure the render thread's CPU use and its underruns.
   - **Status 2026-12-21 (branch `feat/native-audio-parity`):** the voice graph is ported and measured against headless Chromium (`docs/planning/plan_NATIVE_AUDIO_PARITY.md`).
     - The A/B test inside `pocket_audio_test` (8 probe and 3 stream checks) passes on the new synth and fails all 11 on the old one.
     - Thunder: within ±0.4 dB of the web per octave from 16 Hz to 16 kHz, against +19 dB at 16 Hz before.
     - Decisions: wavetables rather than polyBLEP; no 20 ms tail except on 1-2 ms notes; Chromium's first-quantum quirks not replicated; master gain 0.42 plus Chromium's compressor.
     - Device rate (branch `feat/native-audio-48k`, plan section 10): the synth now renders at the audio device's own rate (48 kHz on the ANS13, which should take ALSA `plug`'s linear resampler out of the path; pending the device run, whose `AUDIO` line shows `rate=` and the hardware stream's `hw=`); `EMBER_POCKET_AUDIO_RATE` (32,000 to 96,000) overrides it, on ALSA the host reopens once at the game's own hardware rate (`source=alsa-hw`, so a 44.1 kHz dmix needs no setting) and the `AUDIO driver=... rate=... hw=...` line records the choice; parity measured at 44.1 and 48 kHz against Chromium at the same rate. Open (plan section 10): the `hw=` rule is a heuristic and the reopen is untested against a real 44.1 kHz dmix; the `release.yml` weak-symbol check has not run in CI; no workflow runs `test_qemu_oldglibc.sh`; the 88,200 Hz hat reads +2.7 dB against Chromium; the `0.5 * 44100` clamp mutant is undetected. The render thread is still not needed (about 5.4% of one core estimated).
5. **The Market on the device.**
   - The native frontend already has a Market and leaderboard client (`console/native/market_client.hpp`):
     - HTTP for loopback addresses and HTTPS through the system `curl`;
     - ed25519-verified downloads into `--scripts-dir`, with a `.market_meta.json` record.
   - The packaged ANS13 launcher bakes in `--market-url https://ember.segfault.site/api/v1`. The JIT preview launcher (`jit_preview.sh`, written by hand on 2026-12-20) does not pass it. So the user saw no Market and none of the three Market carts: `ember_spark`, `glacier_slide` and `star_hopper`.
   - **Work** (TODO "The Market and Market Carts on the ANS13"):
     - Pass the URL in the preview.
     - Check on the device, over Wi-Fi, that `curl` and a CA bundle exist and that the index, a download and a leaderboard post work. Offline behaviour stays unchanged.
     - Then ship the JIT build as the packaged port (Stage 5 of `docs/planning/plan_CONSOLE_JIT.md`). Its trust rule (D1) decides which installed Market carts run on the JIT.

## New Game: 3D First-Person Block-Building Survival Sandbox (user-requested 2026-12-21)

The user, 2026-12-21: "Let's add another game to our to-do list. Let's make [a block game]". Asked which view, the user chose **3D first person** over the recommended 2D side view and over top-down/isometric.

**An original game in the genre, not a copy.** It is our own game: mine blocks, gather, craft tools, build, and survive the nights. It gets its own name, its own block set and art, its own creatures, its own music and its own world. It must not use another game's name, characters or creatures, block textures, sounds, UI or look. The working title is chosen with the user later.

**The constraint that decides the design:** Ember Pocket draws a 160 x 144 screen in 16 fixed colours at 60 Hz. Native builds run carts on the JIT (PR #70; the default flips in Stages 2 and 5 of plan_CONSOLE_JIT.md). The web stays on the ThinIR interpreter, where the wasm2js fallback cuts off at 8 ms a tick (about 28,000 instrumented units). A per-pixel voxel raycaster at full resolution is far over that budget on the web. The existing pseudo-3D carts (Cinder Run, Blaze Maze) show what fits today.

**Step 0, a feasibility spike, before any game design.** Prototype a voxel renderer on the console and measure it on the web interpreter (wasm and wasm2js) and on the JIT (x64, and the ANS13 under QEMU and on the device). Options to compare:
1. A cart-side DDA voxel raycaster at a reduced internal resolution (for example 80 x 72, or a column renderer that casts one ray per column and walks the vertical span), with a short view distance and a chunked world.
2. A new console draw primitive (in console/core, so both the web and native get it) that rasterises or raycasts a small voxel volume in native code: this moves the heavy loop out of the cart's tick budget, but it is a console API change with its own review.
3. Fallbacks if neither fits: a lower frame rate for the 3D view, or the 2D side view the user was offered.
The spike reports ticks and units per frame at each resolution and view distance, on each platform, with renders, and the user picks the approach before the game is planned.

**Then, the usual cart plan:** world generation (terrain, caves, ores, water), the block and item set, mining and placing with a readable 16-colour block palette and a crosshair, crafting, a day and night cycle with creatures at night, health and hunger or a lighter survival layer, saves (chunk deltas within the console's save size), music and sound, a 24x24 icon, the bootloader, catalog and Market link, a global `lb_*` scoreboard if a scored mode fits, and full web, native and QEMU verification. The user's bar applies: every system must give real decisions, not filler (see the Steamworks feedback).

**Controls: use the device's analog sticks (user, 2026-12-21: "Utilize the additional joysticks on our device for this one.")** The left stick moves and strafes, the right stick looks (turns and pitches the camera), and the face and shoulder buttons mine, place, jump, and open the inventory and crafting. Today a cart cannot read any of this: the console API has 8 digital buttons (`btn`/`btnp`, 0..7), and the native frontend (`console/native/pocket_sdl.cpp` `buttons()`) folds the left stick into the D-pad bits past a 12,000 deadzone and never reads the right stick, the triggers, X/Y or the shoulders (L1+R1 together is the frontend's screen-look chord). So the game needs a console input extension first, its own reviewed step in console/core (a stamped web input):
1. Analog axes, for example `stick(n: i64, axis: i64) -> i64` returning -127..127 after a deadzone, for stick 0 (left) and stick 1 (right). The left stick still also drives the D-pad bits, so existing carts are unchanged.
2. More buttons beyond 0..7: X, Y, L1, R1, and L2/R2 (digital, or analog triggers through `stick`). `btn` and `btnp` keep returning false for numbers a frontend lacks, so carts must offer a fallback layout.
3. Every frontend: native SDL (GameController axes and buttons, and the raw-joystick fallback); the web (the Gamepad API's axes and buttons, plus a keyboard and mouse fallback: WASD-style movement and arrow-key or pointer-lock look); `console_run` and the headless harness (scripted axis input, so bots and tests can drive the camera); and the replay and input formats.
4. A device check on the ANS13. Read on 2026-12-21: one input device, `play_joystick` (js0/event0). It has two analog sticks on four absolute axes (ABS_X, ABS_Y, ABS_RX, ABS_RY), mapped by EmuELEC's gamecontrollerdb as `leftx:a0, lefty:a3, rightx:a2, righty:a1` (note the crossed Y axes; SDL's GameController layer hides that). It also has digital triggers (`lefttrigger:b6`, `righttrigger:b7`, buttons, not axes), shoulders `b4`/`b5`, A/B/X/Y `b0`/`b1`/`b3`/`b2`, Select `b8`, Start `b9`, and no guide button. Still to measure before the layout is fixed: the deadzone and centre drift of each stick.
5. The L1+R1 screen-look chord must keep working without stealing single shoulder presses from carts.
Fallback without sticks (a device or keyboard with a D-pad only): the D-pad turns and moves, and a held button switches it to look.

**Input extension plan (2026-12-21, started ahead of the game):** `docs/planning/plan_CONSOLE_STICKS.md`, branch `feat/console-analog-sticks`. Cart API: `stick(n, axis)` (-127..127 after a frontend deadzone; Y down is positive) and buttons 8..13 (X, Y, L1, R1, L2, R2); a new export `ec_tick_ex(buttons, lx, ly, rx, ry)` with `ec_tick` unchanged, so goldens and saves do not move; no capability query; the runtime stays 1.2.0 until the first Market cart calls `stick`. Native: GameController plus a raw `play_joystick` table, and the L1+R1 look chord fires only when both shoulders go down within 6 ticks (single presses reach carts at once). Web: the Gamepad API, WASD as the left stick and arrows as the right, opt-in pointer-lock mouse look. Scripts: `t:mask:lx:ly:rx:ry`. Five stages (core and scripts first); the deadzone (provisional 4096 raw) is set by the main session's ANS13 measurement (plan section 11). User decisions with defaults: plan section 12. **Built 2026-12-21 (Stages 1-4; Stage 5 and the device check open):** `ec_tick_ex`, native 90 `stick`, buttons 8..13, scripts `t:mask:lx:ly:rx:ry` through one parser (`console/tools/input_script.hpp`), the probe cart `console/tests/fixtures/stick_probe.ember`; native `console/native/pad_map.hpp` (SDL-free mapping, ANS13 raw table, 6-tick look chord) with `pocket_pad`, `pocket_pad_window` and `console_run_sticks` ctests; web `makeStickInput` (Gamepad API, WASD/arrows, opt-in mouse look) with `stick_input_test.cjs` in the gate; both web modules rebuilt and re-stamped. Not yet measured: the ANS13 deadzone (plan section 11).

**Order:** queued after Romi's Castle ships (user, 2026-12-21: one game at a time). The Step 0 spike is engine-side and can be scheduled earlier if the user asks.

## CAIRNLIGHT (Working Name): the Block-Building Survival Game's Build Plan (2026-12-22)

The full plan is `docs/planning/plan_BLOCK_GAME.md`, on branch `feat/block-game`. It follows the section "New Game: 3D First-Person Block-Building Survival Sandbox" above and the renderer spike on `feat/block-game-spike`.

1. **The user's renderer decision.** "B: 160x72 at 60 fps", from measurements on their ANS13 (medians of three JIT runs, hashes equal to the host's):

   | View | p50 ms | p99 ms |
   |---|---|---|
   | **160x72, distance 16 (chosen)** | 6.06 | 9.41 |
   | 80x72, distance 16 | 3.20 | 4.75 |
   | 80x72, distance 24 | 3.44 | 6.29 |
   | 160x144, distance 16 | 11.07 | 17.68 |

   The chosen view had no tick over 16.7 ms. It was measured at distance 16 only.
2. **The renderer** becomes a permanent console API: 16 natives, `vox_*`, 91 to 106. The spike's code is not merged.
   - The console core owns the world (one byte a block, at most 1,048,576 cells), so no cart pays to slice it.
   - New against the spike: 8x8 block textures, shading by face, cover, night and lantern, a round view distance, a far layer of hill silhouettes, and world sprites with depth.
   - A planning probe on the host puts this at 1.14 to 1.2 times the spike's cost. The ANS13 cost is not measured yet.
3. **The game.** An original one: relight four cold fire-towers on an ash-grey island, with one WARMTH meter and nights to prepare for. One finite island of 128 x 48 x 128 blocks, made from a seed. The next goal, a marker to it and the usable buttons are always on screen.
4. **The first playable slice** comes before everything else, and work on the game stops there until the user has played it. It has no saving, enemies or crafting.
5. **The save system must grow.** 64 slots (256 bytes) cannot hold a built world. The plan adds one 128 KB block of bytes per cart, on native and web, storing the seed and the changed blocks.
6. **Stages:** base merge, renderer and ANS13 run A, slice, saving, second pass, survive, the island, the end, ship. Tests with controls and the budgets are in plan sections 5 and 6 (ANS13 tick p50 at most 8.0 ms, p99 at most 12.0 ms).

## CAIRNLIGHT Stage 1: the Block Renderer Is Built (2026-12-22)

Stage 1 of `docs/planning/plan_BLOCK_GAME.md` is in `console/core/console_vox.cpp` on branch `feat/block-game`: the 16 `vox_*` natives, 91 to 106, with the guide section "Blocks", the Docs and editor pins and both web modules rebuilt.

1. **What it is.** The core owns the world (one byte a cell, at most 1,048,576 cells, column heights kept up to date) and draws 160 x 72 rays that each fill two screen rows. Everything is integer maths with a pinned quarter-wave sine table (`tools/gen_vox_sin.cjs --check` is in the web gate). The same frame hashes come out on the x64 interpreter, the x64 JIT, wasm, wasm2js and the AArch64 JIT under QEMU. `ec_stat(17)` is the world's hash and `console_run` prints `vox world=` for a cart that has one, so a device run can be compared.
2. **Charges.** `vox_draw` costs `(pixels >> 4) + rays + (steps >> 1)` plus the far-layer lookups `>> 1` (about 40,000 to 145,000 a frame in the bench cart, mean about 100,000). The step term stays shifted: the web interpreter measured 5.6 ns a unit in wasm, well under the plan's 15 ns line.
3. **Deviation from the plan, fog.** The plan said a checker pattern and then fully fogged at the view distance. The build uses a four-level Bayer dither in the last quarter (25, 50 and 75 percent at 3/4, 7/8 and 15/16 of the distance), so a block 15.5 blocks away at distance 16 is still seen, and a block past 16 is never seen. The tests pin both.
4. **Tests.** Section 60 of `console_headless_test` (`--vox-only`): a plain reference renderer over 510 random poses in three worlds, view distance at 64 headings and in rings, hand-built scenes with exact colours, `vox_pick` against the reference over 1000 poses, sprites, 10,000 random edits against a cell model, bad arguments, the budget trap, the hot swap and a golden for the bench cart (`console/tests/vox_golden.txt`). The controls were applied and reverted once each; the commit message lists the results.
5. **Not done yet.** The ANS13 device run A (the main session), the sprites and block-light flags 16 to 128 (reserved), the save block (Stage 3) and the first playable slice (Stage 2).

## CAIRNLIGHT Stage 2: the First Playable Slice Is Built (2026-12-22)

Stage 2 of `docs/planning/plan_BLOCK_GAME.md` is the cart `console/carts/cairnlight/` (bundled to `console/carts/cairnlight.ember`, with a 24 x 24 icon, a catalog entry and a market-index entry), marked "EARLY BUILD" on its title screen and in the pause panel. It has no saving, enemies or crafting. The work stops here until the user has played it.

1. **What is in it.** One island of 128 x 48 x 128 blocks, made at start in 41 ticks (a loading bar) from fixed places and a hash noise, the same every time. Eleven blocks: turf, loam (red earth), slate, sand, water, wood, leaf, emberstone, cairnstone, cairnfire and the unbreakable keel. Nine places on land: the cold cairn, a giant tree, a hut, a lake with a jetty and an islet, standing stones, a lookout knoll, the cave mouth, the cave tunnel and the cave hall with three emberstone veins. Sand paths run between the places. Three routes to the cave: round the lake on land, across the lake by swimming (shorter), and by a bridge the player builds.
2. **The goal** is six steps, always on screen (a line at the top and a marker arrow at the screen edge that points at the next place): reach the cold cairn, take eight loam, build up to the bowl, follow the smoke to the cave, dig out an emberstone, set it in the bowl. The Ledger (SELECT) lists the six with done, now and next. Lighting the cairn turns the bowl into cairnfire, plays a banner and a new tune, and puts a flame column and sparks on the cairn.
3. **Controls.** Both layouts are on screen at the start. Sticks: left stick walks, right stick looks, R2 mines (hold), L2 places, A jumps, B steps carefully (no walking off an edge), L1 and R1 pick the hotbar slot, SELECT opens the Ledger, START pauses. D-pad only (used while both sticks read 0): up and down walk, left and right turn, SELECT with up and down tilts, A mines, B places, SELECT with A jumps. In the pause panel B goes back to the title (the world is built again). Hints for the controls stop after three uses.
4. **Look.** All colours, textures, shades and glow are in one file, `console/carts/cairnlight/looks.ember`, with a named constant for the cairnfire colour (slot 14); green marks something and never replaces the grey turf; the console's palette of today. A 28,800-tick day with a dusk and a night tint; the cave is dark with glowing veins.
5. **Budget.** The world build costs at most 622,661 units a tick (the cap is 1,000,000). In play, the bot run has p50 about 83,000 and p99 about 141,000 units a tick with the view, and p50 about 15,000 and p99 about 17,000 without it (the cart itself). At about 22 ns a unit in the web interpreter that is about 1.8 ms at p50 and 3.1 ms at p99. On the x64 host JIT the whole 900-tick bench run has p50 0.48 ms and p99 13 ms (the p99 is the 41 build ticks).
6. **Tests.** `console/tests/cairnlight_test.cjs` (in `tools/check_console_web.sh` as `wave2_cairnlight`): the build is inside budget and the same twice; the island has a dry spawn, a land way and a shorter swimming way to the cave (breadth-first search over the real world), a place within 14 blocks all along both ways, and all three veins reachable; walk, mine, place and goal ticking with real masks and stick axes; the marker against independently computed bearings from 100 places; a bot that finishes the whole goal with real input (it digs sixteen loam, pillars up, walks round the lake to the cave, digs a vein, swims back, pillars again and sets the emberstone in the bowl); a long random-input run of 30,000 ticks on wasm (3,000 on wasm2js) with an independent body check (never inside a block or outside the world) and block conservation; ten controls, each a deliberately broken cart that must fail its named check; and the world and frame hashes equal on wasm and wasm2js.
7. **Registered everywhere an updraft-style cart is**: `CMakeLists.txt`, the shipped-cart lists and counts in the console tests, `tools/market/build_index.cjs`, the market guide, and the Linux scripts. The launcher lists carts alphabetically, so cairnlight is launcher index 1 and every later cart moved up one; `test_live_run.sh`, `test_qemu_aarch64.sh` and `test_qemu_oldglibc.sh` have the new indices, the catalog count 16, and the 9 pinned frame hashes re-taken from the host build (the launch tick moved).
8. **Not done.** Bots for all three layouts and the bridge route (the bot walks the land way out and swims back); dusk and night sheets for all places; the web page's offer of mouse look; saving (Stage 3); the ANS13 device run (the main session); `test_live_run.sh` and `test_qemu_aarch64.sh` were edited but not run by the builder. The 9th place (standing stones) is beyond the plan's eight. The runtime stays 1.2.0 (the vox natives are already in it; whether a Market cart that uses them needs a bump is open).

## CAIRNLIGHT, the Full Game: Stages A to I (2026-12-22)

The full plan is `docs/planning/plan_BLOCK_GAME_FULL.md` (branch `spec/block-game-full`). It replaces Stages 3 to 8 of `docs/planning/plan_BLOCK_GAME.md`. The user, after trying the renderer trial on their ANS13: "We need physics. Also you are not using both the left and right joystick when it is available! ... We aim for a playable game." Status of every stage: TODO unless it says otherwise. Each stage ends with something the user plays.

1. **What it adds up to.** A world that stays, that feels solid, a night worth fearing, and things to make that change what you can do. Then a bigger island, living things, four cairns and an ending.
2. **The order, and why it is not quite the expected one** (saving, night, crafting, bigger world). Physics, real light and controls go in with saving: they change the same engine, and a dark night needs the light first. The first tools and recipes go in with the night. The save format is ready for chunks and a new generator from the first day.
3. **Originality.** Another game is only the yardstick for how complete ours should be. Two old working names were too close to that game's creatures: the Drowned Flats are now the Low Fens, and the Snuffer is the Gutterwing.
4. **Numbers behind it** (QEMU instruction counts at the spike's 1.07 ns each, and unit counts under `console_run`):

   | Job | Cost |
   |---|---|
   | `vox_draw` today, distance 16 / 20 / 24, slowest 1% | 9.5 / 11.4 / 13.0 ms on the ANS13 (counted); the light prototype measured 7.4 at 16 |
   | One body moved in the core, against 2,150 units in the cart | 0.8 us |
   | Walk field of 48 x 48 columns for all creatures; in the cart it traps | 0.31 ms |
   | Shapes beyond the cube, none placed to very many | 0.3 to 0.9 ms |
   | One 16 x 16 chunk of land, made in the cart | 298,000 units |
   | A changed block in a save, mixed play | 1.66 bytes, so about 74,000 blocks in a world's 128 KB |
   | Whole tick of the finished game, typical / slowest 1% | 7.7 / 11.6 ms (estimate) |

5. **Not known:** what showing the picture costs on the ANS13. It is the first job of Stage A.

### CAIRNLIGHT Stage A: It Stays, and It Feels Solid (built 2026-12-22 on `spec/block-game-full`; see the TODO entry for what was left out)

Plan section 6.

1. **Light in the core:** the prototype of `TEXTURES_AND_LIGHT.md`, block numbers to 127, `night` 0 to 15, field of view, `vox_light`.
2. **Bodies in the core** (`body_*`, 48 of them): one collision rule for the player, creatures, items and falling blocks.
3. **Physics in the game:** speeding up and slowing down, air control, late and early jumps, running, landing, falling sand, items with weight and piles.
4. **Saving:** `blob_*`, `vox_base`, `vox_tidy`, `vox_pack`, `vox_unpack`, `leaving`; two copies with checksums; its own thread natively, IndexedDB on the web; every 30 seconds and at every pause; three worlds; a generator number.
5. **Both sticks from the first frame:** `pad_caps`, the physical D-pad as buttons 14 to 17, stick clicks 18 and 19, the mouse wheel, the page's offer of mouse look.
6. **Settings, WORLDS screen, placing outline, taking the last block back,** and three building aims after the first cairn.
7. **Done when** 200 random kills during a save never lose more than the last one, a save causes no tick over 16.7 ms on the ANS13, and the user says it feels solid after coming back another day.

### CAIRNLIGHT Stage B: The First Night

Plan section 7.

1. **Survival:** one WARMTH meter of ten embers, food that banks warmth, hearths, a bedroll, a 12-minute day with a 3-minute night, dying and finding your bundle, three difficulties.
2. **The Rimer and the Tuft,** the shared walk field (`vox_path`, `vox_toward`), spawning by light, a wind-up before every blow, knockback, `body_pick`.
3. **Making and keeping:** 14 recipes, a tool belt that picks the right tool, tools that dull instead of breaking, a 24-slot satchel, crates.
4. **Shapes,** first part: posts, plants, low half blocks.
5. **Done when** three bots survive in three different ways, one that ignores the warning dies, and the user has played three nights.

### CAIRNLIGHT Survival Built: Stage B and the First Half of C (built 2026-12-22 on `spec/block-game-full`)

Built breadth first, as the user asked ("work breadth wise first and make the full game and then go back to hone in detail afterwards"). Every item below is in the game and has a test; the polish list says what is rough. The cart is `console/carts/cairnlight/` (20 files; new: `looks2`, `things`, `use`, `survive`, `creatures`, `hints`, `menu`, `hud2`), the tests are `console/tests/cairnlight_survive_test.cjs` and the older `cairnlight_test.cjs`.

1. **The clock:** a day is 43,200 ticks (12 minutes): day 0 to 25,200, dusk to 28,800, night 28,800 to 39,600 (3 minutes), dawn to 43,200. A world starts at tick 1,500. A gale blows on some days from day 1 (14,400 to 19,200, warned from 13,200).
2. **WARMTH:** 600 points (ten embers of 60), a bank of up to 300 from food. Per second: day 0; night in the open -2; night walled in -1; in water -4 by day and -8 at night; wet for 30 seconds -1; a roof and a lamp of 6 or more +3; a lit hearth within 4 blocks +12. While a bank lasts the loss is halved and comes from the bank first. QUIET counts the cold every other second; HARSH adds 1 on alternate seconds and 30 per blow. Falls: nothing up to 4 blocks, then one ember per block. Breath lasts 600 ticks, then half an ember a second.
3. **Dying:** at 0 warmth, in a blow, a fall or the water. Everything you carried is in a bundle where you fell (four bundles of 48 stacks; a full bundle leaves the stack with you: nothing is deleted); tools stay on the belt. You wake at the next morning (`(day+1) * 43,200`) at the last hearth or the spawn with 480 of 600. Walk into the bundle and it empties into the satchel.
4. **Sleeping:** a bedroll, night 8 or more, a lit hearth within 4, a roof, no hostile within 24: about 190 ticks of fast clock to the morning, then full warmth. Something coming within 8 wakes you.
5. **Nine creatures,** each with its own thinking, spawning, fight and drops: Tuft (shy, peaceful, down), Rimer (night, avoids lamp light of 8 or more, steams away in light, crumbles at dawn, rime shards), Gutterwing (snuffs unglazed lamps and rushlights), Gnawl (eats loam, sand, turf and boards, chitin), Toll (rings an alarm that wakes everything for 900 ticks; stuffing it with down silences it), Drift (gale only, smothers rushlights and unroofed hearths), Slagling (lives in the hall, turns to an emberstone crust when wet), Stilt (digs clay on shore sand), Mossback (tame after being fed ashroot or roast on three days; follows you and carries a pannier). Blows: Rimer 2 embers with a wind-up of at least 24 ticks, Gnawl 1 (20), Drift 1 (24), Slagling 2 (28); recover 60. Limits 8 hostile and 8 peaceful. Rimer: speed 232 (3.4 blocks a second), 5 hp, blade damage 1, 2 or 3 (hands, slate, bronze); spawns 20 to 40 blocks away where the sky is 7 or more and the lamp under 4, never within 12 of a lit hearth or 24 of the lit cairn; at once 1 plus the night number (at most 6), 5 + 2 per day in all (at most 15).
6. **Things:** a 24-slot satchel (8 on the belt), stacks of 50, an item for every block (ids 1 to 47 place, 48 to 61 are not blocks), crates of 16 slots, a tool belt (pick, spade, hatchet, blade at hands, slate or bronze, edge 120 or 360, dull tools work at half speed; a whetstone sharpens), the hardness of every block, 34 recipes at four stations (hands, workstone, hearth, kiln), a kiln that takes 1,800 ticks and finishes while you are away, fires and lights that burn on the clock (hearth fuel, rushlights until dawn, lamps), food (roast 60, broth 300), doors, curtains, ladders, shutters, stairs, half blocks, signs.
7. **The goal line:** nine steps: cairn, eight loam, four cinderwood, a workstone, a pick, the first night sheltered, alive at dawn, an emberstone, the bowl. Hints teach each thing when it first matters (27 of them, the ledger rereads them).
8. **Saving:** version 2 (an 8 KB header: the player, the satchel, warmth, the belt, fires, crates and their contents, bundles, doors, hints, tame and stuffed creatures; then the changed blocks). A version 1 save from the first slice still loads (fixture `console/tests/fixtures/cairnlight_v1_save.bin`) and is written back as version 2.

**View and light (user 2026-12-22, "a bit more view distance and better lighting"):** the VIEW setting (NEAR 16, NORMAL 20, FAR 24 blocks, default NORMAL. There is no automatic step down: the cart has no way to read the wall time of a tick, so view 20 has no safety net on the ANS13 until a native gives one), a five-phase sky (day, first gold, sunset, afterglow, night) and a night lantern that reaches 11 blocks (6 by day). The big jump waits for the GPU renderer: lit faces by side, smooth light across a block, darker caves with a wider lamp pool and a fogged last quarter are core changes. Before and after at six places: a work folder outside the repository (top row before, bottom after).

**Polish list (left rough on purpose, in order of what the user will feel):**

1. Creature art is 16 to 32 pixel sprites with one pose each: walking and windup frames, shadows, hurt flashes.
2. Creature sounds are generic tones; a Toll bell, a Rimer creak and the wind need real mixing and distance.
3. Stairs, half blocks, shutters and signs are whole cubes (shapes are not in the engine yet, flag bits 8 to 13 are reserved). Doors, curtains and ladders are cart-side tricks and cost a few units each.
4. The walk field is one `vox_path` every 16 ticks for all creatures: crowds bunch at a door; no climbing.
5. The make page lists all 34 recipes in one scroll; it wants groups, icons for ingredients and a count of what you could make.
6. Balance: the numbers above are first guesses; nobody has played three nights on the ANS13 yet.
7. Hints are text only; a few teach by showing (pointing at the thing).
8. Spawn rules for peaceful creatures are by region only; the wide island (Stage D) decides the real map.
9. Sleep skips creatures and weather instead of simulating them quickly.
10. The kiln and hearth fuel use fixed times; fuel types should burn at their own rate in the UI (a bar).
11. Frame cost (units of the 1,000,000 budget; about 13.5 ms of wall time per million on this machine): a typical tick with the view is 187,000 at view 16 (the renderer is 108,000 of it; the spec guessed 75,000 typical); with 16 creatures in view at night (8 Rimers, 8 Tufts, a fresh world per view) the median is 258,000 to 273,000 and the p99 374,000 at view 16, 383,000 at view 20 (the default) and 391,000 at view 24: the spec's p99 of 300,000 is NOT met with 16 creatures (the test limit is 400,000; the likely cause is the walk field `vox_path` recomputed every 16 ticks and eight Rimers thinking); the worst tick in 20,000 random ticks was 444,000 (the satchel's making page); sowing the island is at most 397,000 a tick for 128 ticks; a save tick is 299,000. The Rimer thinking and the `fires_tick` loop could be spread over more ticks, and big global arrays are only touched through slices (GA-PERF-07 is still open in the compiler: a function that names a 2,048-word array pays 2,048 units a touch).

### CAIRNLIGHT Stages C to I

1. **C. The workshop:** kiln, tinstone, copperstone and bronze, glass, lamps; doors, shutters, stairs, half blocks, ladders; flowing water and buckets (`vox_flow`); seeds; the Builder world.
2. **D. The wide island:** 512 x 64 x 512 in 16 x 16 chunks through a moving window (`vox_shift`, `vox_restore`) with fixed memory of about 1.5 MB; four regions and a peak, three depth bands, slag, 24 landmark kinds, old roads, drawings that teach recipes, sky-iron, a map. Today's island stays as SMALL ISLE.
3. **E. Living things:** Gutterwing, Gnawl, Toll, Drift, Slagling, Stilt, Mossback; taming; three crops; sleet, ashfall and gales; the year of Thaw, Ash and Frost, with lakes that freeze.
4. **F. The four cairns:** Fen, Teeth and Rime beside the first, each with two or more answers of like cost; Deeds.
5. **G. The long night:** the Great Cairn, the ending, Long Night with a global scoreboard.
6. **H. Ship:** worlds as files between web and handheld, a virtual stick for phones, icon, bootloader, guide, name checks, Market.
7. **I. Later, only if the user asks:** endless outer isles; two players. Live play is not promised: carts have no network, and the plan says what it would take.

### CAIRNLIGHT Full Game: Risks and Questions

1. **Risks with numbers** (plan section 8): showing the picture on the ANS13 is unmeasured, with 5.1 ms left for it in the slowest 1%; the finished cart is estimated at 44,000 of our 45,000 code operations; reading one byte of a 128 KB global array is charged 16,384 units until GA-PERF-07 is fixed.
2. **Questions for the user** (plan section 9), with the defaults the work goes ahead on: a large island with an ending (yes); one WARMTH meter (yes); things never lost on dying, and a QUIET choice without hostile creatures (yes); sending worlds as files instead of live play (yes).

## Ember Pinball: Real Table Physics and No More Loops (user-requested 2026-12-22)

The user: the ball gets stuck in a loop at the two slingshots, "up into the left" and down again; the kicks should vary a little with
the hit, the path should differ a hair from run to run "just like if the table had shifted a little", and the table needs real
forces: a little drag, the slope. Design, numbers and tests: `docs/planning/plan_PINBALL_PHYSICS.md`.

**Found (measured with simulated players, 2026-12-22):**
1. The loop is real: 29 % of a casual player's balls and 37 % of a practiced player's fly the same lap at least twice (right slingshot, left, right,
   rune targets, back), up to 18 rounds in 28 s. The cause is a kick that always ends at the same speed together with flight that loses nothing.
2. Two traps the user did not report: an endless bounce on the end of the first rune target that scores for ever, and dead balls in a
   notch where the feed rails meet the flippers. 19 to 46 % of simulated games never ended because of them (cut at 500 s).
3. Native builds start every cart from the same random seed.

**Work:**
1. A fresh seed for every cart load in windowed native play; `--seed`, headless, scripted runs and golden hashes stay repeatable.
2. The table model in the cart: rolling resistance, drag, rubber that returns less of a fast hit, friction with spin, slingshots
   and bumpers that add to the ball's speed according to where and how hard it hits, flippers that speed up, a table that leans a
   hair differently each game, and the geometry fixes. Prototyped: 0.9 % and 1.0 % of balls repeat a lap, no dead spot, a third fewer units a tick.
3. `console/tests/pinball_test.cjs` in the web gate, with a control for each check (harness in `console/tests/pinball_bots/`).
4. **User decision: the scoreboard.** Typical scores fall by 35 to 70 %, and scores posted from the old table may come from the
   endless lane. Recommended: a fresh board; the alternative is to clear the old one. Until then the board stays as it is.
5. The user plays it on the web and on the handheld and judges the feel.

**Status 2026-12-22:** items 1 to 3 are built on `feat/pinball-physics` (seed fix and physics as two commits, not pushed). With 600 games for each of four
simulated players the share of balls that fly the same lap twice fell from 28.6 % (casual) and 37.4 % (practiced) to 0.9 % and 1.0 %, hung games from 19 to 46 % to 0 to 0.5 %, and a tick costs 183,000
units on the module (was 285,000; worst 286,000, was 454,000). `pinball_test.cjs` runs in wave 2 of the web gate. The scoreboard decision (4) is made and built (2026-12-22): the cart posts to a fresh board `table2`, the old `main` board stays unused, the local records start again with the old best kept as OLD TABLE BEST (save slots 5 and 6), no server change and no manual step. Open: the feel check (5); the aarch64/QEMU
frame-hash run was not done here (the pin `e122175c` comes from the x64 build).

**Review fix 2026-12-22 (a ball resting on a wall tip):** a ball laid at rest on the top of ten wall ends (the lane dividers, the slingshot tops, the inlane wall tops, two arch ends) could stay for up to 370 ticks (6 s): `bounce` rounds its impulse to whole units, and a settling contact within about 14.5 degrees of vertical lost the sideways part of gravity entirely. `bounce` now puts what the rounding drops into the ball's carried fractions (`fx`, `fy`), so the lean of the normal always moves the ball. Result: 1,336 tip starts (seeds 1 to 8), none held 2 s (was 90), slowest 93 ticks (was 370); slowest grid start 257 ticks (was 531); balls still for 3 s or more 0.0 % for all four simulated players (240 games each), longest still 0.7 s; the lap figures stay at 0.0 to 0.1 %. `pinball_test.cjs` now limits the slowest start (400 ticks) and the tip starts (none held 2 s, slowest under 150 ticks), with the control `noCarry` (the old rounding) that must fail both; the `noPosts` control now needs seeds 1 and 2 at a step of 3 to show its trap. The frame-hash pin `e122175c` is unchanged (55 ticks, before any contact). Also: the unused `Options.fresh_seed` was removed; the single ball-search timer is still shared by all balls (a cradled ball keeps it quiet), harmless now that nothing rests.
## Filter Lab and Classic Filter Models (user-requested 2026-12-21)

The user, 2026-12-21: "You know what else we need, I think, is filter emulation like the famous Korg filter. And if it's not too crazy, maybe we should use our live audio VST system as the basis for designing our filters. Set up a test harness where you can enter in spectrums and analyze the results to see if your filters are behaving correctly and create the code in an Ember script for each filter. Then you can just drop them in place for use in our music system." Plan: `docs/planning/plan_FILTER_LAB.md`.

1. **The lab (`filter_lab`, `tools/filter_lab/`).** A command-line tool that compiles a filter script with the VST wrapper's own `ProcessPlan::compileSingleScript` (same JIT, `@realtime` rules and `audio_*` natives), so a script that passes runs unchanged in the VST and hot-reloads. Signals are entered as spectra (white, pink, brown, a tilt, or Hz/dB breakpoints) and played as periodic multisines or noise; there are also log sweeps, sines, combs, band-limited saw, square and pulse at a pitch, and impulses, at 44.1, 48 and 96 kHz and any block size. It measures magnitude and phase (multisine; the swept-sine and Welch estimators of the plan are not built), the -3 dB point, slope, resonance peak and Q, self-oscillation onset and pitch tracking, THD and the harmonic profile against level and drive, aliasing, DC, stability under torture, denormals with FTZ off, zipper and clicks, smoothing time, block-size and channel invariance, hot-reload continuity and CPU. References are each circuit's analog model and its exact trapezoidal twin, per-filter nonlinear targets, and (added in review) a finely stepped RK4 integration of each circuit's equations as the large-signal ground truth (`nlref`). Output: PASS/FAIL per check, a Markdown report with SVG plots (the PNG spectrogram of the plan is not built), CSV, and WAV renders (OGG copies for listening go to a work folder outside the repository). The harness's block runner moves to a shared `plan_runner.hpp` first, with identical output.
2. **Four filters in Ember** (`examples/filters/`, one self-contained VST script each, zero-delay-feedback and prewarped, with the circuits' nonlinearities and 1x/2x oversampling; the 4x stage was cut). Our names, with the circuit each models named only in comments and docs: **Howl** (the MS-20 filters: Korg35 Sallen-Key "Classic" and LM13600 OTA "Late", LP, the real 6 dB/oct HP, and HP-to-LP series), **Cascade** (the four-pole transistor ladder with pole-mixed modes), **Prism** (the SEM-style state-variable filter: LP-notch-HP morph and BP) and **Squelch** (the TB-303-style diode ladder). Targets are pinned per filter in the plan (section 4), derived from Stinchcombe's published circuit analyses and the TPT literature; no third-party code is used. Each per-sample core is written in a small f64-only subset with no natives, so it can be translated mechanically to C++ and JavaScript; bit-exact parity holds for the core given `fx_g` and `fx_c`, while the glue (`tan_f64`, `exp_f64`, `log_f64`, `audio_*`) needs its own subset implementation or a stated tolerance.
3. **Tests.** CTest `filter_lab_selftest` (the analysis against analytic answers), `filter_lab_controls` (a textbook biquad must measure within 0.001 dB; broken mutants must each fail exactly their listed checks: the plan lists 19 filter mutants, 8 are built) and `filter_lab_howl`, `_cascade`, `_prism`, `_squelch` at a quick tier. CTest gates only exact outcomes; time is printed.
4. **Music-system integration: the user chose option (a) on 2026-12-22** (the filters in Ember form everywhere; see the section "Ember to WebAssembly and the Filters in Ember Form" below, whose measurements replace the cost figures here). The options as they were put (plan section 6): (a) run the Ember scripts in the console's audio path (native JIT; the interpreter in an AudioWorklet on the web); (b) a generator that turns the validated Ember cores into C++ for `pocket_audio.hpp` and an AudioWorklet in JavaScript, with bit-exact parity tests on the cores and tolerance tests on the glue; (c) a hand port. Measured on 2026-12-21 under qemu-aarch64: the ladder probe body costs about 815 instructions per sample on the Ember ARM64 JIT plus about 350 of per-sample native glue, against about 67 in C++. Projected for three filtered lanes at 48 kHz on the ANS13: (a) 40 to 115% of one A35 core, (b) and (c) 3 to 9%. Recommendation: (b), with a per-lane bus filter (`filter <lane> <type> cut .. res .. env .. dec ..` in tune text and a `music_filter` native), sequenced after `feat/music-slide-lead` merges and not reusing its field-0 bits. Decisions D1-D6 are listed in plan section 6.6.

**Status (2026-12-21, branch `feat/filter-lab`):** L0 and L1 are built and committed. L0: `examples/vst3_wrapper/plan_runner.hpp` and `denormal_guard.hpp`, with `vst_dsp_harness` output byte-identical. L1: `filter_lab` (`tools/filter_lab/`, user guide `docs/FILTER_LAB.md`) with `run`, `measure` and `selftest`, 17 checks, spectra as breakpoints or colours played as multisines, Markdown/SVG/CSV reports, and CTest `filter_lab_selftest` and `filter_lab_controls`. Controls: a textbook f64 biquad measures within 0.001 dB and 0.01 degrees; the shipped `filter_vst.ember` passes at its honest accuracy (finding: f32 coefficient rounding costs 0.034 dB at 50 Hz, Q 10; fixed 0.005 smoothing is rate-dependent); a deliberately broken `filter_vst` copy fails `response` and `resonance` and nothing else; 11 stand-in mutants (of the controls) each fail exactly their listed checks. The plan's 19 filter mutants (of Howl, Cascade, Prism and Squelch) and the checks `selfosc`, `nonosc`, `compress`, `contrast`, `alias` need the real filters and come with F1 to F4. F1 (Howl) is next.

**Status (2026-12-22, branch `feat/filter-lab`): F1 to F4 are built.** `examples/filters/` holds Howl (the MS-20's Classic and Late characters, LP, 6 dB/oct HP, series), Cascade (transistor ladder: LP24, LP12, BP12, HP24, `Comp`), Prism (SEM-style SVF: LP/notch/HP morph and BP) and Squelch (TB-303 diode ladder, `Comp`, `Thin`), each one self-contained VST script (assembled from `examples/filters/parts/` by `assemble.sh`), trapezoidal and zero-delay-feedback, with the circuits' nonlinearities, 1x or 2x oversampling and per-sample smoothing, and each with a lab spec (`howl.flab` and so on) that passes at the quick tier against closed-form circuit models (response within 0.05 dB and 0.5 degrees, -3 dB points, slopes, resonance, self-oscillation pitch, THD, compression, DC, torture, denormals, zipper, glide, block, channel, reload and rate invariance). New lab pieces: checks `selfosc`, `nonosc`, `compress`, `contrast`, `alias`; `render` and `design-halfband`; five filter mutants. Listening renders (saw bass line through a slow cutoff sweep at low, medium and high resonance for every filter, plus the MS-20 driven into its scream) and a response contact sheet are in a work folder outside the repository. Deviations and findings (2x oversampling only, no CV, Howl Classic and Prism alias above the plan's -50 dB at 48 kHz, zipper pinned at -46 dB, 14 of the plan's mutants not built) are in `docs/planning/plan_FILTER_LAB.md` section 10. The integration into the console's music (stage I) waits for the user's listening verdict and D1-D4.

**Review fixes (2026-12-22, branch `feat/filter-lab`).** (1) Prism under heavy drive emitted non-harmonic junk that its own circuit does not make (-3.5 dB at the gated point against the circuit's -84.7 dB; the plan had recorded it as aliasing and named 4x oversampling as the remedy, which was the wrong diagnosis: it is the trapezoidal step against the flat-topped integrator saturators). Prism's drive was bounded to +4 dB (-123.6 dB at Quality 0, -93.9 dB at Quality 1 at the gated point; item (6) found the cause was the step, not the level, so the bound is now only the level the circuit reference is gated at, `FX_DRIVE_DB`), the plan section 10 and the spec comment are corrected, and the vacuous `alias` pin (`x,-15`) is replaced by `-60`. (2) New check `nlref`: the large-signal ground truth, each circuit's equations integrated by RK4 (`tools/filter_lab/ref_ode.cpp`), compared with the script at Drive 1 by non-harmonic energy, peak and fundamental; validated against the analog models in the selftest; all four filters gated on it; mutant `m_hotdrive_prism` (the former drive) fails it. (3) `nonosc` windows scale with T60 and the printed target is the gate; mutant `m_longring_prism`. (4) A non-finite input sample no longer poisons the filters for good (input and output guards in the shared glue; new check `nonfinite`; mutant `m_noguard_cascade`). (5) The plan's sections 0, 6.3, 6.5 and 10 note 4 now say that bit-exact parity holds for the cores given `fx_g` only. (6) Second review (2026-12-22): Prism at Quality 0 latched into a full-level oscillation after one click at a high Cutoff (the circuit and Quality 1 decay), and hot input still made junk; the cause is the plain trapezoid against the flat-topped saturators (an exact nonlinear solve latches too), fixed in the core by a discrete-gradient (energy-conserving) step with no change to the small-signal response; new check `decay` (impulse then silence, Quality 0 and 1, Cutoff to 20000, kicks 1 and 4, 44.1 and 48 kHz), `nlref` widened to Cutoff 12000 to 15000 and above 0 dBFS, mutant `m_trapezoid_prism`; what stays off the gates (Quality 0 hot-peak overshoot from the prewarped slew, the circuit's jump resonance at 0 dBFS, Quality 1 Cutoff 15000 above 0 dBFS at -49 dB against a -50 gate) is in plan section 10. (7) Third review: Prism's Newton loop clamped to the bracket before it tested for convergence, so a step that rounded to zero was thrown away and the loop bisected for 18 to 40 iterations (5 to 12 times the cost, over real time at 96 kHz Quality 1, a noise floor on silence); it now tests convergence first (2 to 3 iterations on average, exact zero on silence), with new check `silence` and mutant `m_bracketfirst_prism`, and the filter_lab CTest timeout is back to 300 s. Quality 0 at Cutoff 12000 to 15000 with a strong or high tone makes junk its circuit does not (plan section 4.3): a two-steps-per-sample fix was tried and rejected, so it is documented (core, head, `prism.flab`) and printed as `nlref gate=0` rows. `nlref` gained `ramp`/`lv0`/`settle_s` (the jump resonance is gated per branch: the script reaches both of the circuit's responses) and `gate=0`.

**Order:** L0 (shared runner), L1 (the lab, controls and mutants), F1 Howl, F2 Cascade, F3 Prism, F4 Squelch, R (full reports, device instruction counts, renders to the user), then I (integration, its own plan), after the wasm backend and the native audio tier (next section).

## Ember to WebAssembly and the Filters in Ember Form (user decision 2026-12-22)

The user, 2026-12-22, final: "for the filter usage, I want you to use the filters directly in ember form. On platforms with JIT, that will be perfectly fine, and for Wassam. you were gonna need to extend our compiler tooling to allow us to pre compile straight to WASM assembly or finish Wasmjit". Plan: `docs/planning/plan_WASM_BACKEND.md`, branch `feat/wasm-backend`.

1. **One emitter, two routes.** ThinIR to a WebAssembly module (`src/thin_emit_wasm.{hpp,cpp}`). Ahead of time first (`ember_cli emit-wasm`), which the filters use. Then at load time inside our own web module (the "wasm JIT"), which the carts use. No earlier code generator existed; the web runs a ThinIR interpreter compiled to wasm.
2. **The filters on the web:** compiled modules in an AudioWorklet, one instance per lane, driven by the same `AudioContext` the VST scripts see. Where a worklet is not available the lane plays unfiltered and says so once.
3. **The filters on native:** on the JIT, called from the audio thread. Measured under QEMU, the shipped filters take 17,996 to 27,147 aarch64 instructions a sample at Quality 1 against 1,357 to 2,134 in C++, far above the filter plan's projection. The existing passes and register allocator recover 9 to 12%. So the ARM64 JIT gets an audio tier (intrinsics, whole-graph inlining for `@realtime`, float registers, loop work), and the scripts get control-rate parameters, a cheaper half-band and fewer divides. **Target: three filtered lanes under 25% of one Cortex-A35 core, measured on the device.** The plan's estimate, before any device measurement, is that three lanes fit at Quality 0 and not at Quality 1.
4. **Bit for bit.** The same script must give the same bits on the interpreter, the x64 JIT, the ARM64 JIT and wasm. `tan`, `exp` and `log` differ by 1 ulp between libraries, so the filters get their own, written in Ember. A conformance suite comes first, with emitter mutants that must fail it.
5. **Later:** the music integration (the tune text's filter line, `music_filter`, per-lane buses; first use Cinder Run's bass, which the user invited) after `feat/music-slide-lead` merges; then the carts on the wasm backend, which today run 19 to 67 times slower on the interpreter than on the JIT on the host. **J0 measured, 2026-12-22 (branch `feat/carts-wasm`, throwaway build):** p50 tick under node, interpreter then WebAssembly: Ridge Run 4.04 and 0.062 ms, Mosskeep 2.76 and 0.146, Steamworks 2.15 and 0.048, Cairnlight 6.16 and 0.717, with the frames and units of 27 carts equal to the interpreter's. **J1b to J1e built, 2026-12-22 (branch `feat/carts-wasm`, plan 12.16):** the page starts a cart on the interpreter, compiles it to WebAssembly in the background and switches at a tick; Ridge Run 4.5 to 0.07 ms p50, every bundled cart 0.006 to 0.17 ms; the meter names the back end; the Interpreter box and `?backend=interp` turn it off; community, shared and imported carts and the pure-JS module stay on the interpreter until J1f (the fuzzer). This is step W-RUN-1 of "Faster Web Runtime"; the detailed plan and its stages J1a to J1f are section 12 of the plan. **J1a done, 2026-12-22:** the emitter's imported-memory mode builds a module for each of the 16 bundled carts, the 3 market carts and the 6 drafts, node's engine accepts them all, and the suite compares 385 scripts on it (results in 12.15); running them in the console is J1b. **J1 fix, 2026-12-22:** a recursive cart stays on the interpreter (two traps the review found: a large array local in a recursion, many scalar locals in a recursion); none of the 25 bundled, Market or draft carts recurses.

**Order:** W0 (conformance across the existing backends) -> W1, W1b (the emitter) -> W2 (the filters compiled) -> W3 (the worklet); N0 to N5 (the native audio tier and its device measurements) beside them after W0; S1 (the script changes) after the Prism fix on `feat/filter-lab` merges; then M (music integration, its own plan), J0 (done) and J1a to J1f (carts).

**Status (2026-12-22):** the native audio speed-up (N0, N1, N2 part one) and W0 to W2 (below) are built; the rest is planned. Two defects found while planning go into W0: the interpreter cannot call `audio_store_sample` (an unsupported native shape), and `lerp_f64` and `lerp_f32` are fused on aarch64 but not on x64 (`ember_ext_math` lacks `-ffp-contract=off`).

**Native audio path first speed-up (N0, N1, N2 part one; 2026-12-22).**

`filter_bench` (`tools/filter_bench`) measures the filters the way the VST wrapper runs them: ns a sample, percent of one core, median and p99 per block, an output hash, and a C++ biquad baseline; `count_insns.sh` counts aarch64 instructions a sample under QEMU and `ref_hashes.sh` pins the outputs. The wrapper's compile (`examples/vst3_wrapper/audio_pipeline.cpp`) now takes `AudioJitOptions` (`--opts`, or the environment variable `EMBER_AUDIO_JIT`; default is all on, `none` is the old path): the IR passes with the new `boolbranch`, whole-module inlining, the register allocator, and `CodeGenCtx::audio` code-generation flags that only that compile sets (inline sample loads and stores marked by `NativeSig::intrinsic`; ARM64 value forwarding, operand forms, compare-and-branch, scaled indexed array access, no jump to the next block, SP-relative far frame slots; x64 compare-and-branch, layout, inline samples). Outputs are bit-identical in every configuration. Quality 1 on aarch64 went from 18,711 / 22,654 / 19,158 / 27,467 to 9,073 / 11,428 / 9,363 / 13,914 instructions a sample (Howl, Cascade, Prism, Squelch); x64 is 1.3 to 1.4 times faster. The C++ floor is 1,357 to 2,134. Tables and the left-over list (float registers, budget and depth checks, the half-band loops, x64 operands, device cycles) are in `docs/planning/plan_WASM_BACKEND.md` section 10. The device run is the main session's.

**W0, W1, W1b and W2 built (2026-12-22, branch `feat/wasm-backend`).** `ember_cli emit-wasm` compiles a script ahead of time to one WebAssembly module (`src/thin_emit_wasm.{hpp,cpp}`, `src/wasm_writer.hpp`, `src/wasm_build.{hpp,cpp}`), with a script profile and the audio profile the filters use (`ember_block`, `ember_save`, `ember_load`, the host block and the exported addresses). The emitter refuses what it has no exact form for, with the op and the line (by-value aggregates, slices, strings, try/catch, indirect calls, `FMod`, the heap natives, libm natives beyond `tan`, `exp`, `log`); everything scalar, every integer width, the saturating casts, bounds and budget and depth traps, global arrays and the audio and math natives are supported. The conformance suite (`ctest -R backend_conf`, `tests/backend_conf/`) compares the ThinIR interpreter, the x64 JIT, the ARM64 interpreter and JIT under QEMU and wasm under node on 266 compiled scripts (the lang corpus, a float and an integer semantics matrix and one hand-built IR case), result bits, traps with line, column and operands, budget units and a globals hash, with the passes off and on: 0 mismatches. All 12 emitter mutants fail it; an empty corpus and a deliberate difference are reported. The interpreter's missing native shapes and the fused aarch64 `lerp` are fixed. The four filters compiled to wasm give the same 96,000 output samples as the x64 JIT for Quality 0 and 1 over a moving-cutoff scene (largest difference 0), under node and inside an AudioWorklet in headless Chromium, and `ember_save`, `ember_load` and `ember_block64` match the native `save_state`, `load_state` and `process_f64` (the test found a 8,192-byte state scratch that was 48 bytes too small for the filters' state; now 64 KiB); `Math.tan/exp/log` differ from glibc by at most 1 ulp on 1 to 10 percent of the calls and the f32 output still does not change. Under node the wasm runs a lane at 218 to 731 ns a sample, 2.8 to 4.2 times faster than the x64 JIT and 57 to 122 times faster than the interpreter. Tables, the mutant list and the open items are in `docs/planning/plan_WASM_BACKEND.md` section 10.4. Not wired into the console synth.

## Music Filters (user 2026-12-22, branch `feat/music-filters`, stacked on `feat/wasm-backend`)

"feel free to use some filters too if you want for some baselines"; "I want you to use the filters directly in ember form"; "the driving games music could use some improvement also with slides and filters". Plan: `docs/planning/plan_MUSIC_FILTERS.md` (the stage M of the wasm plan).

**Built 2026-12-22.** The tune text has a `bass <wave> [vol]` header word and a `filter <lead|bass|arp> <type|off> [cut res env dec drive key]` line; `music_filter(lane, cut, res)` is console native 129; music records carry the lane in bits 22-23 of field 0 and `ec_audio_filters()` gives the table. Native: the four Ember filter scripts are JIT-compiled on a worker thread and run per lane on the audio thread, never allocating or blocking there; lanes sum into buses, and a measured safety cut returns to the dry sound. Web: the same scripts as wasm in an AudioWorklet. The glue in `examples/filters/parts/shared_b.ember` carries the per-note envelope and key tracking (bit-identical with the new parameters at 0). Both web modules rebuilt; the Music panel has a bass wave and a filter row per lane with presets. The handheld defaults to quality 0 and two lanes. Measurements and the parity table are in the plan. **Basslines (2026-12-22, plan section 5):** Cinder Run and Ridge Run filter the bass only, with a sound of its own for every tune (embers, growl, acid; warm pluck, rubber, slow sweep, heavy and dirty) that follows speed, danger, hang time and the vault; set by measuring how audible the lead stays and that the mix never peaks above the old one's loudest passage; the user approved them by ear on 2026-12-23. **Review fixes:** a dead web filter processor (WebAssembly off, failed compile) plays dry with one log line instead of silence; the native safety cut lifts once after 6 s (a second trip stays until the next cart) and the exit line reports `trips=` and `first_trip_s=`. **Third round (2026-12-22, plan section 10).** The ANS13 measured (Cortex-A35 at 1.3 GHz, quality 0): dry 4.2 percent of a core; one filtered lane 45 percent on average, 54 at p99, never cut; two lanes tripped the safety cut within 0.4 s, three at once; quality 1 tripped with one lane; the four scripts took 5,475 ms to compile, so for 5.5 s after a cart started the filtered bass played its raw saw or square. Now: the native lane filters are machine code made at build time by `ember_aot` from the same Ember scripts (the tool Cinderbox uses; a cross build runs it under qemu), `EmberLaneFilters::init` takes 0.2 ms on a PC and the first note of a tune is filtered; `ember_aot` had been built without the audio JIT's pass recipe (24 percent slower code), it now uses the shared recipe (`examples/vst3_wrapper/audio_jit_recipe.hpp`) and equals the JIT's speed with identical output (eight renders of the real tunes at quality 0 and 1 have identical hashes before and after). A filtered bass now has a `fallback WAVE [VOL]` line (default `triangle 10`, the old bass): a note that does not join a lane (not ready, after the safety cut, over the lane limit, no AudioWorklet) plays it from its first sample, never switching inside a note; record field 0 bits 24-30 carry it; only the Ridge Run and Cinder Run music pins moved. The handheld filters ONE lane (order bass, lead, arp). Master merged (`music_filter` is native 129; Hearthbox's sequencer core got the filter table). `pocket_filter_timing --stream` plays the real drive and chase tunes and prints when the first filtered note sounds; the device run is `device/RUN.sh` (main session). **Open:** the second device timing run (`device/RUN.sh`: no compile at start, one lane near 45 percent), the user's ear on the basslines was settled on 2026-12-23: approved ("Go ahead for the music filters" after the seven before/after clips).

## Wasm Backend Review Fixes: Block Size and Stack (2026-12-22, branch `feat/wasm-backend`)

Two defects from the review of the wasm emitter, neither on the filter path.

1. **`ember_block` and `ember_block64` refuse frames above `ember_max_frames` (512).** Before, any count was written to `ctx.block_size` and returned 0, so the sample helpers read and wrote past the 4096-byte channel buffers (3000 frames overwrote the script's globals). The wrappers now return 1 and run nothing; a host must split a longer block. Test: `tests/backend_conf/audio/clamp_check.cjs`, run by `ctest -R backend_conf_controls`; it fails without the fix.
2. **The shadow stack is sized for the call-depth limit and the prologue check cannot wrap.** The check subtracted the frame from the stack pointer as an i32 and compared afterwards, so a frame larger than the remaining stack wrapped, passed, and died in `memory.fill` as an unlabelled engine trap (a local `i64[2000]` with recursion depth 100: native gave a result, wasm `TRAP illegal instruction`). Now it compares `sp - stack_limit < frame` first, so the failure is a StackOverflow site. The stack is also `max(1 MiB, max_call_depth x the largest frame)`, capped at 256 MiB, so any program the native backends run within `max_call_depth` (512) runs on wasm too; beyond the cap it is a StackOverflow trap. Test: `tests/backend_conf/matrix/stack_frames.ember` (depth 60, 100, 400, the depth limit at 1,000,000, budget) compared on every backend; without the fix depth 100 and 400 mismatch. Known difference left (the reverse of what an earlier draft claimed): the front end rejects a function whose locals exceed 32,768 bytes, so the derived wasm stack tops out near 16 MiB and the 256 MiB cap is never reached. With a frame near that limit (`i64[4090]`) and recursion depth 500, the interpreter and wasm return a result and the x64 JIT segfaults the process on the 8 MiB native stack; with `ulimit -s unlimited` the JIT matches wasm, including the stack-overflow trap at depth 511. Carts run on the JIT, so this is queued in TODO.md. The conformance runner now runs its scripts on a thread with a 256 MiB stack, so `stack_frames.ember` (frames of about 16 KB to the depth limit, which needed 98% of an 8 MiB stack and crashed at `ulimit -s 8000`) no longer depends on the process stack limit. **Found by the merge with master's final Prism (2026-12-22):** (a) the `ssa` pass dropped a slot that has no value on a loop's entry edge (`hn`, first assigned inside Prism's Newton loop) after the other slots had already been renamed through its loads, so `h` took the wrong value on the back edge: the audio recipe made Prism silent and the wasm emitter refused it (`v238 is defined with two value classes`). `opt_ssa.cpp` now repeats phi placement and renaming without the dropped slots until none is dropped; test `ember_passes_fix_ssa_dropped_slot_loop_phi` (`tests/lang/valid_fix_ssa_dropped_slot_loop_phi.ember`, fails without the fix). (b) The worklet comparison for Prism is no longer bit for bit (110 of 96,000 samples, at most 1.9e-9, from Chromium's `Math.tan/exp/log` against glibc's); it accepts 6e-8 absolute, the module itself is still compared bit for bit under node with the libm replayed. (c) CI: the backend_conf label runs in its own `backend-conf` job only (excluded from macos-arm64 and linux-arm64-qemu), and the runners are not built on Windows.

**Order:** L0 (shared runner), L1 (the lab, controls and mutants), F1 Howl, F2 Cascade, F3 Prism, F4 Squelch, R (full reports, device instruction counts, renders to the user), then I (integration, its own plan) after the user's decisions.

## The Filters as a VST3 Plugin with an Ember Pocket Menu (user-requested 2026-12-22)

The user, 2026-12-22: "I want you to bundle all of our cool filters we made into a standalone VST plugin with a cool Ember game console style menu." Hosts: Cakewalk/Sonar and Cubase first, then FL Studio. Builds: Windows x64 first, macOS second (Apple Silicon and Intel), Linux for our own tests. Meant for musicians who may also program, so it opens up the code. Plan: `docs/planning/plan_FILTER_PLUGIN.md` (branch `feat/filter-plugin`, from `feat/filter-lab` 5171658).

1. **One file, four filters.** Howl, Cascade, Prism and Squelch in one `.vst3`, two slots in series, 51 parameters with ids that never change, constant latency, a 20 ms fade when switching. The scripts are read from `examples/filters/` at build time, so filter fixes arrive by merging.
2. **Ember runs without a JIT for the built-in filters.** A macOS host may forbid new executable memory, and no public source says what Cubase or FL Studio allow. So a build tool compiles the scripts with Ember's own emitters, replaces every baked address by a load from a table behind the call context, and links the bytes as ordinary code. A probe did this for all four filters: bit-identical to the JIT on x64 and on ARM64 (qemu), independent instances, no `src/` change. The JIT serves only the player's own scripts.
3. **The menu is an Ember script** in the console's palette, font and sprites: a short boot with the flame, the filters as carts, a page of knobs with a measured response curve and meters, presets, a scope. A mock runs on `console_run` (`docs/planning/filter_plugin/`).
4. **The code side:** the running filter's source in the window, "edit a copy" in one's own editor, hot reload on save with the last good version playing on, a template, own scripts as extra carts with eight assignable knobs, the source saved in the project. Bad and slow scripts are tried on a worker thread before they reach the audio thread.
5. **Defects found in the VST3 wrapper:** `kIsBypass` has the value of "program change"; the Windows error codes are the non-Windows ones; the output is flagged silent whenever the input is, which can cut a ringing filter; stereo only; scripts can read and write raw memory. The header is fixed in stage P0, the rest is avoided by the plugin's own engine. Steinberg's validator and pluginval join the plugin's CI, because our tests share our header.
6. **Largest open risk: speed.** Stereo at 48 kHz costs 18 to 36% of one core of a Ryzen 7700X at full quality. Release gate: at most 8%, or Eco as the default. This depends on the JIT work on `feat/wasm-backend`.

**Order:** P0 (header fixes, generator, CI on three systems), P1 (engine), P2 (window and menu), P3 (code side), P4 (Windows package, version 1.0), P5 (macOS), P6 (second slot's page, installer, signing), P7 (editor in the window). Decisions D1 to D7 for the user are in plan section 11.

## Filter plugin build status: Cinderbox P0 to P2 (2026-12-22)

Branch `feat/filter-plugin`; details in `docs/planning/plan_FILTER_PLUGIN.md` ("Build status"). Done: the ahead-of-time generator `ember_aot` (bit-identical to the JIT on Linux x64, Windows x64 and macOS arm64, CI), the combined plugin `Cinderbox` (four filters, two slots in series, 54 parameters with fixed ids, state, click-free switching, constant latency 134), the shared window shell with Win32, Cocoa and X11 backends and a test screen, the output safety stage (guard, limiter, DC servo, runaway guard), the test host `plugin_host` and its own CI workflow (Windows, macOS arm64, Linux, sanitizers). Open: Intel macOS needs x86-64 entry thunks in `src/` (advisory job); the menu as an Ember script and presets (P2 remainder), the code side (P3), the speed gate (P4), real-host hand tests in Cakewalk, Cubase and FL Studio, the macOS hardened-runtime result, the second plugin (instrument) on the same shell.

## Ember Pocket: a Status Bar on the Handheld Screen (user-requested 2026-12-22)

The user, 2026-12-22: "currently on the 720 by 720 screen on our mobile game player, there's a gap bar at the bottom. Instead of that, I would like that gap to be at the top and have indicators for battery and Wi-Fi, along with the time if possible, and whatever else you think might be good for a status bar. Make them sleek, subtle, and stylish".

**Design:** `docs/planning/plan_STATUS_BAR.md` (branch `feat/handheld-status-bar`), with mockups in a work folder outside the repository.

- **Layout.** On the ANS13 the picture stays 640x576 at 4x and moves from (40, 72) to (40, 104). The bezel is then 40 px on the left, right and bottom, and one 104 px bar sits at the top. The strip at the bottom and the cropped bezel art go away. Other sizes follow one rule. Where there is no room above (1280x720), the readouts go to the corner of the right margin; with no wide margin either, nothing changes.
- **The row.** LED, the running game's name (the wordmark in the launcher), the stripe, the time, Wi-Fi, battery. It is thin type at the panel's own resolution, so it never looks like a game's own readouts. Colour appears only for warnings: battery at 20% and 10%, and heat.
- **Cost.** A worker thread reads the system files and draws the row. The main loop does one atomic load per frame and a small upload when something changed. No process is started.
- **Options.** On by default for `--border handheld`; `--status off` gives today's pixels. The full border and the bare screen do not change. `EMBER_POCKET_STATUS_ROOT` lets tests fake every reading.

**Done 2026-12-22 (stage 1, branch `feat/handheld-status-bar`):** the layout rule (`status_geometry` in `console/shell/shell_layout.hpp`), the flat bezel and the row (`console/shell/status_bar.hpp`), the sampler and the worker thread (`console/native/pocket_status.hpp`), `--status on|off`, `EMBER_POCKET_STATUS`, `EMBER_POCKET_CLOCK`, `EMBER_POCKET_STATUS_ROOT`, the Market's `busy()` for the LED, the launcher variables, docs (`docs/LINUX_HANDHELD.md`, `tools/ans13_media/README.txt`), and tests: `pocket_shell_test` (layout table and sweep, pixels, partial redraw for every pair of states, goldens in both palettes, the sampler on fake roots, the worker), `test_headless.sh` (sb640, sb720, sb1280 goldens headless and through SDL, `--status` precedence, off is today's pixels), `test_display_gl.sh` (the bar through the shaders and a change while the picture stands still), `test_qemu_oldglibc.sh` (old glibc). Not done: the JS oracle vectors for the status layout, and the `shell_spec.json` block (constants are in the header).

**Stages:**
1. The bar: layout, battery, Wi-Fi on and off, time, name, LED, heat warning, options, tests and docs. (Done, see above; the device look is still to do.)
2. Wi-Fi strength through nl80211, only if the ANS13's drop log shows that asking for it does no harm to the USB dongle.
3. A volume gauge in the stripe, from ALSA mixer events, after the mixer control has been identified on the device.

## Ember Pocket Music: a Smooth Slide Lead and New Cinder Run Melodies (user-requested 2026-12-21)

1. **The request (verbatim).** "I want our music engine to have a smooth slide type of synth. I believe our cinder run lead could benefit from that because it just sounds like an amateur playing up and down the scale constantly at the moment."
2. **Plan:** `docs/planning/plan_MUSIC_SLIDE.md` (branch `feat/music-slide-lead`, a separate worktree).
   - **Status 2026-12-21:** stages S0 to S6 are built on the branch (sequencer, twin, both synths, Music tool, docs; plan 17 has the numbers). Not done: S5's C++ parity checks and reference file, and S7 (vibrato).
   - **Status 2026-12-22:** S8 is composed: Cinder Run's new title, chase and vault leads (plan 17 has the leads, the 12.1 numbers and the render paths). It waits for the user's listening (decisions U1-U5); the before and after renders are in a work folder outside the repository.
3. **Diagnosis** (plan 1, measured 2026-12-21):
   - Every lead note is a fresh pluck. It ends 20 ms before the next step and decays from 70% of its length, so nothing can be legato or slide.
   - Cinder Run's chase lead is 56 of 59 notes as eighths, with a chain of 30 back-to-back short notes and one fifth and no octave in 8 bars. The vault section is 60 of 61 eighths, all back to back. The title is milder but just as scalar.
4. **The engine feature** (plan 0, 2-7):
   - **The slur mark `~`** replaces a `.` hold in the lead row (`4..~7...`). The next note plays legato with portamento: an even glide in log frequency, a continuous oscillator phase and no envelope retrigger, over `glide <ms>` (a new header word, default 60; sections inherit it).
   - **Records.** The departing note carries a HOLD flag and the arriving one a SLIDE flag, in spare bits of the audio record's field 0. The record stays 5 ints.
   - **Fallbacks.** A held voice that is never continued releases by itself at `ms + 60 ms`. A SLIDE with no live voice starts an attacked note.
   - **Both synths** behave identically: the web (`audio.js`) and the native (`pocket_audio.hpp`).
   - **Old music** without `~` or the new words gives byte-identical record streams and takes today's synth paths.
5. **Parity and tests** (plan 9, 11):
   - NAP's tooling gains slide probes and a pitch-track metric (native against Chromium, ±15 cents).
   - Every check has a control that fails when the feature is removed. Every existing cart's record stream is pinned on master before the change.
6. **The Music tool** (plan 10): a Slide tool on the piano roll, a Glide field, the round-trip and print rules, and the docs (the pocket guide and the dynamic-audio guide). The generator is unchanged.
7. **Vibrato** (plan 8, stage S7): `vibrato <cents>`, a delayed 5.5 Hz vibrato on held lead notes (300 ms or longer). It is isolated and kept only if the user likes it in the renders.
8. **Cinder Run** (plan 12, 13):
   - New title, chase and vault leads with breaths, held notes, slides into targets, leaps, call and response and a recurring hook, measured by the plan's 12.1 guard rails.
   - The bass, drums, arpeggio, chords, tempi, keys, modes and sections stay. `vary lead` is removed.
   - Before renders are in a work folder outside the repository. After renders and option renders (glide 40/60/90 ms, vibrato 0/15/25 cents, a pulse chase) are for the user's listening.
9. **Open decisions for the user** (plan 16): the glide time, vibrato yes/no and its depth, `vary lead` removal, the chase lead wave, and approval of the melodies by ear.
10. **Ridge Run's music** (user 2026-12-22: "Btw the driving games music could use some improvement also with slides and filters"; plan 18; branch `feat/ridge-run-music`): new title, drive, crater and basalt tunes around one hook, with slides, moving bass lines and 16- to 32-bar forms (one tune per stage). It waits for the user's listening. The user approved it on 2026-12-22. The filters followed on `feat/music-filters`, on the bass only (see Music Filters above).


## Ember Pocket: Each Game Picks Its Own 16 Colours (user-requested 2026-12-22)

The user, 2026-12-22: "What if we let games register their own colour palette on start-up for the 16 colour palette. That way we're not locked to one set of colour scheme for all games. [...] Because not every game may wanna have a colour palette leaning so far towards fire colours and lacking greens and purples and other shades."

Plan: `docs/planning/plan_CART_PALETTES.md`. Pictures and values: `docs/planning/cart_palettes/`. Stages 1 and 2 and Stage 3 (scoreboard overlay v3, the icon preview) with the smallest Stage 4 (the editors and docs show the game's colours) are built on `feat/cart-palettes` (2026-12-22): see the TODO entry for the list, the proof and what is open (ANS13 run, community carts, the IDE palette panel, Stage 5, and a colour-flicker limit in Calm (decided 2026-12-22)).

**Design:** a cart calls `palette("16 hex colours")` at start-up, and may fade or change colours while it runs (`palette_fade`, `palette_set`) at no drawing cost. Every launch and Reset starts from the console palette. A game that never calls it is unchanged: same pixels, hashes, saves, Market files and glow.

**What has to be fixed on the way** (measured 2026-12-22):
1. The web page reads the palette only at start and reboot. The native host already compares it every frame.
2. A palette change costs a second full draw, and a palette flash gets past Calm.
3. The glow is tied to slot numbers 8 to 14. The cart marks its own light colours instead (`ffb53d*4`), and the console palette written that way gives today's table byte for byte.
4. The shared scoreboard is unreadable in other colours. `palette_ui(slot)` picks readable ones, and only carts that opt in take the new overlay.
5. A new native breaks a cart that has a function of the same name. The console should let the cart's own function win.

**The block game's palette.** The user likes its ember look and asked for "some green, maybe a darker muted green" from the colours it hardly uses. Recommended: CAIRNLIGHT, with a dark and a light muted green and a wood brown in slots 4, 14 and 11 (`cart_palettes/block_game_palette.json`, `block_game_compare.png`). It needs the renderer's fixed shade table (`kShade` in `console_vox.cpp`) to be settable by the cart, before that API is frozen.

**No console-wide palette setting.** Forced on games drawn for other colours, it hides titles and breaks colour matching (`cart_palettes/console_wide_setting.png`). A small option to recolour the launcher alone is left for the user to ask for.

**Order:** PR #75, PR #74, `feat/music-slide-lead`, then palette Stages 1 and 2 in one PR (core and display). The block game's final textures wait for those two stages; its renderer does not. Stages 3 and 4 (scoreboard, IDE palette panel) follow.

10. **Ridge Run's music** (user 2026-12-22: "Btw the driving games music could use some improvement also with slides and filters"; plan 18; branch `feat/ridge-run-music`, a separate worktree): new title, drive, crater and basalt tunes around one hook, with slides, moving bass lines and 16- to 32-bar forms (one tune per stage). It waits for the user's listening. The filters are the next step, after the filter lab's integration choice; plan 18.6 says where they would help.


## Music Generator Plugin: Ember Pocket's Music System as a VST3 Instrument (user-requested 2026-12-22)

The user, 2026-12-22: "I also want to bundle our music generation system into a VST plugin. Do you think we should make that a tab on our Ember filter plugin, or should we make that its own plugin?" Recommended: its own plugin, as a sibling of the filter plugin. The user: "Okay, perfect. I like that. Queue that up".

**Why its own plugin.** The filter plugin is an effect on an existing track. The generator makes sound, so it is an instrument on a track of its own, and music programs list the two separately.

**What it is.**
1. An instrument with the console's sequencer, variation engine and synth, slides included, following the music program's tempo, play position, start and stop.
2. Generation from a mood, a key and a seed: reroll one part or all of them, and lock the parts to keep.
3. The Ember filters built in, one for each part (lead, bass, arp, drums), run as Ember scripts like everywhere else (user, 2026-12-22: "use the filters directly in ember form").
4. The notes out as MIDI, so the tunes can play other instruments and be edited: live event output where the program takes it, and a MIDI file to drag or save where it does not. The console's own Music tool keeps its "no MIDI export" rule (plan_MUSIC_KIT); this is the plugin only.
5. The tune text on a code screen, editable with sound running.
6. The filter plugin's look, window, controls, preset browser, code screen, test host and packaging, shared and not copied.

**What exists and what is new.** Native already: the sequencer and `vary` (`console/core/console_music.inc`) and the synth (`console/native/pocket_audio.hpp`). JavaScript only: the generator that writes a tune from a mood and a seed (`web/console/music_kit.js`). It is to be rewritten in Ember and pinned to the JavaScript's golden checksums, so the same seed gives the same tune in both. New: tempo and position sync, MIDI out, several outputs (one a part) if the hosts handle them well.

**Hosts and systems.** Windows x64 and macOS, VST3, for Cakewalk, Cubase and FL Studio, shipped in the same download as the filter plugin.

**Order.** Planned 2026-12-22: `docs/planning/plan_MUSIC_PLUGIN.md` (branch `feat/music-plugin`, from `feat/filter-plugin`), name **Hearthbox**. Probes: the console's sequencer runs unmodified per instance and jumps to any step in the state of a play-through (30,600 jumps, no difference); the whole generator in Ember equals the JavaScript on 20,000 tunes, goldens included; synth 0.5% of a core, each filter 3 to 11% in Eco. Stages: M0 bundle and CI, M1 clock and Console sound, M2 generator, recipe and a plain MAKE page, M3 MIDI file, live notes and incoming notes, M4 mixer, filters, Studio sound and separate outputs, M5 the pages on the shared shell (merged from `feat/filter-plugin`), M6 one download with both plugins. M0 to M4 do not wait for the shell's window. **Build status (2026-12-22, branch `feat/music-plugin`)**: done with a plain test screen: the generator in Ember (golden checksums, 60,000 random cases equal the JavaScript), the sequencer per instance with jumps, the clock (tempo changes, loops, jumps, stop and start, offline), Console sound bit for bit as the console's own renderer, Studio sound with a filter per part, 125 parameters and the saved project, MIDI out live and the `.mid` file, a safety stage on every output, and `music_host` (the test host as a music program). Open: the console-style menu on the shared shell (merge `feat/filter-plugin`), dragging the `.mid` out of the window, undo, the key modes Trigger and Play lead, Arp Grid Even, the Part-filter "My script" slot, a hand test in Cakewalk, Cubase and FL Studio, and the filter cost (each filter is the Cinderbox script, about 5 to 10 microseconds a sample on the busy test machine). **Pages and package (2026-12-22, branch `feat/music-plugin`)**: the window is built on Cinderbox's look (merged `feat/filter-plugin`, its `fp::ui` toolkit): MAKE (mood, key, mode, seed, lock/reroll, undo, three clicks to a tune), PARTS (mix, sound, filter knobs), PATTERN (click-edit grid with the Music tool's cell rules), TUNE (text editor with errors at the line, last good tune keeps playing), SETUP, and a preset browser with 18 tunes (6 Console note for note, 12 Studio, at most two filters each) and the player's own as text files; tests `hb_ui` (228 checks, pictures with `--pics`) and a real-window view test in `music_host` (real clicks, X11); one download per system with both plugins (`examples/package/assemble.sh`). Deviation from the plan: the pages are C++ on the Cinderbox toolkit, not an Ember menu script (Cinderbox's are C++ too). Still open: dragging the `.mid` out of the window, PATTERN for sections b to e, the hand test in the three programs. **Review fixes (2026-12-22, branch `feat/music-plugin`)**: the chords now go out as MIDI (live and in the saved file) whatever their level, only mute and solo count (`music_host` checks it, with a muted control); saved files go to the system's Documents folder (`SHGetFolderPathW`, wide paths, HOME never read on Windows) and SETUP has OPEN FOLDER; SAVE MIDI writes the host's last tempo and 4 passes when Vary is on; MIDI Out switched off ends the sounding notes; no allocation sorting events; Hearthbox added to the Windows and macOS validator and pluginval steps; README says Smart Disable, Keys feedback, mute-in-MIDI. Still open from the review: live MIDI is not delayed by the reported latency (387 samples), clipped labels on PARTS/TUNE/SETUP, `changed()` records the hidden counter in automation-write mode, the factory URL carries the repository owner's handle (same in Cinderbox), Cinderbox has the same Documents-folder assumption (`filter_plugin.cpp` line 318; fix on `feat/filter-plugin`).

## ANS13 Menu Art, Video and Music as a Repository Tool (user-requested 2026-12-21)

The user asked for "a splash screen for the ember cart like the other games have", then a game-list picture, "some of its tunes" and "the video previews". All of it is on the user's device, made by hand-run scripts outside the repository:
- a 720x720 loading splash and a game-list picture, drawn from real console frames;
- a 29-second preview video of six games with their own sound;
- six title themes, 60 seconds each, for the menu music;
- the `gamelist.xml` tags, written only while the menu is stopped, and a call to EmuELEC's `show_splash.sh` from the launch script, because EmuELEC does not show it for Ports games.

**To do.** Bring the renderer, the capture tool and the video and music steps into `tools/ans13_media/` as one command, regenerate them after the new Cinder Run and Ridge Run music, and ship the results in the ANS13 and PortMaster packages so a fresh install has them.

## CAIRNLIGHT Review Fixes: Two Charges, D-pad Clarity, the Open vox_* API Changes (2026-12-22)

Fixes to branch `feat/block-game` after the review of the first slice.

1. **`vox_spr` charge.** A full-screen call cost `(pixels >> 4)` units but about 0.2 to 0.27 ms on wasm (two divides, a depth test and a callback a pixel), so a tick of them took 167 to 178 ms against 22 ms for an interpreter-only tick. The pixel term is now `pixels >> 1` (the column term stays). `console/tests/vox_wall_test.cjs` (in `tools/check_console_web.sh`) runs full-screen sprites and liquid flips for ticks of about 800,000 units and fails when a tick costs more than 45 ms per 1,000,000 units on wasm; with the old charges it measured 79 and 48 to 50 ms and failed all three checks, with the new ones about 13 and 11 to 14.
2. **`vox_block` charge.** Flipping the liquid flag rescans every column and was charged `scanned >> 6` (61 to 99 ms per 1,000,000 units on wasm); it is now `scanned >> 4`. The guide's cost paragraph is updated.
3. **D-pad layout.** The title now lists both layouts in full (SELECT+A jump, SELECT+up and down tilt, SELECT+left and right choose a block, L1 R1 choose a block) and no line is cut off. The hints for steps 1, 2, 3 and 5 name the chords (SELECT+down aims down, SELECT+A jumps). In water, A swims up on the D-pad layout while the walk keys keep walking, mining is off while the eyes are under water, and "HOLD A TO SWIM UP" shows. An empty selected slot with other blocks in the satchel shows how to choose another slot.
4. **Open vox_* API changes, so the API is marked provisional** (guide section "Blocks"): (a) a cart-settable 5 x 16 shade table (plan_BLOCK_GAME addendum 1 of 2026-12-22: a native that sets it, bad input rejected, reset on launch and reload, in the frame-hash tests, a control that fails when the table is ignored); (b) `vox_sky` night widened from 0..3 to 0..15 with room in the block flags for lamp brightness (addendum 2). Neither is built; both are decided before the API is final and before a Market cart may depend on `vox_*`. The runtime version also stays 1.2.0 (`min_runtime_version` cannot yet keep a `vox_*` cart off an older runtime).
5. **Tests.** `cairnlight_test.cjs` now drives the D-pad layout (walk, turn, tilt, mine, place, SELECT+A jump, SELECT+left and right slot, swimming up in the lake), the right stick's look and L1 and R1 with real masks and axes only (no driver yaw, pitch or slot, no teleport during the checks), and the fit of the title and goal lines on the 160 pixel screen; each has a control that breaks the cart and must fail.

## CAIRNLIGHT Wide Island, Cairns, Year (2026-12-22, `spec/block-game-full`)

Built in breadth, first quality (stages C to G of `docs/planning/plan_BLOCK_GAME_FULL.md`). The cart files `wide.ember`, `cairns.ember`, `year.ember` and `looks3.ember` are new; `console/tests/cairnlight_wide_test.cjs` is the test.

1. **Worlds.** 0 small isle (128 x 48 x 128, the old island, blob slot 0, the old tests), 1 wide island (256 x 64 x 256, slot 1, the default), 2 builder (the small isle's land, slot 2). Left and right on the title choose; the choice is kept in the settings slot 8. The save header got an extension block at word 1899 (magic `WDE1`, world, cairns, long night, lakes, drain, crops); old version 1 and 2 saves still load.
2. **The wide island.** The old island sits unchanged in the north west; the Fen (east, a pool with a rim and a shallow ramp to the islet), the Teeth (south, the Tooth with a neck and a bowl at y 50), the Rime (south east, a lake with an islet) and the Peak (centre, a plaza at y 45) are joined by bridges and sand roads with a waystone every 12 blocks. Worm tunnels, landmarks, trees and scatter; the island is laid in 536 ticks (worst 530k units a tick).
3. **Cairns.** Meadow: an emberstone. Fen: dry hands (causeway, swim then wait 30 s, or break the sluice grate at 179,16,64 and walk the drained bed). Teeth: all four sides of the bowl shut, or the calm hour (clock 40000 on). Rime: warm hands (warmth 300), reached over a causeway or the Frost ice (ice cracks after 45 ticks standing). Great: the other four, one emberstone. A waiting stone in a bowl is re-checked every 20 ticks.
4. **The Long Night and the ending.** Lighting the Great Cairn jumps the clock to dusk and starts the flame at 60; each cold creature within 10 blocks of the cairn costs a point a second; flame 0 fails the night (the cairn goes out, a new morning). Dawn is the win: day for good, the ending screen, play goes on. An idle player loses at about tick 7260; a player with 28 lamps in two rings wins with the flame untouched (12,240 ticks).
5. **The year (world 1).** 12 days: Thaw 1 to 4 (crops twice as fast), Ash 5 to 8 (dim days), Frost 9 to 12 (longer nights, the Fen and Rime lakes freeze, then thaw). Sleet and ashfall. Crops: ashroot near fire, cellarcap in the dark, rimekale on cold open ground; seeds come back from picking.
6. **Ledger.** Three pages (goal, cairns with their clues once seen, the year); left and right turn the page.
7. **Music.** Six new tunes (Fen, Teeth, Rime, Peak, Long Night, the ending) picked by region and state in `music_want`.
8. **Builder.** Every block in the 24 slots and never used up, L1/R1 change the block in a slot, double-tap A flies (A up, B down), no cold, no creatures, no death.
9. **Numbers.** Frame cost on the wide island: long night p50 146k, p99 164k, max 254k units; random input p99 359k, max 383k; sowing 512 ticks worst 452k; freeze and thaw at most 275k a tick.
10. **What the test driver sets** (the scripted run in `cairnlight_wide_test.cjs`): the first cairn's bit (hand-lighting is proved in `cairnlight_test`), the causeway blocks, the ladders and the windbreak blocks, the emberstones in the bowls (the cart lights them when the rule holds), the lamp rings, the warmth for the Rime, and the clock (20000 for the Teeth step; time is also skipped to dry off, to the Frost and to the calm hour). The bot walks every road with real stick input.

## Filter plugin Cinderbox: the window, 26 sounds and the player's own scripts (2026-12-22)

Branch `feat/filter-plugin`; details in `docs/planning/plan_FILTER_PLUGIN.md` ("Build status 2"). The user, 2026-12-22: "I want you to bundle all of our cool filters we made into a standalone VST plugin with a cool Ember game console style menu", for Cakewalk, Cubase and FL Studio on Windows and Mac, and that programmers who make music will like the code side.
Done: the Ember Pocket window (flame boot, carts, sound page with the measured response curve, code page, preset browser with 26 factory sounds and the player's own), own scripts with hot reload while the sound plays (a trial run, a budget, a lock-free swap, the project keeps the text), the picture tour, and tests with controls (`plugin_host`, `fp_ui`, `fp_curve`, `fp_presets`).
Open: hand tests in the three programs and on a real Mac, the macOS hardened-runtime result for own scripts, the speed gate, the right-click menu, a scope page, Intel macOS, the installer and signing, the second plugin.

## Filter plugin Cinderbox: review fixes, round 1 (2026-12-22)

Branch `feat/filter-plugin`. A review of the first packages found seven faults; all are fixed and each has a test that fails on the old code (`plugin_host --scripts-only`).
1. A script that gave an audio native a made-up first argument (`audio_load_sample(i + 1, ch, ctx)`) took the host down. The natives now refuse any context but the one passed for that call, and the raw `load_*`/`store_*` natives touch only the state scratch buffer, bounds checked (`ScopedContextGuard` in `extensions/audio/ext_audio.*`, set by both runners; hosts without a guard keep the old behaviour).
2. An input bus with fewer channels than the output, no buffers, a null channel pointer or no input bus took the host down. A missing input is now silence (`Plugin::process`).
3. A saved project's script path was trusted. Now only a regular file ending in `.ember` is read, at most 256 KB + 1 byte; UNC, device, stream and reserved names are refused; nothing is written to a path that came from a saved project (EDIT A COPY then writes to the player's own folder); OPEN IN MY EDITOR opens only such a file, with Notepad on Windows, `open -t` on macOS.
4. After switching a slot away from MY SCRIPT and back, or changing Quality, an old version or the dry sound played. The slot now returns to the bank that holds the version the page shows, an old runner is never played, and a change of Quality is handed to the running script in place.
5. A compile error whose text held "alloc", "mmap" or "executable" read as a host refusal. The refusal is now told by the executable-memory call itself.
6. The macOS package needed macOS 15. `CMAKE_OSX_DEPLOYMENT_TARGET` is 11.0 (root `CMakeLists.txt`, and set in CI), and CI fails when the built file's `minos` is not 11.0.
7. A script that was cheap in the trial and dear later was never stopped. The audio thread now stops a script that costs more than the trial's limit for 4 calls in a row, and the limit scales with the sample rate.

**Still open from the same review** (not blocking): the macOS build script `tools/build_filter_plugin_mac.sh` named in the plan, the window's size on high-resolution Windows screens (ask for the DPI), keys on Windows and macOS (the backends handle no key messages), a Documents folder moved to OneDrive, the one long block before a budget stop, loud output with the limiter off (up to +12 dB against a trial limit of 1000), the NaN stop message, the file watcher reading the whole file every 100 ms (check the modification time first), the curve measured on the window thread, 58 unused entries in the parameter list, the curve clipping flat at the graph's floor, value tags covering `@param` defaults on the code page, a wrong comment in `filter_state.hpp`, and tests for the rest.

## Filter plugin Cinderbox: review fixes, round 2 (2026-12-22)

Branch `feat/filter-plugin`. The second review found two faults and the user asked for one more; all are fixed with tests that fail on the old code.
1. **The cost limit refused the plugin's own filters as scripts above 48 kHz.** Round 1 scaled a units limit down with the sample rate, but the units a filter costs do not fall as the rate rises. Now there is a fixed units ceiling (`kMaxUnitsPerSample`, 150000, the same at every rate) and the TIME the script takes against the real length of the sound (thread CPU time on Linux and macOS, the performance counter on Windows; `examples/filter_plugin/cpu_clock.hpp`). The trial refuses a script whose best block takes over 90 percent of the block's length, judged at the script's cheapest quality; the audio thread keeps a leaky bucket of the time the script ran beyond the length of its sound (every call counts, so blocks of 7 samples too) and stops it when the bucket holds more than 20 ms or 4 blocks. A stopped script stays stopped when the slot is switched back. Tests (`plugin_host`, `testScriptRates`): the four bundled filters as MY SCRIPT at 44.1, 48, 96 and 192 kHz in Good and Eco; a script that is too heavy by units and one that is too heavy only on the clock are refused at each rate; a script that is cheap in the trial and dear later is stopped in blocks of 512, 16 and 7. A bundled filter that this machine cannot run even as the built-in copy is skipped, not failed (the control).
2. **The engine's memory failsafe killed the music program.** `src/safety.cpp` aborted the process when it had grown by 2 GiB, which a sample library does. New opt-in in `src/safety.*`: `disable_memory_failsafe()` (permanent, no RSS read) and `set_memory_failsafe_handler()`; the default for the command-line tools and the console is unchanged. The plugin turns it off at module load, in the factory and in its constructor, and so does the older VST3 wrapper. The other `abort()` calls in the linked code are not reachable by an ordinary reason (the loader's allowlist diff check is behind `EMBER_ALLOWLIST_DIFFCHECK`, the AOT trap with no checkpoint cannot happen); the script worker thread now catches every exception, so a failed allocation cannot end the host by `std::terminate`. Tests: `safety_failsafe_test` (the default aborts, the opt-outs do not) and `plugin_host --memory-only` (the host grows by 2.3 GiB with a script live, then saves the script three times; it dies with SIGABRT without the fix, exit 134, which was checked).
3. **The player's folder** was built from `HOME`, then `USERPROFILE`. On Windows it is now the Documents folder the system names (`SHGetFolderPathW`, OneDrive included), every file path is UTF-8 with wide calls, and the CODE page has an OPEN FOLDER button. Notepad and Explorer are started by their full path from the Windows folder. `feat/music-plugin` has its own `hb_fs.cpp` for the same; the two could share `examples/filter_plugin/fp_fs.*`.

## Ember Pocket: a Cheaper Screen Look on the Handheld (user-requested 2026-12-22)

The soft look took 11 of the 16.7 ms a frame has on the ANS13, more than any game, and the shader worlds (`feat/gpu-shaders`) need that time for view distance and light. The picture must stay the same.

**Done 2026-12-22 (branch `feat/cheaper-look`, design and numbers in `docs/planning/plan_DISPLAY.md` section 17):**

- **7.0 ms instead of 11.0** for a frame waited for (median, ANS13), 4.3 to 4.8 instead of 8.1 to 8.4 back to back. The aim of under 4 ms is not reached: what is left is mostly the driver's processor time, about 0.35 ms for every pass.
- **The same picture**: at most 4 of 255 apart and 0.11 on average over 102 scenes, four looks and four window sizes; Off is identical, Crisp within 1. Web and native run the same shaders.
- **How:** colours and halo are worked out once a cell in small passes, the window is drawn once, in 16-bit arithmetic, and the frame only where the picture is not.
- **A shader's picture comes in without an upload** (`DisplayGl::draw_gpu`, `st.tex`), tested to give the same bytes as an uploaded one.
- **`tools/look_proof`** compares and times the looks, on the PC and on the handheld.

**Costs a little:** the game's own thread spends 4.8 ms a frame in the display instead of 4.2 (on the screen, ANS13), because there is one pass more.

**Later (TODO.md):**

1. The halo on the processor for pictures the processor made: 2.5 to 3 ms less processor time a frame, 0.2 to 0.9 ms less in all.
2. The cells and the emission in one target, and index and light plane in one upload: the same bytes with one pass and one upload less. By the pass times about 0.35 ms, and about 0.4 more with a light plane; not measured as a frame.

## Ridge Run Balance: a Wind-up Gyro, MAGWHEELS, Tripling Prices and Hard Stages That Pay for Distance (user-requested 2026-12-22)

The user: with the engine and gyro upgraded a lot, "it becomes VERY easy to do a backflip any time you go down the slightest incline"; add "more wind up time to the gyro effect" and "an extra expensive upgrade for magnet wheels or MAGWHEELS that gives us more pull towards the terrain"; upgrades "should get exponentially more expensive as we max out too fast"; and the double and triple bonus stages "should not give us too many coins up front" so that you "need to actually use some skill to start getting coins instead of dying at the first hill and restarting to get rich".

Plan: `docs/planning/plan_RIDGE_BALANCE.md` (numbers tried in the simulator `console/tests/ridge_run_bots/`). Built on `feat/ridge-run-balance`:
- **Gyro:** the turning force is nothing for the first 5/8 of the wind-up (`GYRO_DEAD`), then ramps to a peak of 20 (`GYRO_BASE` 0, `GYRO_WIND_TBL` 170 to 340); a 12 px bar over the car shows the wind-up (blue while it fills, gold when full); pressing against a spin works at once; nose-up spin into a jump is capped. A flip needs 0.83 to 1.18 s of air on Alpine (was 0.42 to 0.55), 1.1 to 1.7 s on the Crater (gyro 70%, wind-up 60% there). Real-course rule (review of 0ff223af): gas held for the first 0.4 s of every jump clears the first hill at all level 8 and at engine 6 / gyro 8 on Alpine and Basalt (it was on the roof at 40 m); the balance test has a driver for it (driver 4) and a no-dead-zone negative control.
- **MAGWHEELS:** a seventh TUNE row, four levels at 10,000 / 20,000 / 40,000 / 80,000, pull of 50 / 75 / 100 / 125% of gravity within 16 px of the ground, +3% climbing grip a level, 5 extra fuel a frame and a slower wind-up. SELECT on the row switches them on or off. Rings on the wheels show them.
- **Prices:** each level costs three times the last (25 to 18,000; nitro a little more): 165,590 for all six instead of 21,215.
- **Hard stages:** the multiplier is 1.0 to 150 m, then grows 0.1 every 35 m (Crater, 2.0 at 500 m) or every 7 m (Basalt, 3.0 at about 290 m); the HUD pill shows it (`1.4X`). One coin at a time up to 250 m, nothing at the milestones up to 200 m, no air or flip coins before 150 m; milestones are 5 / 8 / 12 / 16 everywhere. A flip is worth 800 points. The milestone popup prints the coins `pay_coins` paid (it printed the unmultiplied value).
- **Saves:** slot 23 is the MAGWHEELS level, 24 the switch. Old saves keep levels, coins and stages.
- **Test:** `console/tests/ridge_run_balance_test.cjs` (in `tools/check_console_web.sh`), with negative controls.

**To do.** The user's play on the handheld decides the numbers; the knobs are `GYRO_WIND_TBL`, `GYRO_DEAD`, `STAGE_MULT_STEP` and the last two prices. Not done: a sound for the wind-up, a MAGWHEELS switch in the pause menu.

## Faster Web Runtime: Compiled Carts, GPU Drawing, a Worker, Loading and SIMD (user-requested 2026-12-22)

The user, 2026-12-22: "What can we do to optimize our web runtime?", then, to the five steps below: "Hell yes. Add all of those to our todo".

**Measured** (2026-12-22, `tools/perf/web_perf.cjs` under node 22 on the development PC at load average 24, so the absolute times are high; the native column is `console_run --backend jit --timing` on the same PC, mean):

| Cart | Web tick, p50 | Web tick, p99 | Native JIT tick, mean | Load |
|---|---|---|---|---|
| Ridge Run | 7.14 ms | 14.51 ms | 0.16 ms | 483 ms |
| Mosskeep | 2.78 ms | 6.87 ms | 0.34 ms | 376 ms |
| Cinder Run | 2.58 ms | 4.46 ms | 0.11 ms | 118 ms |
| Steamworks | 2.45 ms | 10.60 ms | 0.09 ms | 183 ms |

The web runs carts on the ThinIR interpreter. The module is 4.4 MB (1.35 MB gzipped) and starts in 60 ms. A phone is slower than this PC and has not been measured.

1. **W-RUN-1, compiled carts.** Carts on the Ember-to-WebAssembly backend (`docs/planning/plan_WASM_BACKEND.md` section 6, on `feat/wasm-backend` until it merges). A cart starts on the interpreter, compiles in the background, and switches at a tick boundary. Needs the operations carts use beyond the filters' set: the remaining integer operations, `CopyBytes`, `MakeSlice`, `StringDecrypt`, and slices as arguments. Units, traps, frame hashes and saves must equal the interpreter's on every cart (`cart_cmp.sh` gains a wasm backend). Community carts stay on the interpreter until the differential fuzzer has run clean; the wasm2js page keeps the interpreter. Done when: every bundled cart matches, and the table above is re-measured. Starts when `feat/wasm-backend` merges. **Built 2026-12-22 and 2026-12-23 on `feat/carts-wasm` (plan 12.15 to 12.17): bundled, official Market and a visitor's own carts (made by New or Copy) switch to WebAssembly after 30 ticks, with GPU-shader carts, palettes and sticks matching the interpreter tick by tick; p50 3 to 45 times faster; recursive carts and all community, shared, imported and remixed carts stay on the interpreter until the fuzzer (J1f) has run clean.**
2. **W-RUN-2, drawing on the GPU.** The `@shader` system (WebGL2, `feat/gpu-shaders`) and the cheaper screen look (`feat/cheaper-look`), both shared with the handheld and already in progress. Done when: both are merged and measured in a desktop browser and on a phone.
3. **W-RUN-3, the console off the main thread.** Run the module in a Web Worker and draw through an `OffscreenCanvas`, so that the IDE and the page cannot make a game hitch. Input, saves, audio records and the IDE's debugger views cross by message. Where `OffscreenCanvas` or WebGL in a worker is missing, today's path stays. Settle first: input latency, and what the audio scheduler needs. Done when: a busy page no longer drops game frames, with no added input lag that a player notices.
4. **W-RUN-4, faster loading.** Keep compiled carts between visits (keyed by source hash and module version), load the IDE, docs and Music tool only when they are opened, and shrink the module (what the player never uses, compression, streaming compilation, which the single-file build prevents today). Done when: a returning player's cart load and the first visit's download are both measured and clearly smaller.
5. **W-RUN-5, SIMD drawing.** `cls`, `rect`, `spr`, `text` and the light plane with WebAssembly SIMD, with a scalar build for browsers without it. The frames and unit counts stay identical. Measure first: with W-RUN-1 and W-RUN-2 done, this may matter only to carts that draw a lot.

**Order:** 1 first, because it speeds up every cart. 2 runs alongside. Then 3, 4 and 5, each after a fresh measurement.

**Measured again and finished 2027-01-02** (`docs/planning/plan_WEB_RUNTIME.md`): with step 1 a tick takes 0.05 ms, so loading (4) came first and was built; the worker (3) was tried, measured and not built; SIMD (5) is not needed.

## Console Tick Budget Measured on the ANS13 (user-requested 2026-12-22)

The user, 2026-12-22: "We should increase our work per tick rule based on the actual performance metric of the AS13" (the ANS13: Cortex-A35, native JIT).

**Measured on the device** (`units_ans13.log`, `cairn_perf.log`; ns per unit on the JIT): a per-pixel raycaster written in Ember 5.4, a column renderer 4.2, Ridge Run 3.7, Mosskeep 4.0, Last Ember 3.1. Games that mostly draw through natives cost more per unit: Iron Crater 6.9, Cinder Run and Blaze Maze 9.4, Steamworks 10.0 and Romi's Castle 77, because its time goes into drawing natives whose charge (pixels >> 4) is far below their real cost. A frame is 16.7 ms. In 172 s of real play showing the picture took 2.6 ms and drawing it 0.4 ms on average. Keeping 2.7 ms free for sound, the system and slow moments leaves 11 ms for the game, and 11 ms / 5.4 ns = 2,000,000 units.

**Done.**
1. `kDefaultTickBudget` is 2,000,000 on every backend and platform (it was 1,000,000), with the formula beside it. The setup budget (10,000,000) and the call depth (256) are unchanged. The guide, `plan_RETRO_CONSOLE.md`, the plans that quote the limit, the trap hint in `web/console/editor.js`, the dev mock and every test that restores the default or pins a trap at the limit use the new number. A cart's own stricter checks (for example "under 28,000 units") are design choices and stay.
2. The limit is a safety net, not a target. The web still runs carts on an interpreter at about 22 ns a unit, so 2,000,000 units there is about 44 ms, well over a frame. The IDE's meter and `console_run`'s `COST` line show the p99 tick in milliseconds on the handheld (5.4 ns) and in the browser (22 ns) and warn when either is over a frame. The two rates are `kHandheldNsPerUnit` and `kBrowserNsPerUnit` beside the budget, mirrored in `editor.js`, and a test keeps them in step.
3. `tools/perf/calibrate_units.sh` re-measures the rate on any machine (bash and BusyBox tools, so on the handheld too) and suggests a budget with the formula. Run it again when the JIT gets faster (float registers, better code): the limit can then rise further. See `docs/LINUX_HANDHELD.md`, "Re-measuring the tick budget".

**To do.**
- Run `tools/perf/calibrate_units.sh` on the ANS13 itself and compare its raycast cart's rate with the 5.4 ns of the original raycaster; adjust `kHandheldNsPerUnit` if the reference cart is the better stand-in.
- Correct the charges of the drawing natives that are far below their real cost (measured on a PC, TODO.md lists them). That would change the unit counts and the golden values of every cart, so it is a separate change that regenerates them all.

## Ember Pocket: Real GPU Shaders Written in Ember (user-requested 2026-12-22)

1. **The request (verbatim).** "What kind of simplified user friendly shader type api can we expose to our retro game engine to make this voxel renderer possible in native ember?" and "To be clear I want ACTUAL gpu shaders, not
   multi core cpu calculation of visuals. How can we expose some shader capability without the mess of raw native graphics apis".
2. **Plan:** `docs/planning/plan_GPU_SHADERS.md` (branch `feat/gpu-shaders`, a separate worktree).
3. **The API.** A function marked `@shader` takes a pixel and returns a palette colour, or `lit(colour, brightness)`. `shade(fn)` or `shade(x, y, w, h, fn)` draws it in the usual order. Globals go along by themselves, `@grid` names the
   sides of an array, `pget` and `sget` read the picture and the sprites, and `view`, `ray` and `walk` make a voxel world in a dozen lines.
4. **The proof** (`tools/gpu_proof/`, 2026-12-22). The block spike's world as a hand-written GLSL ES 3.00 fragment shader:
   - the same colours in every pixel of twelve pictures on the ANS13's Mali, an AMD GPU, Mesa and Chromium;
   - on the ANS13 4.2 ms at 160x144 and distance 24 (p95 5.7), and 60 frames a second on the screen with the soft look, also at distance 48;
   - today's soft look with present takes 11.4 ms there, more than the shader; changing one cell of a world in use costs 5.5 ms; a shader compiles in 250 to 390 ms and loads from a saved program in 0.7 ms.
5. **Stages** (plan 7):
   - **0** the proof, in two rounds on the ANS13: the voxel world, then a better light and a world kept in three copies.
   - **1** OpenGL ES 3.0 and WebGL2 contexts first, and the merge step. The cheaper soft look it relies on is made on `feat/cheaper-look`.
   - **2** the language: four gaps found with the examples (plan 3.2), `vec2` and `vec3`, `@shader` with its checks and messages, the GLSL writer, the same function on the CPU.
   - **3** the hosts: `shade` on native and web, work limit, Calm mode on the GPU, program cache, loading bar, context loss.
   - **4** worlds: `@grid`, three copies of each array, `view`, `ray`, `walk`, `soft`, and distances (`deep`, `away`) so that sprites hide behind a shader's walls.
   - **5** Cairnlight on the GPU, the first customer (user, 2026-12-22, after playing it: "looking pretty decent. I think it needs a bit more view distance though and better lighting"): 160x144 at distance 32 or more, sun with
     shadows, soft lamps, water that catches the light, a sky by the hour. The game keeps its world in the console's core and changes only `vox_draw`.
   - **6** for strangers' carts: frame-time controller, quarantine, hostile tests. The Market takes `@shader` carts since 2027-01-02.
   - **7** the guide page, editor help and example carts.
6. **Rules.** The game never sees what a shader drew, so saves, scores and hashes are equal with a GPU and without one. A cart never supplies GLSL. Every loop has a fixed limit, and the compiler refuses a shader whose worst case is too long.
7. **Left out at first:** pictures finer than 160x144, vertex and compute shaders, shaders that write a picture for the next shader.

## Ember Pocket: GPU Shaders, First Build (2026-12-22)

1. **What was built** (branch `feat/gpu-shaders`, plan `docs/planning/plan_GPU_SHADERS.md`). A function marked `@shader` that takes `(x: f32, y: f32)` and returns an `i64` palette colour, `shade(name)` and `shade(x, y, w, h, name)`, and `lit(colour, brightness)`. The globals a shader reads are sent along by themselves. The compiler writes GLSL ES 3.00 from the function and checks the plan's rules with its messages; the same function also runs on the console's CPU (every pixel through the cart's own backend, with its own budget), so a machine without a GPU still draws the picture.
2. **The subset.** Types `f32`, `i64` and `bool`; arithmetic, comparison and logic, `if`, ternary, `let`, casts, helper functions without recursion, `for` loops with a constant start, bound and step; `min`, `max`, `clamp`, `abs`, `mix`, `fract`, `sin`, `cos`, `tan`, `atan2`, `exp`, `log`, `pow`, `dither`, `frame`, `pal`, `camera`, `lit`, `pget`. The console's maths are polynomial and use only + - * /, so the CPU picture is the same on every machine. A negative return leaves the pixel as it was. Integers are 32 bits on the GPU: the compiler refuses what does not fit.
3. **The frame.** Pixels a shader draws hold `16 + n` in the core's framebuffer; the core keeps the list of `shade` calls (rectangle, camera, globals at the call, a snapshot of the picture when the shader reads it). A host that draws shaders itself tells the core (`ec_shade_host(1)`), draws every call into its own target on the GPU, merges them with the cart's picture and gives the display two textures; the display's own shaders are unchanged.
4. **Hosts.** Native: `ShaderGl` on an OpenGL ES 3.0 context (the request is 3.0 first, 2.0 as before; `EMBER_GL_ES2=1` keeps the CPU path). Web: WebGL2 first (`web/console/shader.js`, `display.js`, `render.js`), WebGL1 and the 2D path as before. Any failure (ES 2.0, a shader that does not compile) hands the frame back to the core's CPU picture.
5. **Tests.** `shader_core` (every rule broken once with its message and line, the CPU pictures on both backends, the game seeing nothing, globals at the call), `shader_gl` (GPU against CPU on Mesa), `pocket_shader_e2e` (the real binary, window against window), `web_shader` (headless Chromium, WebGL2 against the core), and every existing cart's frames, units and diagnostics equal to the build before.
6. **Not built yet** (plan stages 2 to 7): `vec2` and `vec3`, `sget`, `noise`, `@grid` and arrays on the GPU, `view`, `ray`, `walk`, `soft`, `deep`, `away`, `vox`, the work limit per frame and bands, the loading bar and a saved-program cache, context-loss handling beyond the fallback, Calm mode without a read-back, Cairnlight on the GPU, the Market quarantine, the guide page and editor help.

## Ember Pocket: GPU Shaders, the Voxel World and Shader Language (2026-12-22, second build)

1. **Built** (branch `feat/gpu-shaders`): `vec2` and `vec3` with `+ - * /`, `.x .y .z`, `dot cross length normalize dist`; structs (as results, as locals, and global structs read as uniforms); `@grid(w, h, d)` with `grid[x, y, z]` (outside reads 0 on the GPU and the CPU alike); functions that take a grid (`walk(world, ...)`, copied for the grid). All of it is a source-level pre-pass (`console/core/shader_prep.cpp`) plus GLSL structs in the writer: `thin_lower`, the JITs and sema are untouched except for the comma index and `@grid` in the parser. `u8` arrays are R8UI textures, three copies used in turn (native and web), only the changed rows sent.
2. **The voxel cart** `console/examples/voxel` (bundle `console/examples/voxel.ember`; not in the launcher or the embedded list, so the goldens do not move): Cairnlight's island (its textures and blocks come from `tools/voxel_art.py` run on Cairnlight's `looks.ember`, its generator is ported), `walk.ember` (the ray walk, a library to read), `look.ember` (the shader: textures, sun with shadows from a height map, sky light, four lamps, water, fog with dither, sky with sun and stars), both sticks, dig and place, a HUD over it, 160x144 or 160x72 (START). Short teaching carts: `console/examples/shaders` (plasma, water, cave, warp, voxel). Guide page `docs/guide/40-console/20-gpu-shaders.md`; editor hints and colours for `@shader`, `@grid`, `shade`, `lit`.
3. **Findings.** (a) Every index of a big global array costs the array's size divided by 8 units of the tick budget (the world: 98,000 a cell), so game code takes a slice once (`let wd: u8[] = world[..];`, about 13 units a cell); the island is built over 290 ticks and no tick passes 880,000 units. (b) A shader that walks the world cannot run in the CPU fallback (the same cost per cell): the core stops it at the first pixel; the voxel cart needs the GPU, and the console tests compare GPU and CPU on the small example instead. (c) The per-pixel step limit went from 5,000 to 8,000 (the block shader is about 5,300).
4. **Frontend speed (item 1, main session).** The slow frames of plasma and water on the handheld (39 and 35 fps in the first second) are not reproduced here (Mesa's software renderer is the only GPU the agents have, and its draw_ms says nothing about the Mali). One cause was removed on a guess: the synchronous read-back of the merged picture, which only Calm needs (`EMBER_SHADER_READBACK=1` brings it back). The halo passes still run on every shader frame, because whether a cell glows is not known without reading the picture, and the look must not change (`EMBER_SHADER_NOHALO=1` leaves them out, to measure their cost). `run_gpu.sh` times plasma three ways and an ordinary cart for 10 s each; the cause stays unproven until that log is read.
5. **Not done.** (a) No comparison with the C++ renderer (`console_vox`): only the picture of Cairnlight's own spawn view was set beside the voxel cart's (same island, same spawn; the cart's camera sits at a different height and field of view, the C++ frame has Cairnlight's tutorial panel over it), so there are no pixel-difference or speed figures; no real-GPU time exists for the block shader (the agents have Mesa only). (b) View distance 48 was not tried (the constant `REACH` in `look.ember`). (c) The lamp region cost (34 ms for a region) is answered by the changed-rows upload and the three copies, not measured on the device. (d) Cairnlight itself was not changed (TODO.md). (e) Tests: `shader_core` has cases for the comma index, the grid sides and cells and an undefined vector operator; `vectors.ember` runs vectors, structs, a grid and a slice alias on the GPU against the CPU (and in WebGL2); the voxel cart has no automated test beyond the island building without a trap on both backends and `web_shader` compiling its shader in WebGL2 and drawing it (not blank).

## Ember Pocket: GPU Shaders, Review Fixes (2026-12-22, third pass)

1. **Work limit.** The cost of a shader was summed in 64-bit integers that wrapped: two nested loops of 2,000,000,000 turns loaded. The sums now saturate and the shader is refused as soon as the running cost passes the limit (`shader_glsl.cpp`, `add_cost`/`check_cost`). Tests: `shader_core` has 2 to 6 nested loops of 2,000,000,000 turns.
2. **Load hang.** One long expression (`x + x*0.5f + ...` with thousands of terms) made the shader pre-pass quadratic before the depth check. The pass now checks nesting depth first (`shader_prep.cpp`, `too_deep_block`); 20,000 terms are refused in milliseconds (test in `shader_core`).
3. **Web context loss.** `render.js` forgot `eps`, `epsTried` and `epsState` on `webglcontextlost` and `webglcontextrestored` and told no one: the dead context's programs were reused (flat colour, GL error 1282). It now resets them and tells the core `ec_shade_host(0)`. Test: `console/tests/web_shader_loss_page.html`, run by `test_web_shader.sh` (fails without the fix).
4. **Numbers.** A bare float number in a function a shader reaches is an f32 (`-1.0`, `x * -0.5`, `clamp(x, -5.0, 5.0)`, `vec3(-1.0, 0.0, 1.0)`, `c ? 1.0 : 0.0`, `2.0 * 3.0` all work); the messages say `write -1.0f`; the voxel cart's `neg()`/`sel()` are gone. Test: `shader_core`.
5. **CPU and GPU agree.** In functions a shader reaches the CPU wraps `+ - * <<` and negation of an i64 to 32 bits (`(e as i32) as i64`, free in the GLSL), masks shift counts with 31, and clamps a float before it becomes an int (as `e_f2i` does); `sin` now reaches 500,000 (it gave a constant past 100,000). `shader_gl` shows 0 pixels different for the overflow carts; the guide lists what can still differ (`pow` of a negative, `log` of 0, `atan2(y, 0)`, `tan` near its pole, float division by zero, integer division by zero).
6. **No GPU path.** When a shader stops on the CPU the picture says `THIS CART NEEDS A GRAPHICS CHIP` at the top left; the CPU gives up after 8 stopped pixels in a row instead of burning the budget on all 23,040. The guide's two sentences are corrected.
7. **Not done** (from the review): divide by zero and 1-D array index out of range differ between CPU (pixel 0) and GPU (0 for the term); the CPU fallback is not charged per frame (8 heavy full-screen calls took 2.2 s a tick on the interpreter); `shade_off` stays set after one failed compile, also for later carts, and programs are never freed across carts; `u64` and `u32` sums are not wrapped on the CPU; the hex, `dither`, `frame` and game-side `pget` notes are missing from the guide; `unknown function sinn` is followed by a confusing second line; whether the Market can install an `@shader` cart (no quarantine yet); the float division by zero difference (CPU 0, GPU infinity).

## Ember Pocket: Cairnlight on the GPU, the Engine (2026-12-23, branch `feat/cairnlight-gpu`)

Why: the player said Cairnlight "needs a bit more view distance though and better lighting". This is stage 5 of `docs/planning/plan_GPU_SHADERS.md` without the game: the console's own block world in an `@shader`.

1. **Built.** `vox[x, y, z]`, `walk(vox, from, dir, reach)` (a C++/GLSL builtin with a fixed declared cost, 192 cells, ends at the highest block), `vox_paint(h)` (the block's texture at the hit, both faces, water and cut-out blocks; far or grazing it is the texture's main colour, `vox_draw`'s own rule), `vox_glow`, `vox_glow_sky`, `vox_glow_lamp` (soft corners), `vox_ray`, `vox_eye`, `vox_pos`, `vox_dist`, `vox_depth(h)`, `deep(colour, brightness, d)`. In the game: `gpu()` 129, `away(d)` 130, `vox_view()` 131 (all overridable; the headless test counts 42). Plan section 7.1 and the guide page have the details.
2. **The world on the GPU.** The core stamps every 2 KB row a cell write really changes and plans the upload into three copies (`ec_vox_plan`); hosts carry out ops (`ShaderGl::vox_frame`, `EPS` in `shader.js`), with a byte budget (512 KB a frame, `EMBER_VOX_BUDGET`). Costs: a block 3 calls and 6,144 bytes (three copies); a lamp at night 78 calls and 178,176 bytes in a 128 x 48 x 128 world; a new 4 MB world 4,194,304 bytes in 1 call for the first copy.
3. **Sprites.** A shader hands its view depth back in the spare bytes of its colour target; sprites keep the call they covered and their own distance in two planes; the merge pass decides. No read-back. `vox_spr` after `vox_view()` does it by itself.
4. **Tests.** `shader_gl_test` (Mesa) and `web_shader_vox_page.html` (Chromium, SwiftShader): the view of `vox_draw` against the shader (84 of 23,040 pixels differ, all at texel and block edges), every kind of world change read back byte for byte from all three copies, sprites in front of and behind a hill, both world sizes, each with a control that fails.
5. **Not done.** The game's own shaders (`land`, `sky`, sun, lamps, water), the timings on the ANS13, see TODO.md.

## GLASSKEY HALL: Romi Tale 2, a Rhythm Game (user-requested 2026-12-22, built breadth first)

The user asked for the Romi games to start in parallel and for the whole game first, detail later. GLASSKEY HALL (`console/carts/glasskey_hall/`, plan `plan_ROMIS_CASTLE.md` section 3) is complete from the title to the ending: four songs (Candlestep 100 BPM, Ink and Glass 112, Turret Reel 128, Hush Nocturne 150) that unlock in order, a story card before the first song and after each of the first three, and an ending scene after song 4.

- **Play.** Four lanes (LEFT, DOWN, B, A; SELECT swaps B and A). Press the lane when an ink key meets the line, never touch a glass key, hold a long key until its tail. Harmony is a window of the last 20 judgements; if it holds too few hits the hall falls silent. Three panes; the third crack shatters. Stars: 1 clear, 2 at 80% accuracy, 3 at 95% with no cracks.
- **Timing.** The cart counts ticks from the `music()` call and judges at `step * tps + OFFSET`; `music_pos` is never used (it reports a tick late). The test proves the lead onsets in the audio stream land exactly there, also across a pause. OFFSET (-12..+12) is on the options screen with a metronome.
- **Charts** are generated from the tunes by `tools/romi_chart_draft.cjs` into `charts_data.ember` and linted (R1..R10). They load one lane row a tick (worst tick about 48k units in the instrumented run, 75k in the plain replay at the real limits, under the 300k budget).
- **Save** is its own 32-slot block with a checksum (slots 54..57 stay the test harness's). No global scoreboard (local bests only).
- **Test** `console/tests/glasskey_hall_test.cjs` (wave 3 of `tools/check_console_web.sh`): lints, exact-timing proof, a scripted NEW GAME to ending run (18,718 ticks, 5.2 minutes, 3 stars each), controls, 108,000 random ticks, save across restart, budget replay at the real limits.
- **Polish later:** song 1 is sparse (82 keys); more drum keys and pattern variety per song; hand-tuned charts instead of the draft policy; a longer story and a nicer ending picture; Romi poses and a boss-like backdrop per song; more hint wording; the handheld listening check of the OFFSET default.
- **Unrun here:** `console/linux/test_headless.sh`, `test_live_run.sh`, `test_qemu_aarch64.sh` and `test_qemu_oldglibc.sh` were edited for the 16-cart catalog (glasskey_hall is index 4 in the sorted list, so launcher inputs after it moved by one) but not run; the six moved `PIN_FNV` values in `test_qemu_oldglibc.sh` were taken on the x64 host binary only (aarch64 parity unchecked), and the native `console_headless_test` audio pin for glasskey_hall came from a JS replica of its scripted run. (Settled on `feat/romi-tales`: the native run gave the same audio pin, and the QEMU script passed with all eight pins.)

## Romi Tale 2: LANTERN WALL, a Castle Defence Game (user-requested 2026-12-22)

The user asked for breadth first on the Romi series: "make the full game and then go back to hone in detail afterwards" and "start the other Romi games in parallel". Lantern Wall is the second Romi tale (cart id `lantern_wall`, plan `docs/planning/plan_ROMIS_CASTLE.md` section 4). By day Romi builds and lights; by night the Gloam's creatures come for the Great Lantern and Romi flies among them to help.

**First pass built (branch `feat/lantern-wall`, a separate worktree).** Title, intro, night list, perks, 3 maps and 8 nights, 8 builds (Archer, Chime, Glow Lantern, Nest, Hedge, Bramble, Sap, Spring) with three levels for the first four, 6 foes (Dustling, Rattlepot, Thimble, Paper Kite, Mop Ram, Siege Ram), Romi's spark, stars and four perks, own save, ending, stats page and Global Scoreboard (board "main", score is the sum of the per-night bests). Controls: D-pad moves Romi, A opens the build wheel or upgrades, B holds the spark, START opens the night menu (BEGIN, REBUILD LAST BOARD, SELL EVERYTHING, SEE FOES, LEAVE).

**Calls made (the user asked for no questions).** Planning phase is called Dusk (clock stopped, selling refunds 100 percent; at night builds cost 125 percent and selling refunds 50). Menus stay real time at night. A retry skips the night card. A lost night names the foe that leaked most and what answers it. Foe previews and kite flight lines show at Dusk. Each map has its own wall colours. Night 1 was made harder than the plan's feel (8, 14, 22 dustlings). The Glow Lantern beam fires every 14 ticks (9 at level 3) because at 8 it won night 3 alone. The Siege Ram has 100 hit points and armour 2, so only beams, chimes of level 2 and up, and thorns hurt it.

**Tests.** `console/tests/lantern_wall_test.cjs` (lean): the lint (forbidden words, pronouns, TIDE), a scripted run from NEW GAME through all 8 nights to the ending and the scoreboard (about 25,000 ticks), the save across a restart, and a 40,000-tick random run on the real limits (max 158,000 units a tick, aim 300,000). Layered reference plans per night are in `console/tests/lantern_wall_bots/refs.cjs`; single-kind spam plans lose nights 3, 5, 6, 7 and 8.

**Polish list (the hone-in pass).** Map C (the moat court) is sparse: add pillars, statues or a second route. Archer spam still wins nights 1, 2 and 4, so those nights want a foe the archers cannot answer. Night 5 and 7 reference margins are thin. The sound pass (tunes are placeholders from the first draft) and a look pass (archer red blends with the map A wall, route dots are faint at night). Touch-up of the dawn and ending cards. A sell-by-cell shortcut. A balance sweep with more plans than the reference set. Perk values are guesses. The ending is one page.

## Spire Flight: a Romi Tale, a Shoot-'em-up (user-requested 2026-12-22)

The user, 2026-12-22: "I want you to work breadth wise first and make the full game and then go back to hone in detail afterwards. It's been a week and you only have one game demo." and "Start the other Romi games in parallel while you make more rooms for game 1". Design: `docs/planning/plan_ROMIS_CASTLE.md` section 5 (branch `feat/spire-flight`).

- **Built (breadth first).** `console/carts/spire_flight/` (cart id `spire_flight`, 17 files, bundled to `console/carts/spire_flight.ember`): title, story, a gift choice (heart, stars or stronger wings), three stages (Moonrise Battlements, Lantern Spires, Storm Crown) with a script of 74 to 111 spawns each, three bosses (Weathercock, Kitebinder, Grey Lamplighter), result screen with stars, a three-page ending, save and a Global Scoreboard board. Fly with the D-pad or the left stick, A fires (hold), B blooms (a bullet-clearing burst), START pauses.
- **Test.** `console/tests/spire_flight_test.cjs` (in `tools/check_console_web.sh`): a planner plays NEW GAME to the ending (about 20,300 ticks), random input 2 x 60,000 ticks, save restart, stick, a sit-still control and an un-instrumented budget replay (worst tick about 154K of 1M units).
- **Registered** everywhere updraft is: CMake, ABI, headless, cart files, bundle, market, docs, fuzz pin, audio pin, live and QEMU scripts.
- **Polish still to do** is the open item in `TODO.md`.

## Romi Tales: GLASSKEY HALL, LANTERN WALL and SPIRE FLIGHT on One Branch (2026-12-22)

The three finished Romi games (a rhythm game, a castle defence with a scoreboard, a shoot-'em-up) were built on three branches and are joined on `feat/romi-tales` for one pull request. Each game is as its own branch left it (bundles equal: glasskey_hall `c7ed563f`, lantern_wall `d3c7084e`, spire_flight `5845ce27`); nothing about how they play changed.
- **Counts.** 18 pre-loaded carts (15 on master plus the three), 19 embedded with the launcher. The sorted launcher grid is blaze_maze, cinder_run, ember_pinball, ember_pong, glasskey_hall, hello, homefire, iron_crater, lantern_wall, last_ember, mosskeep, ridge_run, spire_flight, steamworks, sunward, tidewatch, updraft, warmlings; every launch input in `test_live_run.sh`, `test_qemu_aarch64.sh` and `test_qemu_oldglibc.sh` was regenerated from the grid index (the stale homefire and last_ember launches in those scripts, left over from earlier registrations, were fixed too).
- **Pins taken again, from real runs.** The audio pins by `console_headless_test --write-music-pins` (the three games' lines came out equal; only the launcher's cart record hash moved because its menu now has 18 entries); the eight `PIN_FNV` frame hashes by x64 `ember_pocket_native` (only tidewatch moved, to `ddb88c6c`, because it launches later; run to the same cart age it gives the old hash); then `test_qemu_oldglibc.sh` under QEMU matched all eight. The docs-insert fuzz pins of the three games are checked by the gate.
- **Gate.** `tools/check_console_web.sh` runs the three games' tests (`wave2_lantern_wall`, `wave2_spire_flight`, `wave3_glasskey_hall`).
- **Polish lists** stay with each game's section above and its open `TODO.md` item.

## Romi's Castle: the Review's Polish List and the Joined Branch (2026-12-22)

Romi's Castle (`feat/romis-castle-2b`, cart `romis_castle`, 19th pre-loaded cart) was joined with GLASSKEY HALL, LANTERN WALL and SPIRE FLIGHT. The sorted launcher grid now holds 19 carts (20 bundled with the launcher); launch inputs, counts and the pins that move with the set were retaken from real runs. The cart is unchanged (md5 `4166b12a`). The review's open list:

- [x] Bellmaw keeps its cracks after a death or after leaving (SAV_WING_D bits 0-1) and its Mothlings come slower (first 420 ticks, then every 480); the end-to-end test now runs NEW GAME to the ending in one session at three hearts (2026-12-23, branch feat/romis-castle-polish; `plan_ROMIS_CASTLE.md` 16 "The polish pass: play and clarity").
- [x] Library rooms (Map Room, Reading Nook) were bare: furnished (2026-12-23, the look pass; `plan_ROMIS_CASTLE.md` 16 "The polish pass: the look").
- [x] Great Hall, Gallery and Banner Hall looked alike: each has its own look (2026-12-23, the look pass; `plan_ROMIS_CASTLE.md` 16 "The polish pass: the look").
- [x] Shortcuts after each gift: kneel again at a used shrine and Romi is back at the Foyer lantern with full hearts in about 1.3 seconds (2026-12-23).
- [x] The pause NEXT line knows every wing (nineteen numbered lines), and the pause screen has a small map with the goal room marked (2026-12-23).
- [x] Hint toasts for the Cistern hole and the first Hush veil, each once (SAV_WING_C bits 0-1) (2026-12-23).
- [x] Music for zones 4 to 7, for the bosses and for the ending: eight tunes on one theme, changed on bar lines, and stings in their keys (2026-12-23; `plan_ROMIS_CASTLE.md` 16 "The polish pass: the music"). Not yet judged by ear, and the bass filters wait for the engine's filter lines (TODO).
- [x] Scoreboard submit (SELECT on the ending card, the castle total `main`), a finished badge on the title, a credits page without names; the play time runs (could not reproduce 0:00:00: the clock counts castle ticks and is saved with every event; now checked in the end-to-end run and shown on the pause screen) (2026-12-23).
- [x] Cobwarden art: a cobwebbed stone spider with a readable tell; the second attack, the rubble (2026-12-23).
- [x] Bridge remnants in D2 (2026-12-23, the look pass; `plan_ROMIS_CASTLE.md` 16 "The polish pass: the look").
- [x] The Crown Gate's upper area (2026-12-23, the look pass; `plan_ROMIS_CASTLE.md` 16 "The polish pass: the look").
- [x] The R1 moon over the corbel (2026-12-23, the look pass; `plan_ROMIS_CASTLE.md` 16 "The polish pass: the look").
- [x] The older Castle safety tests mended for all 22 rooms (2026-12-23, branch feat/romis-castle-2b). `romis_castle_stone_test.cjs` and `romis_castle_edges_test.cjs` read the rooms, exits and names from the cart source and fail on a room they do not cover: every edge in both directions crossed the way a player does on the real cart (no death, at most one heart, a safe point clear of thorns and foes, no bounce loop, no tick inside stone), random play from every foothold, a Romi who stands still after each arrival (240 ticks, 120 in a boss room) or at each lantern (900 ticks) loses no heart. Game faults fixed: D2's open west edge (arrived in H3's stone), the corner nudge that slid Romi out of a wall edge, H3's east-doorway Rattlepots (asleep from x 148 / x 64; the kit's east doorway freed the second pot to land in the key walk), the R2 and R1 Mothlings and the Cellar Stair Dustling that walked into a waiting Romi, a guard whose patrol is under 6 px wide is a post (the L4 west guard flickered), a safe point is never set on a footing a foe shares, the Hover scroll text (UP once falling). Hub parts a-o and s0-s5, door, keys, roof, throne, undercroft, exits and walk pass. Retired with the rules they pinned: the two-gift build's gifts notice, end card and H0 teaser (keys test), the L4 'every landing on the west stack is hurt' rule and L4unsafe I5 (user option A). Loosened, by name: the edges tick-cost bound 28,000 to 32,000 units (U3 glints reach 28.9k; the real limit is 1,000,000), the foes-mode hearts rule is at most one heart in the first 90 ticks and three in all (a bot that walks into a patrolling foe again after its i-frames is not an unfair room). Gate: `tools/check_console_web.sh` wave 4 runs the door and keys tests, stone parts a-d, edges still in 4 shards and one seed-picked shard of each of plain, glide and foes (`ROMI_SWEEP_SEED`); `ROMI_SWEEP=full` runs every shard and the late (Dash and Hover) mode too.

## CAIRNLIGHT Joins the Main Line and Gets Its Own 16 Colours (2026-12-22)

CAIRNLIGHT (`spec/block-game-full`) was joined with `train/2026-12-23` (origin/master plus the three Romi games and the two audio plugins) and now sets the CAIRNLIGHT palette of `docs/planning/plan_CART_PALETTES.md` 7.1 (Stage 5).

- **The join.** Natives are renumbered: the palette natives are 91 to 94, the block game's `vox_*`, `body_*`, `blob_*`, `pad_caps` and `leaving` are 95 to 128 (128 console natives). All 39 natives added after runtime 1.2.0 are in `native_is_overridable`, so a cart of somebody else with its own function of that name keeps it (`console_headless_test` section 48 (h) lists them). One path for `btn` 14 to 19 and the sticks: master's code is the base and the block game's (L3 sprints, R3 levels the view) was already in it; the tick mask is 0xFFFFF everywhere. `ec_light_plane` reads the shader layer's visible plane. 19 carts in the launcher (cairnlight is the second); the launcher inputs, QEMU specs and pins were taken again for that grid.
- **The colours.** `VOID NIGHT DUSK SLATE MOSS FOG MIST FROST CINDER EMBER FLAME*2 TIMBER AMBER*5 SAND LICHEN TIDE` (see `console/carts/cairnlight/looks.ember`). Slot 4 is the dark muted green (MOSS), 14 the light one (LICHEN), 11 brown (TIMBER), 13 pale sand. Only FLAME and AMBER glow (fire, lamps, emberstone, a lit hearth or kiln, the sunset sky); no green, brown, grey or EMBER does, and EMBER is only a deep red (bricks, the warmth meter's low half). CINDER is a warm dark brown here (`40261c`), not the console's maroon. Grass is MOSS with LICHEN flecks, leaves MOSS with LICHEN lights, reeds, sprouts, kale and the Mossback green; wood is TIMBER with CINDER seams and SAND rings; loam is CINDER with TIMBER specks. HUD and menus use SAND for headings and what is selected (a light that does not glow), LICHEN for "done", FOG for rules.
- **Renderer.** The one place the renderer shades a colour itself is the lower part of a block icon: for any palette but the console's it is now the nearest colour to 0.62 of the slot among darker slots that do not glow (`vox::set_base_palette`, `icon_shade`), so wood icons stay brown. The block game's light is the light plane and needs nothing else.
- **Ledger.** The re-read hint is a popup (up or down opens it), not a box over the goal list; hints wait while a page is open.
- **Pictures** through `tools/display/cairnlight_look.py` (the display's own look, bloom of the glow marks and the light plane), frames from `console/tests/cairnlight_look_dump.cjs` and `cairnlight_look_scenes.cjs`: a work folder outside the repository (`contact_sheet.png`, `before/`, `after/`).
- **Not done** (the review's polish list stays): moss patches near water and stone (the plan's green rule: no moss block exists), a darker green for the leaf shade at night, the hearth and kiln windows could use a FROST heart, the Mossback sprite is only recoloured, no ANS13 device look yet.


## Records and Queue Additions (2026-12-23)

Merge records for PRs #72 to #93 are in `TODO.md` ("In review"). The items below were collected in the work notes since 2026-12-21 and were missing from the queue.

- **ArkOS handhelds: a packaging tool in the repository (user-requested 2026-12-22).** Two ArkOS devices (RK3326, 640x480 and 480x720 screens, no PortMaster on the card) run Ember Pocket from a package made by hand. Make it `tools/package_arkos.sh`: it builds the old-glibc aarch64 package like `tools/package_ans13.sh`, with its own launch script (no PortMaster, no `systemctl`), a `gamelist.xml` entry and the screen size set to 640x480. Done when one command writes an installable folder, a QEMU or script test checks the launch script and the gamelist entry, and a fresh card plays a cart from it.
- **The faster web runtime, in this order.** (1) Carts on the Ember-to-WebAssembly backend (`docs/planning/plan_WASM_BACKEND.md` section 6: the remaining integer ops, `CopyBytes`, `MakeSlice`, `StringDecrypt`, slices as arguments; start on the interpreter and switch at a tick; exact parity; community carts stay on the interpreter until fuzzed): in work on `feat/carts-wasm`. (2) GPU shaders and the cheaper look on the web (both merged for native in PRs #85 and #89). (3) The console off the page's main thread: a worker with an `OffscreenCanvas`. (4) Faster loading: cached compiled carts, the IDE and docs split from the player, a smaller module. (5) The drawing natives with WebAssembly SIMD. Each step is done when `tools/perf/web_perf.cjs` shows its gain with frames and units unchanged.
- **Plain Release builds have no console tests.** `EMBER_BUILD_LINUX_CONSOLE` is OFF by default, so a plain Release build runs 497 tests instead of 514 or more. Done when CMake prints a message at configure time (or the developer docs say in one line) that the console tests need `-DEMBER_BUILD_LINUX_CONSOLE=ON`.
- **The emulated ARM CI job is too long.** `linux-arm64-qemu` took 86 minutes on a slow runner; the three filter-lab tests already moved to the `macos-arm64` job and the apt step retries. Done when the job finishes in a time the team can wait for (under 45 minutes on a slow runner), by splitting it, moving tests to native ARM runners or trimming what QEMU repeats.
- **Cinderbox and Hearthbox release readiness.** The v0.1 packages are unsigned (Windows SmartScreen warns), Intel Macs are unsupported, Prism Good at 192 kHz needs a fast computer, and the host menu names in the install notes were written from memory. Done when the Windows build is code-signed and the macOS builds signed and notarized, each plugin has been tried in Cakewalk, Cubase and FL Studio with the menu names in the notes corrected, and an Intel Mac build exists or is declined in writing.
- **Polish of the four Romi games.** Romi's Castle, GLASSKEY HALL, LANTERN WALL and SPIRE FLIGHT were built breadth first (the whole game playable first). Done when each one's polish list (in its own section above) is worked through, each is played to its ending on the handheld and judged, and the gates stay green.
- **Cairnlight's picture as an Ember shader (decided 2026-12-22).** The user asked for more view distance and better lighting, and whether the voxel renderer could be Ember. The voxel shader cart holds 60 fps at 160x144 with view distance 34 on the ANS13 (round 3 on the device: 61 fps, draw 6.3 ms, present 9.6 ms; compile 827 ms once, then cached). Cairnlight moves its picture to a `@shader` (`docs/planning/plan_GPU_SHADERS.md` stage 5); the CPU renderer stays as the fallback. Done when Cairnlight plays on the shader at 60 fps on the handheld with sun, shadows, lamps and water, and the CPU path still draws the same world where no GPU exists.
- **Cairnlight, the full game.** The block game is a playable slice (CAIRNLIGHT, one WARMTH meter, a large finite island with an ending): saving, physics, light and both sticks are built (stage A, on the spec branch), the first night is stage B. The user asked for what an ordinary block game has and this one lacks: chunking, saving, breaking, optimizations, mobs, building and physics, and sprinting on the stick click. Done when the whole list is in, saved worlds survive a restart, and it runs at 60 fps on the handheld. When it merges, the `vox_*` natives need `native_is_overridable` entries or new numbers.
- **Developer note (audio).** `docs/VST3_PLUGIN_GUIDE.md` now says that `CodeGenCtx::audio.inline_samples` skips `ScopedContextGuard`, so scripts written by a user must be compiled with `EmberModule::untrusted`.
- **Ember Pocket Plus (`EP-16+`) native shell and spec follow-up.** The web shell, expanded bottom deck, and `// @cart.shell:` metadata across catalog/Market/Publish/Cairnlight are in PR #101 (`feat/ember-pocket-plus-shell`). Still open: the native `EP-16+` border/touch layout in `console/native/` + `console/shell/` and the matching `console/shell/shell_spec.json` entry (with `gen_shell_spec.cjs --check` vectors).


## Five Showcase Games Join the Console (2026-12-23)

WYRM GRID, LANTERN CROSS, KILN STACK, DRIFT ROCK and PRISM BREAK (finished in a showcase work tree) are pre-loaded carts 20 to 24 (25 carts, 26 bundled with the launcher), on `feat/example-carts`. They are cart directories (`console/carts/<id>/main.ember` with five parts `part1.ember` to `part5.ember` of under 480 lines each, which the 600-line rule of `bundle_carts_test.cjs` needs, `scoreboard.ember`, `icon.bmp`) with the bundles `console/carts/<id>.ember`. The games are the finished ones; the only changes are listed here.

- **Text changes.** Non-ASCII characters replaced by "-"; comments and names that pointed at other companies' games reworded (DRIFT ROCK and KILN STACK; `srs_kick` is `wall_kick`); `import "scoreboard.ember";` and the scoreboard hooks added. Offline the five play exactly as the originals: the end-of-run frame hash of the original and the bundle is equal on a 6,000-tick scripted run (random buttons, seed 5) for all five, and on std input at 150 to 3000 step 150 on seeds 1 and 5 for the first build (only the end frame of each run was compared, not every tick).
- **Faults found and fixed.** PRISM BREAK: a music line with a `-` in its drum row was refused by the music parser (the victory fanfare was silent and the log held an error); a ball caught exactly in the middle of the paddle could bounce straight up and down for ever (the bot that keeps the ball dead centre never cleared stage 1; the ball now leans to the nearer side); a negative saved best showed on the title. WYRM GRID: the relic and victory cues had a stray `|` at the end of their rows, so both cues were refused by the music parser. LANTERN CROSS: a negative saved best. Four of the five were refused by the WebAssembly emitter ("CopyBytes outside the aggregate locals") because of `match` on a struct with a destructuring pattern (`Pt { x, y } => ...`); each such match is now plain field access, same behaviour, and all five run compiled in the page (`console/tests/showcase_carts_page.cjs`).
- **Global scoreboard (overlay v3).** One board each (WYRM GRID has three: CLASSIC, PORTALS and DUEL). Online, SELECT on the title and on the run-end screen opens it; SELECT keeps its old job everywhere else and everywhere offline (`lb_available() == 0` shows no hint). LANTERN CROSS, PRISM BREAK and DRIFT ROCK use SELECT for music on those two screens offline and give that job to B online (the hint says so). The game does not step while the board is open and the shader margin keeps its picture. Spec: `console/tests/scoreboards/<id>.cjs` through `console/tests/showcase_lib.cjs`.
- **Tests.** One test per game (`console/tests/<id>_test.cjs`, 15 to 30 s each): start, play, lose, retry, pause with the music (records are counted), mute or volume, the best score saved and reloaded, damaged saves (negative, huge, wrong magic, random slots), D-pad only and stick only, random input for 6,000 ticks on the real limits. PRISM BREAK is played by a ball-following bot through all six stages and the boss to the victory screen (about 14,000 ticks); the other games reach their stage clear, wave clear or line clear through the cart's own code with a small state setup. They run in the gate as `wave2_showcase_carts` (part 2 of 4). Pins retaken from real runs: `cart_audio_pins.txt` (five new lines; the launcher's cart hash moved because its catalog grew), `docs_insert_fuzz_test.cjs` (`callRefusal` may now be a list), the QEMU `PIN_FNV` values of the nine carts whose launch tick moved (the same cart age reproduces every old pin), `console_abi_test.cjs` (the five carts draw their own palette from boot; pinned from a run).
- **Launcher.** 25 carts: 7 rows of 4, the last row holds one. All five have 24x24 icons in the console palette.
- **Not done / notes.** `cart_wasm_test` takes about three minutes more than before for these carts (the CPU shader, 20 to 70 ms a tick, runs in both the interpreter and the compiled run; the five run at three limits instead of seven). The "later stage" pictures of LANTERN CROSS, KILN STACK and DRIFT ROCK are an early screen of a bot run, not stage 2 or later (no bot for the lane or well play). The scoreboard pictures are the module framebuffer in the cart's palette (no display glow). The old "[5/6] zip" line of `test_qemu_oldglibc.sh` still has an old input while asserting last_ember. A human play-test on the handheld is still open.

## Ember Pocket: Cairnlight on the GPU, the Game (2026-12-23, branch `feat/cairnlight-gpu`)

The player's wish: "a bit more view distance and better lighting". Cairnlight (`console/carts/cairnlight/gpu.ember`) draws its world with two Ember shaders, `sky` and `land`, over the console's block world when the console has a graphics chip (`gpu() > 0`); the CPU renderer (`vox_draw`, 160 x 72, 16 to 24 blocks) stays for everything else, with the same rules and saves.

1. **View.** NEAR / FAR / FARTHEST = 24 / 40 / 56 blocks (default FAR 40); the fog begins at 64 percent and goes into the sky's own colour; creatures and cold do not depend on it. Creatures beyond the view are not drawn.
2. **Light.** Corner shade and smooth light, the sun with real shadows that move through the day (rises mid-dawn, sets mid-dusk), warm lamp light from the world's own light with a 3 percent flicker, a carried lantern, water ripples, glints and sky at low angles, caves dark but readable, dusk and dawn glow, clouds, stars, a moon, the great flame's haze. Only blocks with a glow flag shine in the bloom. Setting LIGHT: FULL / PLAIN (no shadow ray, no corner shade, no clouds).
3. **Loading.** One pixel of the loading picture is drawn by each shader so the host builds them behind it, and the title waits until `gpu() != 2`.
4. **Cost.** A tick of the game: 355,000 units and 1.15 ms before (`vox_draw`), 248,000 units and 0.2 to 0.45 ms after (x64 host, rough). The ANS13 decides the frame time: `romi_work/block_game/gpu_device/RUN.sh`.
5. **Engine fix.** `return -1` in a shader was not seen as leaving the pixel, so a full-screen shader over another dropped the one under it; fixed in `shader_glsl.cpp`, tested in `shader_core_test`.
6. **Tests.** `cairnlight_test`, `cairnlight_survive_test` and `cairnlight_wide_test` run on both renderers (`GPU_PATH=1` takes the shader code path in every tick; headless modules work no pixels). Pictures: `romi_work/block_game/gpu_pictures/sheet.png`.
7. **Handheld (2026-12-23).** About 40 fps by day and 52 by night at view 40, light FULL; the table and the causes are in `plan_GPU_SHADERS.md` 7.2. Steady 60 needs engine work (halo, coarse map, half-resolution shading).
8. **Not done.** a mirrored land in the water, lamp shadows, a moon that lights the land.

## Ember Pocket: Cairnlight at a Steady 60 on the Handheld (2026-12-23, branch `feat/cairnlight-fast`)

Why: the player's frame rate on the ANS13 was 30 to 55 by day (view 40, FULL). An Opus planner measured and prototyped a design; four parts built it in parallel (core, native, web, game; the contract is `docs/planning/plan_GPU_SHADERS.md` 7.3) and this branch joined them with master and the new water.

1. **What is in.** The map of heights kept by the core and sent in rows beside the three copies of the world (`ec_vox_heights()`, kind 2 operations; the tops texture of the first draft is gone: one read a turn); the walk by columns and groups and the writer's own `S_Hit e_vox_walk`; `vox_clear` (the exact sun) and `vox_light3` (light and corner shade from four reads) as shader natives with C++ twins; constants as numbers, the dither without a loop; the fused pass (land, HUD merge and the display's first pass in one pass, three attachments, native and web, `EMBER_NO_FUSE=1`); `pad_caps` on the web and the hints by it; Cairnlight's new water, its look list and old-save mapping.
2. **What was found at the join.** With the exact sun (`vox_clear`) in the cart's shader the day tour at view 40 held 57.5 on average with 29 of 48 seconds under 59, against 60.4 with 1 under 59 for the 8 sample points (the old build: 41.6). Hybrids and shorter reaches did not help; the cause is not known (a bench of the generated shader would tell). So FULL uses the sample points, `GL_SUN_EXACT` in `gpu.ember` keeps the exact one for a later own program. The core's text of the walk is within 0.2 ms mean of the planner's measured one (7.36 against 7.13 ms, land pass alone).
3. **Numbers** (ANS13, tour carts of 65 s, all FULL unless said; mean / lowest second / seconds under 59 of 48 counted from the 12th): day view 40 60.4 / 58 / 1 (two runs); view 56 59.9 / 56 / 4; view 24 60.8 / 59 / 0; dusk 60.8 / 59 / 0; night with 48 lamps 61.0 / 60 / 0; PLAIN 61.0 / 60 / 0. Before: 38 to 45 on average with lowest seconds of 28 to 34 and 48 or 49 of 48 to 49 seconds under 59. The standing scenes (day, night, dusk, forest, cave, steep hillside, lake; views 24, 40, 56; FULL and PLAIN) went from 35 to 56 frames a second to 59 to 61 from the second after the start of play (table in plan 7.3). The fused pass is worth 4 to 6 frames a second on the day tour (55.9 without it). Three shader carts and three ordinary carts, mean draw time before / after (ms): shader_cave 5.68 / 3.93, shader_plasma 5.24 / 3.73, shader_water 6.98 / 7.06, blaze_maze 1.24 / 1.14, ember_pong 1.09 / 1.11, prism_break 5.41 / 5.59; all at 61 frames a second (the two games with no vsync wait at about 200); the water cart and prism_break are 0.1 and 0.2 ms slower, within what two runs differ.
4. **Tests.** `shader_core`, `shader_core_vox` (1,053 checks: the walk against the old walk on 310,000 rays, the island, light, packing, no read outside), `shader_gl` (now with the frames from each change until the drawn copy holds it, at the small budget and at the hosts' 512 KB: 0 frames everywhere), `web_shader` and its pages, the four parts of the web gate, `console_abi_test` on both modules. `pocket_shader_e2e` fails on one cart on hosts whose software GL fuses multiply-add (see plan 7.3 "Open"); at master it failed there too, with a halo difference, which is repaired.
5. **Left.** The first second of a cart (the driver compiles the shader, 2.7 s) and the second after (55 to 58 while three copies fill); the start of play (46 to 52 frames for one second in every run, old build too: a 20 ms light tick, 470 KB of uploads in 80 to 90 calls, `vox_frame`); the exact sun as a setting needs its own shader program; rows of a small world sent at their width; a program-binary cache; a web comparison of fused and separate on a real GPU (on SwiftShader fused was 13 to 15 ms against 9 to 11).
6. **The review's fix round (2026-12-23).** (a) Holes at exact ties: a ray through the edge where a wall meets a roof was skipped by both columns. The walk now keeps a column whose top or gap ends exactly where the ray is (inclusive, strict for a gap), tries the y cell first at a tie with an x plane, and after a z step exactly on a y plane takes the cell before the y step; `vox_clear` follows the same rules. Tests in `shader_core_vox_test`: sealed rooms with a roof over the inside only (5,972 of 45,921 rays leaked before; 0 of 113,680 after), the roofed corridor of the start pose over every pixel ray and eye heights, and the grazes counted. The start pose's picture: 29 odd pixels became 10 (base 9), the cave pose 53 became 9 (base 0): single dark pixels where a ray goes within a float rounding of an edge and the face chosen differs (not holes). A fourth rule (a tie with a group's edge takes the z step inside the group first) fixed more grazes but cost 1.5 frames a second on the handheld in any form, so it is out. (b) A touch device whose browser reports a fine pointer beside the coarse one (a pen, a mouse on a tablet) got the mouse bit and with it the STICKS layout, which the touch shell cannot drive: the web sets the mouse bit only for a fine main pointer or a mouse really used, and the cart takes a mouse beside a touch screen as no reason for sticks; tests `web_pad_caps_test` and `cairnlight_caps_test` (held D-pad up walks 6.15 blocks, A does not jump; the old rule walks 0.00 and jumps). (c) ANS13, same carts, old final build against this one (mean fps counted from the 4th second): day tour view 40 60.3 against 59.9, view 56 60.0 against 59.5, day 60.0 against 59.7, forest 60.0 against 59.8, lake and steep 60.4; the first draft of the fix (all four rules) held 58.5, 57.4, 58.8 and 58.7. master (PR 101 to 105) is merged: `gpu`, `away` and `vox_view` are now natives 130 to 132 behind `music_filter` 129.

## Export a Game for Linux Handhelds from the Web App (user-requested 2026-12-23)

The user: "want us to package a pre-built binary of our ArkOS Linux runtime with the web app, and add a share export option to bundle it with the runtime to export for Linux game console" (to be done "at some point"). A game written or opened on the page leaves it as one zip that plays on a handheld, with nothing else to install.

- **For the player.** Share gets "Export for handheld". It downloads `<title>-handheld.zip`; unpacked into the card's ROM folder, the game is in the Ports menu with its name, picture and icon, and starts straight into the game, without the launcher.
- **In the zip.** `ports/<Title>.sh`, and `ports/<id>/` with the runtime, the bundled cart, its icon, an empty saves folder, a gamelist entry with a screenshot, a short README and the licences. The launch script finds the pad mapping, sets the executable bit (a card's file system and a zip both lose it) and writes a log, as the hand-made packages do.
- **One runtime for all.** The aarch64 build against glibc 2.28 runs on ArkOS, EmuELEC and PortMaster systems alike; it is 8.4 MB, 3 MB compressed. CI builds it with the old-glibc toolchain and publishes it beside the site with its version and SHA-256. The page fetches it on the first export, checks the hash, and keeps it, so that later exports work offline. It is not part of the installed app's first download.
- **In the page.** The zip is written in the browser (stored or deflated entries, no library, no server). Multi-file carts are bundled first. A cart that needs a newer runtime than the published one says so. A game from somebody else exports with its author's name; the source is inside, as in every share.
- **Order.** After the packaging tool above (`tools/package_arkos.sh`): both use the same folder layout and launch script, so that the tool, the hand-made cards and the export cannot drift apart.
- **Then: several games in one zip (confirmed by the user, 2026-12-23).** Tick games in a list (own ones, built-in ones, installed Market games); the zip carries them with the launcher, which then starts first. Unpacking a second export onto the same card adds games and never touches saves. The page shows the size before the download.
- **Then: handheld PCs and desktops (confirmed by the user, 2026-12-23).** The same export with an x86-64 Linux runtime: a folder with a start script and a desktop entry that also works when added to a game launcher as a non-store game, full screen at 1280x800, with the built-in controls. Built in CI against an old glibc, with SDL linked in, so that it starts on every common distribution. The export asks "Handheld console" or "Handheld PC or desktop".

**Done when** a game made on the page is exported, unpacked onto an ArkOS card and an EmuELEC card with no other step, and plays there from the Ports menu with sound, buttons, sticks and saves; CI starts an exported folder under emulation with the old libraries; and a changed or half-loaded runtime file is refused with a plain message. The two steps after it have their own lines in `TODO.md`.

## Faster on the ARM Handhelds (user-requested 2026-12-23)

Plan: `docs/planning/plan_ARM_SPEED.md`. The user asked for "custom assembly magic for the ARM target" and matrix instructions. The chip (Cortex-A35) has none, and no shipped game does matrix maths; but one prototype with steps 1 to 5 took the processor time of a frame on the ANS13 from 11.4 to 5.8 ms in Ridge Run, 11.7 to 5.5 in Romi's Castle and 9.0 to 4.2 in the launcher, with the games' results unchanged. The largest gain is plain C++ (step 2, about 4 ms in the moving games); NEON adds about 0.5 there. Steps 1 and 2 alone: Ridge Run 11.4 to 7.3, Romi's Castle 11.7 to 7.1, the launcher 9.0 to 4.8. The steps are in the order players get them. The generator (step 5), which the user asked for first, starts on the first day beside the others. This carries out part of GA-PERF-02, 08, 09 and 11 for ARM64.

- [x] **Step 1: the picture check with `memcmp`** in `console/display/display_core.cpp`. Ten lines, waits for nothing. Done when Mosskeep and Romi's Castle need about 0.75 ms less processor time a frame on the handheld (measured with the prototype) and the same pictures are drawn in the same turns. Built (2026-12-23, `feat/arm-speed`): `ScreenModel::draw` compares and copies with `memcmp`/`memcpy`; Mosskeep 0.80 ms and Romi's Castle 0.52 ms a frame saved on the handheld.
- [x] **Step 2: the halo on the processor in plain C++** (`tools/look_proof/halo_cpu.hpp` becomes product code) for pictures the processor made; GPU passes stay for shader pictures and as `EMBER_HALO=gpu`. Then no picture check in loop turns without a tick, and Calm's limiter by table. After `feat/cairnlight-fast` is merged; does not wait for step 3. Done when Ridge Run, Cinder Run, Steamworks, the Castle and the launcher save about 4 ms a frame on the handheld, `pocket_display_gl_test` keeps its limits both ways, and the look gate is passed: both ways compared on the handheld, by numbers and by the user's eyes. Built on `feat/arm-speed` (2026-12-23): `halo_cpu.hpp` in `console/display`, F1b, F4; Ridge Run saves 4.5 ms a frame, look gate part 1 on the handheld passed (307 comparisons, largest difference 3 of 255). **Not finished until the user says yes on the picture pairs** (`build/halo/look/user`): the processor halo is **opt-in** (`EMBER_HALO=cpu`, `halo_cpu_default()` in `display_gl.hpp`); the default stays the GPU passes until the user's yes, then the default flips (one line) and the `pocket_display_gl_cpu` / `pocket_display_gl` tests swap their roles. Without the flip the moving games lose about 4 ms a frame. **Closed 2027-01-01 another way:** the glow stays on the chip, in one dispatch or three passes (the section "The Glow in Few Stages" at the end); the processor's halo is a switch and no default.
- [x] **Step 3: one header for NEON routines and their plain twins** (`console/kern/kern.hpp`), a bit-for-bit test on random and nasty input, a check of our own object files that no fused operation gets into the ARM build, and `-ffp-contract=off` for `ember_pocket_native` and `pocket_audio_test`. Can start now. Done when all three run in CI. Built (2026-12-23): `console/kern/kern.hpp` (`spr_row`, `spr_row2`, `pal_rgba`, `pal_rgba_plane`, NEON and plain twins), `kern_test` (46266 checks), `tools/check_no_fma.sh` with a self-test, `-ffp-contract=off` on the pocket program and the sound test; 0 of 29 own objects fused after F5.
- [x] **Step 4: NEON sprite rows** (`n_spr`, pixel counts exact) **and the halo's NEON routines.** After step 3 and the merge of `feat/cairnlight-fast`; the halo part after step 2. Done when Romi's Castle saves about 0.7 ms a tick, the halo about 0.5 ms a frame in the moving games, and every golden hash and unit count is unchanged. Built (2026-12-23): sprite rows in `n_spr` (Mosskeep tick 1.93 to 1.16 ms, the Castle 1.36 to 0.48) and the halo NEON routines (`cells_neon`, 0.44 ms a frame in Ridge Run); `sec_sprite_rows` and `halo_cpu_test` compare with the old loops. P1b (whole-number halo) not built.
- [x] **Step 5a: a switch for the generator, and level 1.** `--jit-level N`, `EMBER_JIT_LEVEL`, `ec_set_codegen_level`, the CMake default `EMBER_JIT_LEVEL_DEFAULT`; level 0 is today's code byte for byte, level 1 the six options the audio filters use. The backend and PERF lines name the level; a first crash puts a game on level 0, a second on the interpreter. Can start now. Done when both levels pass every parity test and the handheld shows 0.03 to 0.5 ms less per tick. Built (2026-12-23): levels 0, 1, 2, `--jit-level`, `EMBER_JIT_LEVEL`, `ec_set_codegen_level`, `ec_stat(19)`, the level in the PERF line, CMake default `EMBER_JIT_LEVEL_DEFAULT=0`; `jit_level_test` pins level 0 to today's machine code (golden file).
- [ ] **Measure battery and heat** (two hours each, today's build against the prototype) on the ANS13, before step 5b's large part; later an hour of play on both ArkOS handhelds. Needs the user's handheld for an afternoon. The two programs and a start script are ready in `romi_work/arm_speed/build/battery/` (`run_battery.sh today|new`, not started); needs the handheld for two afternoons.
- [x] **Step 5b: the better ARM64 generator (level 2).** Error code behind the function and shorter checks, values used where they are, constant division without `sdiv`, constants at their use, narrow values in one instruction, base-and-index access; plain arrays instead of hash tables. **Level 2 also runs games of strangers** (files named on the command line, games copied into the scripts folder), so the stack-place check that a skipped load loses (`emit_arm64_test` 40c) is a safety defect that blocks it. Done when Ridge Run's tick falls from 1.12 to about 0.51 ms, loading is not slower than today, the language suite, `cart_cmp.sh` and the error cases are equal at levels 0 and 2, and hostile games (bounds, budget, depth, stack frame) stop cleanly at level 2. Built on `feat/arm-speed` (2026-12-23) behind the words of level 2: G1 `cold`, G5 `norm`, G3 `divc`, G6 `intidx`, G2 `direct`; Ridge Run tick 1.43 to 0.88 ms on the handheld, results identical. **Not built:** x64 level 2 beyond level 1, const globals as numbers. The level default stays 0. (double, checked 2026-12-26: Of TODO 832. Built (#115, #122); hostile sets, language suite and loading are met. Found no handheld time for Ridge Run's tick with the newest words (goal 0.51 ms); const globals as numbers not built.)
  - Built on `feat/arm2-generator` (2026-12-24), each its own word of level 2 with its own test (ARM64 only; x64 and wasm are unchanged): `nodepth` (no call depth count where the call graph shows nothing can reach the limit; the console and `ember_aot` decide it; a module compiled that way runs only when the depth limit is high enough), `regs` (a value used only inside its block, no call between, lives in x16/x17/x4-x7 or d17-d31, its slot is not written but still checked, `emit_arm64_test` 40c3), `consts` (G4: a constant read in its own block is made where it is used, no slot, 40c4), `boolbr` (a compare, a `!` of it or `== false` of it that only the block's branch tests becomes cmp + b.cond, floats keep the NaN rules, 40c5), `mathops` (`sqrt`, `abs`, `floor`, `min`, `max` of ext_math as one or two instructions, the native's exact result; only where depth checks are off, since a native call counts one level of depth).
  - Instructions a tick under qemu (100 ticks, `console_run --jit-map` + the icount plugin), level 0 / old level 2 / + nodepth / + regs / + consts / + boolbr: ridge_run 289016 / 130390 (nodepth, from 146559) / 124827 / 106670 / 96192; steamworks 459338 / 204923 / 197785 / 167742 / 151254. Code of all 27 carts, arm64: 23.42 MB level 0, 20.27 level 1, 17.80 old level 2, 12.64 with the words above.
  - Tried and dropped (no gain): one scaled access for a global float array at a fixed index (the int path already folds it), a slice stored onto its own place (no such store exists in the carts).
  - A defect found on the way: a frame home out of `ldur` reach is read through x10, so a binary operation that loads its second operand into x10 first must load the first one into x9 first (`cart_cmp.sh` caught it as 6 units on Pinball; the hostile programs have no far frames, add them).
- [x] **Step 6: sound without a division in the phase wrap.** Can start now. Done when the rendered probe file is the same byte for byte and the synthesiser needs about 9 % less. Built (2026-12-23): `dsp::wrap_phase` is one select; the probe file is byte for byte the same; the synthesiser needs 7.9 % less on the handheld.
- [x] **Step 7: level 2 becomes the default** when the list in section 4.3 of the plan is done, a week of the user's own play included. (double, checked 2026-12-26: Of TODO 834, 1145, 1169. CMakeLists.txt:52 still 0. Night run ended without a difference (night_wt1O/night.log: 1,422,600 native, 124,800 arm64 programs). Left: a Mac and a week of play (owner).)
- [x] **Find out what the sound thread does** (1.2 to 1.65 ms a frame in games with music, 0.62 in the silent launcher, of which our own code is 0.5 to 0.6 and next to nothing) **and where 1.3 ms of the launcher's main thread go.** A profile first; plan, section 8. Answered in `docs/LINUX_HANDHELD.md` and the plan (2026-12-23): about half of the sound thread is libasound's dmix mixing; `AUDIODEV=plughw:0,0` saves 0.2 to 0.3 ms but needs the card to itself (the user's decision, not made); the main loop now sleeps to the tick's deadline (0.07 to 0.22 ms a frame). (double, checked 2026-12-26: Of TODO 837. Answered in docs/LINUX_HANDHELD.md:250 (about half is dmix mixing). Left is the owner's choice of plughw:0,0.)
- [x] **The sound thread of Ridge Run and Cinder Run cost 4 ms a frame more since master's new music** (2026-12-23, found while measuring `feat/arm-speed`): Ridge Run's `SDLAudioP` thread takes 5.5 ms a frame on the handheld against 1.4 before `console/carts/ridge_run/audio.ember` and the music filters joined; Cinder Run shows the same +4 ms in whole-program time. It is the largest cost left in both games. **Done when** the cost of the filters on the RK3326 is understood (a profile of the sound thread) and either lowered (NEON or a cheaper filter) or accepted knowingly. (double, checked 2026-12-26: Of TODO 838; still open. 66390d5f renders voices in blocks, but I found no handheld profile of the filters since (TODO 836 f says never timed). Needs the handheld.)
- [ ] **Later, on demand: "transform these points" as a native** (NEON, plain twin, assembly behind `EMBER_ARM_ASM`), when a game or the engine moves about 500 points a tick; then small structs in registers. Not planned: `vec3` and `mat4` as language types.

## Steamworks: Steam Pressure Pushes Other Fluids (user-requested 2026-12-23)

- [x] **Steam pressure moves water and lava in `steamworks`** (user, 2026-12-23: "for steamworks we should try to emulate steam pressure pushing other fluids if possible"): today steam is a gas that rises and spreads (`step_steam` in `console/carts/steamworks/sim.ember`) and a turbine deletes it; no rule makes steam move a liquid (the only pressure rule is the 3-cell head spread of water sitting above water). Look at a pressure rule in `sim.ember` (a sealed pocket of steam over a liquid pushes the liquid along a pipe or up a shaft, the more steam the harder). It must stay inside the per-tick budget (under 120k ThinIR steps), keep the verified solutions and negative controls of the 30 chambers valid (or re-verify and re-par the ones it changes), and be a decision for the puzzles, not another order-free valve click (see the overhaul item). **Done when** a chamber can be won only by building steam pressure to push a liquid, `steamworks_test.cjs` covers it, and no existing chamber's solution or control flips without a re-verification. (done, checked 2026-12-26: PR #114 (5bd55be8): console/carts/steamworks/sim.ember header, gas pressure moves liquid bodies; chambers and pieces need it. TODO 796 can be ticked too.)

## Game Art and Water: wishes of 2026-12-23

- **Logos on the title screens.** The ten newest games (Romi's Castle, Glasskey Hall, Lantern Wall, Spire Flight, Cairnlight, Wyrm Grid, Lantern Cross, Kiln Stack, Drift Rock, Prism Break) have hand-lettered pixel logos in their own 16 colours, with a short looping animation each (the user: "Those are dope!"). They go onto the title screens as sprites, with the menus moved to make room, onto the web page and into the handhelds' own menus. Cairnlight and Prism Break get one more round first.
- **Launcher pictures.** The 24x24 pictures beside the scripts were redrawn for the same ten games and for six demos. Handheld packages must always carry `NAME.bmp` with `NAME.ember`: an installer that copied scripts only made every new game show the same cartridge. A later step may let a launcher picture bring its own palette (there is no green in the launcher's 16 colours).
- **Clear, painted water.** From the technique described by the makers of a well-known farming game in a public post (depth decides the colour, two waves that bend each other, foam in flat steps, light on shallow ground, the ground seen bent through the waves, glints on crests only), in our own look: the shader demo LAGOON runs at 60 on the RK3326. It becomes an example with a guide section that builds it up step by step. Cairnlight's water uses the same ideas; the moat of Romi's Castle and the river of Lantern Cross are next. Two lessons: decide a shoreline from exact positions, never from the last step of a search (it jumps as soon as the camera moves), and break a glint up with a crosshatch when it comes close.

**Done when** every one of the ten title screens shows its logo with a readable menu on the page and on a 640x480 and a 720x720 handheld; LAGOON is in `console/examples/shaders` with its guide section; and the water of Cairnlight, the moat and the river show depth and foam at 60 frames a second on the RK3326.

## Ember Pocket: Cairnlight Feel, Digging, the Item Label and the First Person Hand (2026-12-23, branch `feat/cairnlight-feel`)

The first play of the shader renderer gave three complaints: digging stops and sticks when sand falls into the dug cell or the crosshair moves; there is no label for the selected thing in the bar; there is no first person hand. All three are in the cart (`console/carts/cairnlight/`), tested by `console/tests/cairnlight_feel_test.cjs` (in the web gate).

**Digging** (`interact.ember`, `mine_tick`). The old rule counted a slip of the aim for up to 120 ticks and dug nothing meanwhile. Now, with the button held, the block under the crosshair is dug at once. The block being dug (`g_mcell`, `g_mprog`, `g_mkind`) and two blocks left behind (`g_mo_*`: cell, progress, kind, ticks since) are remembered; returning to a left block within two seconds continues its progress. A cell that changed its kind (sand landed, water came in) starts again from zero, so progress never carries over to a harder block. A block that cannot be dug says so once with a low tone and never holds up the next. Falling sand is a body drawn as a sprite, so it never stops the pick. The numbers of ticks needed are unchanged (loam 24, sand 18, slate 110, emberstone 420 with no tool). The outline and the cracks follow the crosshair (`mark_cell`, `crack_stage`, also used by `gpu.ember` for `gl_mx`, `gl_my`, `gl_mz`, `gl_crack`): the cracks of a left block show when you point at it again, a fresh block shows none, and with nothing pointed at the cracks of the block being dug stay. The console marks one cell, so only one block shows cracks at a time.

**The item label** (`hand.ember`, `draw_label`). The name of the selected thing is on row 112, centred over the selected slot and kept inside the screen: light grey on a dark plate always (never dark on the light ground), bright for 1.5 seconds after the selection changes, and then it also says what the button does (PLACE, SOW, EAT, USE, with the button of the pad in hand). An empty slot says HAND while bright and nothing after. A message (row 112) hides it. To make the row free, the day clock's words moved to rows 121 to 126 and its bar to rows 127 to 129, the breath rings moved up to rows 100 to 108, and the first-minute move hint moved up a row. The selected slot of the bar has a clearer frame (filled, a double line, amber corner marks and a notch above).

**The hand** (`hand.ember`, `hand_art.ember`). Our own drawn hand (artwork kept in the project's art folder, text in `hand_art.ember`): a right hand in a grey knitted mitt without fingertips, bare fingers, a sheepskin cuff at a right angle to the arm and a red sleeve that widens toward the viewer. Ten sprites (ids 20 to 35; the turned frames of the blow are made at load from the same text by exchanging rows and columns), 52 x 55 pixels at rest (a tool 62 x 66). It is drawn after the land on both renderers and before the HUD, cut at row 120 (the day plate now reaches the screen's edge, so no scrap of arm shows beside it; a label plate that meets the arm is carried to the edge). It holds the selected block as a small corner-view cube of the block's own colours (read back from the console's block icon), an item as its picture on a dark outline plate, a tool (the belt's tool for the block, or the blade at a creature) while you dig, or nothing. Motion: it rocks with steps (more at a sprint, one pixel of breathing when still), swings one blow every 16 ticks (every second chip of the dig, the fist turned over in the blow), pushes forward when a block is placed, dips along the arm and comes up with the new thing on a selection change, drifts and tints blue under water. Light: the colour tables of the artist (dusk, night with the sleeve keeping its reds, lamp, water), a lamp or a light in the hand warms it; the held block is one step lighter than the place and never a black shape. It is hidden on the title, in the pause, ledger, settings, satchel, dead and asleep. HAND ON or OFF is the ninth row of the settings screen, saved in slot 10 (1 off, 2 on; an old save reads ON).

**The title** now carries the hand-lettered logo (`assets/logos/cairnlight`, `title_logo.ember`, round 3 of the logo work) with the tag line and the world choice under it.

**Cost.** Label and hand together cost about 10,000 units a tick on the handheld (+0.11 to +0.17 ms a tick at p50; the game keeps 60 frames a second), 16,500 in the headless test (budget 60,000 and 0.4 ms).

**Left.** Calm (the host's reduced-motion colour slewing) is not known to the cart: the hand's light is eased, nothing flashes, and HAND OFF is the fallback. Tools show in the hand only while digging (there are no tools in the bar). The cube's colours come from reading back the block icon; proven on the web modules, to be looked at on the handheld. The label does not use `item_use` (those lines are long); a short button hint is shown instead.

## A Fuller Mix: Louder Bass, Balance, Pads, Reverb and Compression (user-requested 2026-12-23)

The user, after the filters shipped: "I fricken love the baselines. I think they might be a bit too quiette at the moment though ... increase their volume a bit, and also we should make sure our songs have a good frequency balance from high to mid to low, and fill in some pad sounds here and there for some. If our synth engine is not capable of that yet then we should add that, and also a reverb and compression affect using the system we made our filters in."

What the engine has today: four lanes (lead, bass, arp, drums) over eight mono voices, a filter written in Ember for lead, bass and arp, and one fixed compressor at the very end that only keeps the sum from clipping. It has no pad, no reverb and no compressor a tune can shape.

- **S1. Louder basslines, first and on its own.** Cinder Run and Ridge Run, then every tune whose bass is masked. Not by the volume number alone: a handheld speaker plays little below about 200 Hz, so the bass also needs audible overtones (saw or pulse, filter drive, a little envelope), and the lead and arp make room for it. Before and after clips at the same loudness, on headphones and through the handheld's speaker; the user decides.
- **S2. A balance check for every tune.** A tool that renders each tune and reports the share of low (below 200 Hz), middle (200 Hz to 2 kHz) and high (above 2 kHz), the loudness, and how far each lane is masked by the others, per section, with a target range taken from the tunes the user approved. A report over all games first; then the outliers are remixed. It becomes a test with wide limits, so that a later tune cannot fall out unnoticed.
- **S3. A pad lane.** `pad W V` in the tune's header and a `pad` row: held chords from the `chords` line with slow attack and release, two or three detuned voices, a filter line like the other lanes. The voice budget is the hard part: eight voices today, and an effect may never be cut by a pad. Either the pad has voices of its own, or it is one voice that sums its chord inside. Same sound on the page and natively; tunes without a pad stay sample for sample what they are.
- **S4. Reverb, written in Ember** and shipped the way the filters are (machine code made at build time natively, WebAssembly in the worklet): one shared room, `reverb <size> <damp> <mix>` for the tune and a send for each lane, so that the pad and lead can be wet and the bass and kick dry. Small enough for the handheld: a quality level that falls back to a shorter tail, and no more than about a tenth of a core. Rooms suit places: the cellar, the halls and the roof of Romi's Castle, the caves of Cairnlight.
- **S5. Compression, written in Ember:** a gentle one on the music bus (`glue`), and ducking of the pad and bass by the kick (`duck`), so that the beat breathes. The fixed compressor at the end stays as the safety net.
- **S6. Use it.** Pads in the calm tunes (titles, Homefire, Mosskeep, the Castle's Library and Roof), never everywhere; the Castle's bass filters named in `plan_ROMIS_CASTLE.md`. The Music panel shows the new words, and Hearthbox (the plugin) gets the pad, the reverb and the compressor too.

**Rules:** a tune without the new words sounds exactly as before; the page and the native build agree within the limits of the present tests; the whole of the music stays under half a core on the RK3326; sound effects always come first.

**Done when** the basslines are louder and the user likes them, every game's tunes pass the balance check, at least five tunes use a pad and three a reverb, and all of it plays on the page and on the handhelds without a dropout.

## Steamworks: primer, honest cuts, reason line (2026-12-24)

- [x] Limited-cut rooms: one press is one cut, the cut takes the best position within one cell, the frame marks the cells that go, pick marks show the cuts left (`docs/planning/plan_STEAMWORKS_OVERHAUL.md`, last section).
- [x] Nine practice pieces before the rooms that need them, skippable, once, findable under HOW IT WORKS; reason line when nothing moves.
- [x] Pieces for LAVA and OIL are not built; a partial cut in room 9 between two plugs needs a blind player's view. (done, checked 2026-12-26: b26db725 and ROADMAP 3604 to 3607: LAVA, OIL and OIL FIRE pieces built, room 9 frame rule tested. The blind player part is line 3608.)

## 2026-12 section L: language front, messages and silent traps (`feat/lang-front`, 2026-12-24)

Done on the branch (GA-DIAG-03 / -04 / -05 / -06 and four GA-LANG polish items): one report per unknown name per function and quiet expressions after a failed one; mismatch messages with the conversion to write; "N does not fit T (range; what to write)" for constants in lets, comparisons, ternary arms and `~0`; infinite `f32` literals, case labels outside the switch type and constant shift counts of the width or more are errors; `case -1:` works; `/` and `%` fold for the narrow types; a misspelled annotation is an error with the nearest name; a case may end in an if/else whose branches all end; `f()` and `&f` inside `namespace M` mean `M::f` first (warning when a top-level `f` exists too); did-you-mean for names, functions, natives, fields and structs.

Open:
- Host-registered annotation tags and the `@host.x` form (GA-DIAG-06 rest); the unknown-annotation check still has a fixed list of the language's own names.
- Fix-its for `if (x = 5)`, C-style declarations and the full top-level keyword list (GA-DIAG-03 rest).
- A way to name the top-level function from inside a namespace that has the same name (`::f()`): not needed until a program asks.
- `case` labels from `const` names or small expressions.
- The web modules and the docs embed (`ide_docs_data.js`) must be rebuilt by the main session for the editor to show the new messages and guide text.

## 2026-12 section M: join and review of the three language branches (`feat/lang-front` after merging `feat/lang-patterns` and `feat/lang-back`, 2026-12-24)

Done in the join: both merges (trap reasons `AssertFailed` = 13, `MissingReturn` = 14, both appended); case and match items share one check, so the out-of-range rule and the literal hint hold for `|` and `..=` items and for `match`; one message per slip in the new forms (float end of a for range, wrong f-string spec, refused cast); names inside an f-string carry their real position; plain-words parse messages for `for i in ..`, `for (let i in ..)`, `for (i: T in ..)`, `0...3`, `match n {`, `let v = match ..`, `let r = 0..5`, a comma after a struct field; no message per leftover token after a first parse error; a field default that does not fit is reported once, at the field. 46 break cases agree on the interpreter, the x64 JIT, WebAssembly and the arm64 interpreter and JIT under qemu; all bundled and Market carts give the same picture, units and sound on x64 (interpreter and JIT) and on the arm64 JIT.

Open:
- Done (fix round): the tree-walker is not Win64-only code: `math_matrix_runner --backend tw` runs it natively on x86-64 Linux. The new forms (`|` / `..=` items, assert, named missing return, for ranges incl. the type maximum) and the 44 break cases agree with the interpreter there; ctest `tw_new_forms` (tests/run_tw_new_forms.sh) keeps it so. Only the Win64 calling convention (ms_abi) is left to the Windows CI job.
- Done (fix round): `for (i in a..=m)` with a variable `m` at the largest value of its type now ends after `m` (hidden done flag in the parser desugar; spec section 13.3; fixtures `valid_for_range_inclusive_max*`). A literal end at the maximum stays an error.
- "function 'f' not all paths return a value" does not name the missing values when a `|` / `..=` match nearly covers the type (the warning that names them is not shown next to an error).
- `match` gives no value (`let v = match ..` is refused with a hint); an expression form is a language decision.
- The CLI trap line repeats the reason after an assert's text ("assertion failed: text (assertion failed)").
- `{n:>}` (an alignment with no width) is accepted and does nothing; an integer to enum cast is refused without saying what to write instead.
- A parse error deep inside nested braces can still be followed by one more real-looking message (block-level recovery stops at the next `;`).

## GLASSKEY HALL: the polish pass of a played review (2026-12-23, branch `feat/polish-glasskey`)

A reviewer played the game: the base was sound (clear in a minute, fair timing, no lazy plan wins) but feedback misled and the songs felt alike. Seven fixes, each with a check in `console/tests/glasskey_hall_test.cjs` (section G reads the framebuffer, so what the player is shown is proven, not only the state). Charts, tunes and filters are untouched.

- [x] **A song failed at its end with no warning.** The meter has a second GLOW notch at the clear line (`g_k_R * 12 / 1000` pips), pips under it are AMBER and under the fall line FLAME; the HUD shows a live `hits/need` (FLAME once the keys left cannot reach it); the fail cards say why (TOO MANY MISSES IN A ROW, THREE PANES CRACKED, TOO FEW KEYS HIT) and WRONG PRESSES n (EACH COSTS 2).
- [x] **A late press said EARLY.** `kp_press` keeps the sign of the near key's offset: a press after the key pops LATE, before it EARLY. Three of one kind in a row show TRY OPTIONS: OFFSET once a song.
- [x] **Long keys did not have to be held.** A drop now pushes a 0 into the meter, three stars need no drop, and the result card has HELD n/m.
- [x] **Song 1 opened on 8 s of empty board.** A hint with the four lane glyphs shows from the first tick; bar lines (and beat dashes) scroll like keys, so speed and beat show in every gap; songs 2 to 4 say LISTEN... until the first key is on screen; the intro names the lane button ("PRESS ITS BUTTON WHEN AN INK KEY MEETS THE LINE").
- [x] **Hit labels covered the keys to come.** Labels sit on the lane's socket under the line, no box, 12 ticks.
- [x] **Text on lit pipes.** The ending, the title star count and the story cards' START: SKIP and PRESS A stand on dark panels; the ending lists the four songs with their stars.
- [x] **Every song looked and opened alike.** The ready card names what is new with a drawn sample (FIRST SONG, NEW: LONG KEYS, NEW: TWO KEYS AT ONCE, LAST SONG: FAST, FULL OF GLASS) and says START PAUSES; the hall has a window sky, wall and floor per song (moonlit night, dusk, storm with lightning, pale dawn).
- [ ] Song 4 needs one rule of its own (it is song 3 faster with more glass): a chart pass with `tools/romi_chart_draft.cjs`, more than an hour; R1 and R10 bind it and the test proves the charts stay on the music.
- [ ] Double keys are rare in song 3 (12 of 194) and lane A carries 27 keys there against 70 on B: even it out in the draft tool.
- [ ] Glass asks nothing of a player who reads the keys; a glass key right after an ink key in the same lane is the only real trap: more of those on the music.
- [x] GOOD hits do not say early or late (a small arrow would let players correct themselves). (Done 2026-12-26: done. A GOOD hit shows a chevron on its socket, up for early and down for late.)
- [ ] The finale has no build-up: a short picture of the organ lighting pipe by pipe and Romi's bow as a drawn pose.
- [ ] Nothing says what the stars are for; after the ending there is no reason to replay beyond the count.
- [x] The intro types about 12 s before PRESS A shows (a second A skips it); say "A: FASTER" on the label. (Done 2026-12-26: done. The label reads 'A: FASTER START: SKIP'.)
- **For the user to judge:** how the three new halls feel in play (dusk and storm are darker, the dawn is bright: do the ink keys stay easy to read), whether the live `hits/need` in the HUD is clear, and the LATE/EARLY and OFFSET line on a real handheld. Not judged here: how it sounds.

## Lantern Wall Polish Pass (2026-12-23, branch `feat/polish-lantern-wall`)

A reviewer played the first pass. Verdict: the frame is good, the play is uneven. This pass answers it without a balance change: the reference plans still win, and the nights whose Dusk plans won with hundreds of glimmers unspent now lose.

- **Night 1 teaches what it expects.** The card says kills pay glimmers, to keep building at night and that A on a loft upgrades it. The loss card says `YOU HAD n GLIMMERS LEFT` and `KILLS PAY: BUILD AT NIGHT TOO` when a loft was affordable (it used to say `MORE ARCHERS` after every glimmer had gone on archers). At night the glimmer number blinks while a loft is affordable.
- **The gates speak.** A row's first foe sounds the horn and names the gate (`WAVE 2: TOP GATE`, `SEVERAL GATES` when two send at once, `THE SIEGE RAM IS AT THE GATE`); a gate about to send blinks an amber frame with the first foe of the group for 150 ticks. Sound and drawing only.
- **The beam is capped.** A Glow Lantern pulse burns at most 4 / 6 / 8 foes (levels 1 / 2 / 3), not every foe in 4 cells. Dusk-only plans lose nights 3 and 6; reference plans win night 3 with 10 glow, night 6 with 8, night 7 with 5 and night 8 with 6. The loft text says level 1 cannot hurt armour; night 4's rows are tighter (2,535 to 1,818 ticks).
- **Dustlings read one by one** (dark outline, light cap, dark feet), **the Siege Ram crumbles** (five bursts, a shake, a line) and **the dawn card waits 75 ticks** after the last foe, and **the ending is its own scene** (a sunrise band and eight wall lanterns that come on one by one).
- **Small things done:** the wheel opens on the kind built last and B cancels; the Dusk HUD says `START: NIGHT MENU`; Romi hovers above the cell; the night 1 card names the new builds and the bramble icon is brighter; the dawn card says `B: LIST - A PERK IS READY`; `1 STAR`; a quiet night hints at SELECT for 2X.
- **Test.** `console/tests/lantern_wall_test.cjs` now also checks the beam cap, armour, night 4's rows, the gate lines, the Ram's lines, the dawn beat, the loss card, the HUD blink, the ending's sunrise and lanterns, the wheel, and a run from NEW GAME to the scoreboard with the buttons only (`lantern_wall_bots/buttons.cjs`; the plan player no longer rewrites the reference plans).
- **Still open** (the unchecked items in `TODO.md`): the score rewards not building (glow x 1000 plus unspent glimmers); whether night 5 (3 glow) and night 7 (5 glow) are too thin at a human's pace; the music agent's notes (nights 1 to 7 share one night tune, the ending runs on the Dusk tune); the web modules and the picture pins wait for the joiner.


## Spire Flight: the polish round (2026-12-23, branch `feat/polish-spire-flight`)

A reviewer played the game: the frame is good (title, story, gift, stage card say the goal; three stages with their own foes, hazards and tunes; standing still, camping and sweeping blind all lose). What spoiled it was reading the screen. Done in this round, each with a check in `console/tests/spire_flight_test.cjs` (section 8):

- **Stage 2 shots readable.** The plain enemy bullet is a SPARK frame round a VOID centre and a FLAME core (it reads on red and on night); the decorative lanterns are 6, dark (EMBER on CINDER); the boss warning keeps its box on every tick and only the word WARNING blinks (the box is wider, the old text ran over its edge).
- **A held A fires** from the stage card on (`fl_fire` reads the button raw; the arm-on-release latch stays for menus).
- **Foes tell before they fire.** `fl_tell(k, t, x)` is true in the 16 ticks before a fire tick (spout, chain lamp, lantern turret, thimble, gilt beetle); the drawing blinks a frame round the shooter and a spot at the mouth of aimed foes; the spout and the lantern turret got a FLAME row. The Bellfly (one volley when it enters) has no tell yet.
- **Pick-ups say what they did.** Banners at y 34 in their own slot (`g_pk`, so a boss banner is not overwritten): THISTLE / MOONBEAM LV n, (SWAPPED), MAX, FIREFLY, +1 LIFE, +1 BLOOM, SHOT WEAKER, and once per stage the first gust: GUST: FLY OUT OF THE WIND (the streaks are 2 px thick now).
- **Stage 3 looks like its own place:** a cloud ceiling at two speeds, a few tall dark spires, a battlement wall at the bottom, no town and no amber windows; the Hush Cloud has a MIST rim.
- **A won stage lights a spire:** it rises at x 122 (not 112: the words would touch it), the lantern is lit at tick 80 of the clear (flash, `sfx_life`), "SPIRE n OF 3 LIT"; the clear lasts 200 ticks; the result screen names the next stage.
- **Bosses:** Grey Lamplighter 520 strength (phases at 364 and 156); the Kitebinder's aimed pairs are trios with a shot along the line to Romi, so "hold A at its height" loses from its door. A banner at tick 6000 says the boss flies off in 20 s.
- **Score:** an unused bloom pays 500 (was 2000, which made "never press B" the best plan). Old bests stay as saved.

Measured (planner that is never hit, boss clock from the door): Lamplighter 2493 ticks (41 s; was 57 s), Kitebinder 33 s. A planner that re-decides every 0.3 s clears stage 3; "track its height and hold A" loses stage 2.

Open (not done): the golden of the level-0 machine code (`jit_level0_golden.txt`) and the QEMU launch pins want taking again on a host build (the cart source changed; the web modules and the pins that move with them are for the joiner); the title still says "GOAL: STOP THE GREY LAMPLIGHTER" after the ending and shows no finished mark; the Hush Cloud bursts into six shots without a hint; the Kitebinder and Lamplighter hit flash is a white block; a tell for the Bellfly; the stage select already plays a deny sound on a locked stage (listen on a handheld, the reviewer heard nothing); a human playtest of the new balance (the Lamplighter fight is still about 40 to 50 s).

## 2026-12 section N: review of growable lists and maps (`feat/growable-lists-maps`, 2026-12-24)

A hostile review of `T[..]` and `map[K]V` (GA-LANG-14 phases 2 and 3). Repaired on the branch:

- **Budget.** A map with many colliding keys paid for the rebuild of its index only by size, so one `remove` could run for seconds inside a tick's budget. Growth and `remove` now charge the probes of the rebuild (`probes / 4`), in the store and in the JavaScript twin alike.
- **Copies.** `rows[1] = rows[2]` and other copies between two lists reached through an index copied nothing, and a copy through two names of one list emptied it. The source is read through a view taken before the target is cleared.
- **Hot swap.** A list is kept across a swap only when the layout of its element (and key) is the same, not just the size.
- **Refused at compile time now:** an index, count or key that resumes a coroutine or joins a thread; a list or map of a struct without fields; a local list in a function that reaches a `yield` through a call (two coroutines shared it); a `const` struct that holds a list.
- **Messages:** one message on a host without lists; `delete m[k]`, `for (k, v in m)`, comparing lists, returning a list, a struct literal for a struct with a list field.

Open:

- **The web modules are not rebuilt.** The store has been compiled for 32-bit WebAssembly but has never run there; the console tests for lists and maps must pass in the web gate before this is merged.
- The JavaScript twin of the store (test harness) has no memory allowance, so a `reserve` past the allowance differs between the native runner and the twin.
- `xs[i]` out of range does not name the list; `@realtime` and `@shader` refusals name the native (`__ember_list_push`) and not `push`.
- The natives are callable by their names (`__ember_list_push`); the place check refuses everything that is not a list.
- No spelling for an array of maps; no warning for removing from a list or map while walking it; (the console `--watch` prints lists and maps since 2026-12-25) more than 100,000 list places in one program are not registered. Open after the review of the text maps (2026-12-25, details in TODO.md under GA-LANG-14): the temporaries of list and map statements are not reused in the frame (many walks in one function leave the native JIT), `--watch` for struct and float values, a `string` handle as a key in `ember run`, `map[K]string` values.
- The Win64 tree-walker has not been run with lists.

## Ember Pocket: the Shader System Completed (user 2026-12-24, branch `feat/shader-complete`, builders A and B)

User, 2026-12-24: "make sure the shader design uses our ember native shader system, and if it discovers edge cases our system cannot handle it should improve our shader system". Design: `docs/planning/plan_GPU_SHADERS.md` section 10; gaps from the ray and world research: the shared gap list of the work folder (R1 to R17, W1 to W8). List A (language, GLSL writer, CPU version) is built on this branch, list B (hosts, saved programs, pace and guard, contexts) on `feat/shader-hosts`.

- Built (list A): the text pins of every bundled shader (`shader_pins`); the size count of the program written out in full (20,000 steps, 64 KB) and the picture's work sum (800 ms by count: later calls in 2 x 2, else left out); `@shader(w, h)`; loops with a way out counted while they run (budget 32,000, same stop on chip and CPU); `noise`, `perlin`, `layers`, `hash`, `hills`, `hills3`; `bits`, `low_bit`; `vox_top`; the plain message for `rnd`; the shader_core_vox test built without fused multiply-add (gap 7: the test was wrong, not the engine).
- Not built (list A): the CPU version in 8 ms slices (A3), arrays of every number type in one texture, `sget`, `soft`, `const` tables, `switch` (A4), a shader that fills a grid (A7, R2, HIGH for carts with a land of their own), `u64` and equal division by zero (A8), the guide page's last lines and the editor names (A9). `vox_see` is list B's.

## Ember Pocket: the Shader System: Join and Review (2026-12-24, branch `feat/shader-complete` with `feat/shader-hosts` merged)

User, 2026-12-24: "make sure the shader design uses our ember native shader system, and if it discovers edge cases our system cannot handle it should improve our shader system". The review wrote ten shaders from the guide page alone, 38 mistakes, hostile carts, and compared every bundled cart with the state before.

- Repaired: `frame()` in the game's code of a cart with a shader was always 0; whole numbers made from the console's own words (`frame() * 1000000000`, `hash(..) * 70001`, `floor(x * 1.0e9) as i64`) are the chip's 32-bit numbers on the processor too (the chip's text unchanged); a message about a grid names the author's line; `shade` without any `@shader` says what to write; the picture sum counts the whole-screen walk of `vox_see`; the guard forgives one machine stop (one run without the cart's graphics) and locks at the second, a web page that is left takes its marker along, a picture over a second marks again; the web host made the walk pass's textures on the look table's unit (a GL error and one picture of sky at a cart's start).
- Cairnlight's land asks `vox_see`. Measured on the ANS13 with one build, the same tour with digging, two runs of each setting in changed order: pictures in 23 s at view 40: 1,377 to 1,383 against 1,300 to 1,372 (overlap automatic) and 1,319 to 1,325 (overlap off); at view 112: 1,372 to 1,378 against 1,327 to 1,337 and 1,285 to 1,299; view 24: equal within a picture a second. The chip's own land time, mean and worst: view 24: 7.1 / 9.4 ms against 10.3 to 10.9 / 14.9 to 16.0; view 40: 8.0 to 9.3 / 9.1 to 10.9 against 12.4 / 14.9 to 15.8; view 112: 9.9 / 12.0 against 15.2 to 15.5 / 19.4 to 19.7. The picture is the same to the pixel on the Mali, on Mesa and in the browser. The pace on or off changes nothing measurable.
- Open: the one second with ticks of 33 ms (43 to 44 pictures with `vox_see`, 44 to 47 with `walk`: the second pass costs the processor about 0.65 ms a picture); a shader that reads its own picture of the tick before (a lingering glow freezes after 8 ticks); a plain array index outside the array and a number that is not a number differ between chip and processor; the messages that only reach stderr and two messages in the language's words; TRY AGAIN and a lost context on the native host; the CPU version in slices; one walk for several `vox_see` calls; `@land` in the warning's list; view distances 40, 80 and 112 in Cairnlight's options.
- Strangers' `@shader` carts in the Market: accepted since 2027-01-02. Still worth doing: the CPU version in slices (a browser without WebGL2 stands for 1.7 s a tick with the heaviest allowed picture), the messages on the screen with TRY AGAIN, the lost context on the native host, and the Market's own check (size, cost, a first run on the server's side).
- At landing: rebuild the web modules and re-stamp `console/web_module_inputs.txt`.
- Fix round (same branch): the one second with 43 to 44 pictures is 45 now (see TODO.md): one `Uniform1fv` for the camera, the aim table sent when it changed, the walk pass left out while its input stays and shared by calls with the same camera; the second target's remaining cost (about 0.4 ms of draw time a picture) is the driver's. New in the language: `smoothstep(a, b, x)`; messages with what to write for a number of the wrong kind, a cell as a whole number and a whole array; a pixel that stops on the processor names its line and reason; the program cache's trim leaves a file it cannot measure alone.

## ARM round two: joined and reviewed (2026-12-24)

`feat/arm2-console` is merged into `feat/arm2-generator`. Review: no wrong code found (details and the open list in `TODO.md`, "ARM round two, join and review").

One handheld run, Cairnlight in dense reeds (turns a second / tick in ms): before both branches 54.2 / 2.13; joined, old level 2 words 55.0 and 55.8 / 1.73 and 1.74; joined, new level 2 words 56.0 and 57.0 / 1.49 and 1.46; joined with the automatic overlap 60.0 / 1.57.

- [x] Rewrite the unpushed history before a push (a compiled Python file with a home path in one commit), then rebuild the web modules and stamps. Done 2026-12-24.
- [x] Loading at level 2 no slower than level 0 (was 30 to 340 ms slower a game on the handheld): done 2026-12-25, the cost was the emitter's VReg hash tables; see "Loading at level 2 no slower than level 0" at the end.
- [ ] The overlap switch: measure the two ArkOS handhelds, compare with the panel's own rate instead of a fixed 59.3, and let it switch off again. (2026-12-26: tick with 'panel's own rate and switch-off built 2026-12-26 (pocket_overlap.hpp); ANS13 measured 60.12 Hz'. 'Measure the two ArkOS handhelds' stays open: carry it over as a new open line.)
- [x] Level 2 as the default stays open (plan section 4.3): language suite under QEMU, 1,800 ticks, a night of random programs, a Mac, a week of play, all with the new words. (double, checked 2026-12-26: Of ROADMAP 3424 and TODO 1145. Suite, 1,800 ticks, hostile sets and the night run are done; a Mac and a week of play are left.)

## Steamworks: a piece before every new rule (2026-12-24, second round)

- [x] 19 practice pieces (HOW IT WORKS, scrolling list, all named in order): CUT, AIR, VALVE, CLAY, PUSH, STEAM, BURST, DRY KETTLE (before 7), WHEEL and CUT CLAY (before 8), OIL and HOLD (before 9), STONE (10), LAVA (11), COLD and OIL FIRE (12), STILL (13), SUCTION (14), FUSE (18). At most two in a row before a room. Each ends with a second of quiet and its rule (at most 32 letters) in a box that stays until A.
- [x] Ten one-time labels point at a sign the first time it shows in a room (minus gauge, trembling plug, hold ring, P and SPACE line, S, O, G, L, valve letter, lift line); slot 47 bits 20..29. Pieces keep bits 0..18, bit 30 = all skipped.
- [x] Reason line: oil lost or burned up ("THE OIL LEAKED AWAY", "THE OIL BURNED UP").
- [x] Room 9: the frame over a plug cuts that plug, between two plugs it cuts nothing and says so (tested).
- [ ] Watch with a blind player: whether the pieces are too many for a player who knows the game (skip is on START), and whether the boxes cover scene parts.

- [x] Labels wait for their piece (round 2 fix): the pressure line and the lift line come in PUSH, the trembling plug in BURST, goal letters in the piece that first shows them; in a chamber a label shows if its piece is done or skipped, or the room is the one that needs it (old saves). Order in a fresh game: AIR minus gauge, PUSH lift line and pressure line, STEAM valve letter, BURST G and trembling, WHEEL S, OIL O, HOLD ring, LAVA L.

- **Block worlds (2026-12-24):** two studies agree on the way: rays without meshes, the walk in a pass of its own (`vox_see`), then a window that moves over land made from a seed, a far map for the horizon, and a third world in Cairnlight. The steps are in the last section of `TODO.md`.


## Differential Fuzzer (GA-COMP-06 / J1f, 2026-12-24, branch `feat/differential-fuzzer`)

`tools/fuzz/` holds a generator of random valid Ember programs (`gen.py`) and a driver (`fuzz.py`) that runs each program on the ThinIR interpreter, the x64 JIT, the WebAssembly module (the carts' imported-memory form, under node) and the x86-64 tree-walker, and with `--a64` on the AArch64 JIT under qemu, and compares what happened. `tools/fuzz/README.md` says how to use it.

- **What is compared.** At the passes `none`, `default` (the wasm recipe) and the full recipe: result bits or trap (reason, line:column, operands), the budget units, and a hash of the globals, equal on every back end; result, trap reason and globals equal across the pass settings; the tree-walker's result or trap reason; the same again at a call-depth limit of 3, 5, 8 or 12; and under `--debug` (checked arithmetic; the wasm emitter refuses it). A timeout, a back end that gave no line, a runner failure or a harness error is a finding, not a skip, and each back end has a floor of programs it must have run on.
- **A difference** is shrunk (lines, blocks, operands, literals) to a small program with the same kind of difference; seeds are printed and `gen.py --seed N` gives the program again.
- **CI.** `diff_fuzz_fixed` (1000 seeds), `diff_fuzz_controls` (a bit flipped on each back end must be reported; an empty run and a missing build must fail; the same seed must give the same program) and `diff_fuzz_shrink` (a 260-line program must shrink to at most 12 lines) are ctests with the label `backend_conf`, run by the `backend-conf` job (which now also builds `math_matrix_runner`). The long run is `.github/workflows/fuzz-nightly.yml`: every night and by hand, x64 for the given minutes and the AArch64 JIT under qemu for a quarter of that, the smallest program of each kind kept as an artifact.
- **Found and repaired** (each with a fixture in `tests/lang`, which the backend-conf corpus runs on every back end): the sign of zero under float negation (`valid_float_neg_zero.ember`; `src/thin_lower.cpp` lowers `-x` as `x * -1.0`), and a wasm emitter bug that skipped a bounds trap (`runtime_trap_wasm_move_pair_clobber.ember`; `src/thin_emit_wasm.cpp`: a scalar-typed `Move` of a slice's pointer is not a pair copy). **Both need the web modules rebuilt.**
- **Not a bug, avoided:** the sign bit of a NaN stored in a global differs between V8 and the x86 JIT (WebAssembly leaves it open). The generator passes floats stored into globals, arrays and slices through `cn64` and `cn32`.
- **Mutants.** The 22 deliberate emitter faults of `plan_WASM_BACKEND.md` 8.3, run against the fuzzer: found 1 to 10, 12, 14, 17, 20, 21. Not found, and why: 11 (hand-built IR only), 13 (needs a run with a low budget and a native that charges), 15 (a string literal), 16 (a native that writes its buffer), 18 (needs thousands of calls to exhaust the shadow stack), 22 (natives of one shape: the console's), 19 (cannot be seen, the plan says so).
- **Verdict for community carts on the web (J1f's condition):** not yet. What stands: 204,487 programs in the first two-hour run, no difference left after the two repairs. What is missing: a budget-exhaustion run (a cart that loops must stop at the same unit on every back end; mutant 13), the carts' natives and state over ticks (mutants 15, 16, 22; today only `cart_wasm_test.cjs` and the hostile programs of the ARM job cover them), exceptions and GC objects (refused by the emitter, so those carts stay on the interpreter), and 100,000 clean programs with all of that on. Recursive carts stay on the interpreter by design (`refuse_recursion`). Until then community carts keep running on the interpreter in the browser.
- **Web modules rebuilt (2026-12-24, fix round).** The repairs change `src/` and `CMakeLists.txt`, so both web modules were rebuilt and `console/web_module_inputs.txt` re-stamped (wasm `36052d7e`, wasm2js `3f2f37bb`); the float-negation repair changes generated code for every game that negates a float. Checked on the rebuilt modules: `console_abi_test` on both, the web gate in four parts (all exit 0, no `::error`), and `ctest -R '^console_'` on a fresh wasm tree (`console_headless`, `console_abi`, `console_cart_wasm`, `console_warmlings`: 4 of 4). Not re-run here: the QEMU pins and the native Linux console sound pins. When merged with `feat/ci-hygiene`, `tools/ci/ci_coverage_exceptions.txt` needs one line `qemu:re:^diff_fuzz_ ...` (that exception is by name `^backend_conf_`, not by label).

#### Native message screens: what is open (2026-12-24)

The stop screen, the pause screen, the lifecycle handling and the one interface for other messages (`console/native/pocket_message.hpp`) are built and tested end to end (`console/linux/test_messages.sh`). Still open, in `TODO.md` under the same heading: a message for a game that does not start (`@entry`, load errors), the pause screen on focus loss and the settings overlay on MENU long-press (GA-POCKET-06), what the shader system should say when a CPU `@shader` traps, and the three things only a real handheld can show (the sound at a pause, a closed lid, the font at 3.5 inch).
## Scoreboard: "YOUR BEST STAYS" (2026-12-24, branch `feat/scoreboard-best`)

- **Done.** When a lower score than the player's own best was sent, the run-end board says `YOUR BEST STAYS <best>` where it said `POSTED! RANK #n`. The overlay needs no new native and no server change: the server keeps the better score per tag and ranks that entry, so the entry whose rank equals `lb_my_rank()` is the best. It works with any server answer that carries entries and rank. Every overlay copy (v2, v3, the Lantern Wall, Pinball, Romi's Castle and Ridge Run variants), the flat carts and the three Market carts follow; the Market carts are re-signed.
- **Open (known limit).** A player whose best lies outside the returned list (rank 0) still sees `SUBMITTED!`. The answer already has `best_score` and `improved`; handing them to the cart needs a `lb_my_best()` native, client changes (`market_client.hpp`, `cart_market.js`, `console_leaderboard.cpp`) and a web module rebuild, and carts using it would not load on older binaries. **Status:** TODO.



### Endless block worlds (feat/endless-window), open points (2026-12-24)
- [x] The web modules and `console/web_module_inputs.txt` are stale (new natives `at`, `vox_endless`, `vox_ready`, `vox_face` 133 to 136, `@land`, two new core sources): rebuild at landing. `console/examples/endless.ember` loads only on the rebuilt module (`cart_wasm_test` runs every example); `web/console/ide_docs_data.js` is stale (the guide page changed): `node tools/embed_console_docs.cjs`. (done, checked 2026-12-26: Modules rebuilt many times since, last b3ad3b60 on the #137 branch. TODO 992 can be ticked.)
- [x] The graphics side wraps the walk and uploads by pieces (feat/endless-gpu): shaders see endless worlds on the chip (GLSL twin text, plan op 3 per piece, `u_ve`, ready clip), the web host too; chip equals processor at 12 poses, 8 seam directions, a 4,000-block walk, a small-budget walk, after a lost context and a restart; `console/examples/endless.ember` draws with a shader. See `docs/guide/40-console/20-gpu-shaders.md` 5f.
- [x] The web modules must be rebuilt for endless shaders (new exports `_ec_shade_vend`, `_ec_see_glsl_endless`, `ec_vox_info(9)`; `web/console/shader.js` feature-detects them, so the old module still passes `web_shader`): rebuild and re-stamp `console/web_module_inputs.txt` at landing; `web_shader_endless_page` then runs for real (it passes only as 'rebuild due' on the old module). (done, checked 2026-12-26: b3ad3b60; web_shader_endless runs in ci.yml with EMBER_REQUIRE_GL=1. TODO 994 can be ticked.)
- [x] Endless shaders, not done: the far map and horizon, files for changed regions, `vox_mark` drawn by the engine in an endless world (a cart compares `h.x + vox_home(0)` with its own mark), the aim of `vox_see` (off in endless worlds), a cart that asks both `vox_new` and `vox_endless` tested on the chip (the processor path is covered), the handheld's numbers for the example (view 112 at 60 frames; bench folders `endgpu_*`). (double, checked 2026-12-26: Of TODO 995. Horizon (#126), files (#129) and the mixed cart (shader_gl_test.cpp:1950) are done. Left: vox_mark, the aim (console_vox_gpu.cpp:632); guide 20-gpu-shaders.md:166 ends with a stale sentence.)
- [x] The endless example got a face of its own (feat/endless-gpu, round 2): own 16-colour palette (grass, earth, sand, rock, snow, two waters, sun, flowers), grass/earth/sand/rock/snow by height, trees (crowns kept inside the piece), tufts and flowers as crosses, a sea with shallow and deep water, a foam line, moving ripples and a glint, warm light on sunlit faces and cool shade, haze in whole steps toward a pale horizon, a trunk stops you; the shader draws with `vox_see`. Pictures: `worlds/report/gpu_walk.png` and `.gif` (old ones kept as `gpu_walk_old.*`). On the handheld at view 112 the picture costs draw 3.9 ms (worst 10), show 13.0 to 13.7 ms in a sprint: it does not hold the frame back. Open: the player floats over water (no swimming), a tree has no collision except its trunk.
- [x] Endless worlds have no files yet: `vox_base`, `vox_tidy`, `vox_pack` and `vox_unpack` refuse there; the changed pieces are kept in memory only (262,144 changed cells, then older ones are lost and the log says so). Regions kept in files is the next step. (done, checked 2026-12-26: PR #129, console/core/console_vox_region.cpp, vox_region_test; TODO already ticks it.)
- [x] Light is exact only once the window has been fed: after a walk and a drain `vox_endless_test` shows every byte equal to a window made from nothing, but light within 14 blocks of the missing pieces can still gain (`vox_ready` says how far the cells are made, not how far the light is final). A big `vox_box` or `vox_ball` (over 64 cells) relights the whole window over several ticks, and every piece that comes in that time restarts it: carts should build with small boxes in an endless world, or make the big thing in `@land`. (double, checked 2026-12-26: Of TODO 998. A known limit with advice for authors rather than a defect; I saw no later change.)
- [x] Making land never makes a long tick (feat/endless-gpu, round 2): `land_step` makes a piece in stages that stop and go on in the next tick (leave the slot, rule, cells and heights, light in slices, the removal of the old light in slices), a piece is ready only when its light is made, pieces are forgotten one at a time as their slots are needed (no burst), and light that cannot have changed is not visited (a leaving piece's removal 872 visits to 6, a new piece's light 1,355 to 184; the window stays byte equal to a fresh world). Measured on the ANS13 with the new example (rule 0.47 ms, cells 0.08, light 0.41 per piece): land alone in a sprint of 2,845 ticks (2,000 blocks) at 150,000 units a tick: mean 1.0 ms, p99 1.6, worst tick 1.7 to 1.8, none over 2 ms, least ready 101 (before: mean 1.9, p99 15, worst 16.5, 1,001 ticks over 2 ms). In the whole host at view 112 (two runs, cart tick, plan, land, upload): 60 ticks and 60 frames every second after the first 3 (the shader build takes 1.3 s: 4 ticks and 1 frame in the first second), mean tick 1.24 ms, worst tick 2.9 to 3.8, the median second's worst 2.0; the land's own worst call (`LAND worst_step_ms` in the PERF output of `ember_pocket_native`) has a median of 1.6 to 1.7 ms a second and a worst of 2.3 to 2.6 (4 to 7 seconds of 45 above 2 ms). Open: the host's worst tick still reaches 3 to 4 ms now and then; the rule, the cells stage and the first slice of light cannot be cut; the rule and the first slice of light cannot be cut; a unit of the rule costs 3.5 ns and one of the console's own work 7 (a rule's units are charged at half).
- [x] `@land` pieces are asked in nearest-first order only; a cart that wants its own order (towns first) has no hook yet. (double, checked 2026-12-26: Of TODO 1000. Found no hook in the guide or plans; no game asks for it yet.)

## CI hygiene: tests that no job ran, the slow ARM check (2026-12-24, branch `feat/ci-hygiene`)

- [x] `tools/ci/check_ci_coverage.py` (job `ci-coverage`): replays every `ctest` line of `ci.yml` against the test names of a default and a console tree, finds test scripts that no job reaches, checks the groups of `linux-arm64-qemu`; a test in no job needs a reason in `tools/ci/ci_coverage_exceptions.txt`. `tools/ci/test_check_ci_coverage.sh` changes the tree and copies of `ci.yml` and requires the check to go red each time.
- [x] Twelve console ctests and the ANS13 launcher test ran in no job (`blob_store`, `cart_seed`, `linux_save_format`, `pocket_pad`, `pocket_pad_window`, `shader_core`, `shader_core_vox`, `shader_gl`, `pocket_display_gl_cpu`, `web_shader`, `console_run_sticks`, `console_cart_wasm_check`, `tools/ans13/test_launcher.sh`): they run in `linux-console` now. `linux-arm64-qemu` and `linux-arm64-bti` are no longer `continue-on-error` (a job that cannot fail the run counts for nothing).
- [x] `linux-arm64-qemu` took 63 minutes, 57 of them `math_semantics_matrix`: seven machines now, the two slowest ctests in sixths (`MATH_MATRIX_SHARD`, `EMBER_TEST_SHARD`), a compiler cache, and the filter lab suites that `macos-arm64` runs natively left out. `macos-arm64` in two strides, the `wasm` console tests with `-j 3`, the web gate in five parts. Target: every check of a pull request within 25 minutes.
- [x] The number of bundled games is written once, in `console/tests/bundled_games.txt`.
- [x] Comments do not count as running a test (review round): a script name inside a `#` comment of a workflow run block, a shell/python/cmake text, or a `//` or `/* */` comment of a js file no longer makes the script "reached" (this had hidden a stale-exception trap: `oldglibc_stubs.sh` names `test_qemu_oldglibc.sh` in its first comment). `test_check_ci_coverage.sh` plants a comment-only mention (red) and the same name in a command line (green), and checks `strip_comments` directly. Known, not caught (noted, no ci.yml line does this today): `if: false`, `|| true` after a test, test files whose name fits no pattern (`handheld_check.mjs`, `page_check.mjs`), an exception for a name that does not exist. When the fuzzer branch (`backend_conf`-labelled `diff_fuzz_*`) and this one meet, the second one in adds a `qemu:` exception line for those three.
- [x] Look at the first real run of the new jobs (nothing here can be run without GitHub): the times of the seven `linux-arm64-qemu` groups (tune `ctest` of the matrix), whether `web_shader` finds Chromium with WebGL2 on the runner (`EMBER_REQUIRE_GL=1` makes a missing one a failure), whether the three console tests of the `wasm` job share nothing when they run in parallel, the first compiler cache save after a push to master. (done, checked 2026-12-26.)
- [x] `test_qemu_oldglibc.sh` in CI: it needs a Debian buster arm64 sysroot (39 MB on the owner's machine, built with debootstrap from archive.debian.org; its time on a runner is not measured); a weekly workflow that builds and caches it is the way (not done). (double, checked 2026-12-26: Of TODO 884; still open, now cheap: ci.yml:918 makes the pinned old-glibc sysroot and builds the program; the script itself is still in ci_coverage_exceptions.txt.)
- [ ] Tests that stay out of pull request CI, each with its reason in `tools/ci/ci_coverage_exceptions.txt`: `in_context_threads` (excluded since a runner crash in 2026-07; try it on `macos-arm64` and Linux), the two benchmarks, `vst3_soak`, `fp_*`/`hb_*` (their own workflow, branches only), `linux_market_live` (live site), and `ROMI_SWEEP=full` of the Castle hub test (the 80 sweep cells, hours: the closing ritual).
- [x] The Undercroft walk layer (`ROMI_UC=walk node console/tests/romis_castle_undercroft_test.cjs . web/console/ember_console.js`, 3 minutes) fails 3 checks on today's master tree (the bot's way home to the Wine Cellar); the default run leaves it out, so no job shows it. Repair the bot or the way, then put `ROMI_UC=all` into the `undercroft` run of `console-romis-castle`. (done, checked 2026-12-26: Repaired on fix/undercroft-walk-calm (#132); ci.yml:378 runs undercroft:walk. TODO 1004 can be ticked.)

## Handheld Export Built: the ArkOS Folder, "Export for handheld" and How the Program Reaches the Site (2026-12-24, branch `feat/handheld-export`)

What is in (not pushed; nothing of it has run on a handheld yet):

1. **`tools/package_arkos.sh`** writes the installable ArkOS folder (`--out DIR` for the ports folder of a card, `--zip FILE`): `Ember Pocket.sh` (its own launch script, `tools/arkos/`), `emberpocket/` with the program, the README for people who never used Ports, the games and their pictures from `console/carts`, `images/ember_pocket.png` and the entry in `gamelist.xml`. On an existing install it is the update: saves (`saves/`, every `*.sav` and `*.epsav`), `ember.conf`, the player's own games and the other entries of the gamelist stay; a broken gamelist stops it; a program that is not an AArch64 ELF, is cut, or needs a glibc above 2.28 is refused. `tools/arkos/test_arkos.sh` (40 checks: the launcher with a stub program, the EmuELEC hand-over, the update with planted saves and a foreign entry, the refusals, the zip).
2. **The program on the site.** `tools/make_oldglibc_sysroot.sh` makes the glibc 2.28 sysroot from the archived Debian packages, each checked against a SHA-256 pinned in the script (same file list as the sysroot of 2026-12-20). `tools/build_handheld_runtime.sh` builds `ember_pocket_native` with it, checks the ELF (AArch64, glibc at most 2.28, no libstdc++, the allowed libraries) and writes `ember_pocket_arkos` and `runtime.json` (size, SHA-256, version, commit). `release.yml` builds both on a tag and puts them into the release under these names. The site build (`tools/build_pages_site.sh`, and `pages.yml`) runs `tools/stage_handheld.sh`: it writes `handheld/kit.json` (the launchers, README, helper files, the shared picture) and fetches the two files from the LATEST release, copies them only when size, SHA-256 and ELF header match, and otherwise leaves them out with a warning (the deploy never fails for this; `EMBER_HANDHELD_REQUIRE=1` makes it fail). They are copied after staging: not in the content hash, not in the service worker's precache. Until a release carries them, the page says the export is not available yet. A tagged program can be older than the language the page compiles: the export carries the source, and a game that uses a newer feature runs on the handheld only after the next tag.
3. **"Export for handheld"** (Share menu, `web/console/handheld_export.js`): a list of games to tick (the game on screen first), a choice between everything and only games, then one zip made in the browser (deflate where `CompressionStream` exists, stored otherwise): at the top of the card's games partition `ports/Ember Pocket.sh` (ArkOS), `ports_scripts/Ember Pocket.sh` (the EmuELEC launcher of the ANS13 work, which stops and restarts EmulationStation), `ports/emberpocket/` with the program, helper files, README, notices, `scripts/<game>.ember` and `.bmp` (the frame of the running game, 24 x 24, else the shared picture) and an empty `saves/`. The ArkOS entry hands over to the EmuELEC one when EmulationStation's config folder exists. No `gamelist.xml` (it would replace the card's whole Ports list; a scraper-named picture sits in `ports/images/`), no save, no `ember.conf`: a second export unpacked over the first adds games and keeps every save; "only games" writes nothing but games. The page downloads the program on use and refuses it unless its size, its SHA-256 (`crypto.subtle`) and its AArch64 ELF header match `runtime.json`; a web page where the file should be, a cut file, a flipped byte and a missing digest each give their own plain text.
4. **Tests.** `console/tests/handheld_export_test.cjs` (in `tools/check_console_web.sh`, full gate, and in the `handheld-export` job): zip read by `unzip` and python, layout, modes, second export over a planted card, games only, names, damaged / cut / HTML / x86 / wrong manifest, hostile kit paths, the launcher of the unpacked zip with a stub program. `tools/arkos/test_arkos.sh` and `tools/ans13/test_launcher.sh` (not run by any job before) run in the new `handheld-export` job of `ci.yml`, which also makes the sysroot, builds the program, packages the ArkOS zip and runs `tools/arkos/test_export_qemu.sh`: the page's own export of two games, a second export of a third over a planted save, then the program of the card under `qemu-aarch64` (headless on each game, the menu with three games) and the ArkOS launcher with the real SDL 2.0.9 (dummy drivers). `tools/page_check/handheld_check.mjs` drives the real page in Chromium (dialog, picture, damaged program, no program) and runs in the same job. The job runs in a `debian:bookworm` container: the old-glibc toolchain was written and run against Debian 12's cross compiler (gcc 12.2), which `ubuntu-latest` (gcc 13) is not; `release.yml` builds the program in the same container. Neither job has run on a runner yet. The stand-in libraries moved to `console/linux/oldglibc_stubs.sh`, shared with `test_qemu_oldglibc.sh`.
5. **Left.** (a) A real card of each kind: ArkOS (R36S, RG36) and EmuELEC (ANS13): unpack the zip, open Ports, play, save, export again; whether the ES of each system shows the picture without a gamelist entry (the fallback is "Update gamelists"). (b) A tag, so that the release carries the program and the site gets it. (c) Installed Market games are not in the list; a ready-made game keeps its id (so its saves and menu entry are the ones of the packaged cards) and its own picture from `console/carts`. (d) Handheld PCs and desktops (the x86-64 step) is untouched. (e) `test_qemu_oldglibc.sh` itself is still not in CI.
6. **Differences from the plan above (section "Export a Game for Linux Handhelds", for the owner to decide).** (a) One launcher menu, not one Ports entry per game: the zip carries the Ember Pocket entry and the chosen games appear in its menu; a single game does not start straight into itself. (b) The program is not kept in the browser for offline use: it is fetched on every export (the HTTP cache revalidates), about 11 MB. (c) The size is told in the dialog before the download. (d) No gamelist entry and no screenshot picture in the zip, because a `gamelist.xml` would replace the card's whole Ports list; the entry is the `.sh` file. (e) A game that needs a newer program than the one on the site is not detected.

## Calm: Colour Flicker (user-requested 2026-12-22, built 2026-12-24)

Calm limited fast changes of brightness, but a cart that alternated a red and a green screen of the same light every frame still flipped the whole screen. Calm now also limits fast reversals of colour over a large part of the screen, saturated red first, on the web and natively with the same result.

- Design, the WCAG 2.1 and 2.2 numbers it follows, how the area (1/8 of the screen) was chosen and where it is weak, the paths it covers and does not: `docs/planning/plan_CALM_COLOUR.md`.
- Built: the guard in `render.js` and `display_core.cpp`, the clock of cart frames from both loops, vectors, tests, the guide text, `tools/calm/flash_scan.cjs`.
- Fix round (2026-12-24): the native flat presenter (no GL, `--display off`) paints the model's last allowed picture (`ScreenModel::shown_fb`), tested through the real binary in `console/linux/test_display_gl.sh`.
- Open: (colour cycles of three or more colours: closed 2026-12-25, see "Small Fixes" at the end), the device cost (PERF run), palette swings faster than the fade, small patches, a longer scan of each cart.

## Leaderboard Moderation Reaches Every Board (found 2026-12-22, fixed 2026-12-24)

`DELETE /api/v1/admin/leaderboards/:slug/:tag[?board=name]` removes a player from one board, or from every board of the cart and the old single list, on the Pages function (KV list by prefix, 15 keys a call, `truncated` and `next_after`) and in `server.cjs` (`removeEntry`). Admin only, with CSRF and an audit line. Open: a removed player can post again (no ban list).

## Joined Work Queue: CI Hygiene, Handheld Export, Calm and Moderation (2026-12-24, `feat/todos-joined`)

Three finished and reviewed branches joined on top of `feat/arm2-generator`, in this order: `feat/ci-hygiene`, `feat/handheld-export`, `feat/calm-and-moderation`. Where the sides met: `ci.yml` kept every job of both (`hostile-programs`, `linux-x64`, the seven ARM groups, `ci-coverage`, `handheld-export`, the five-part web gate); the `linux-console` ctest list holds both sides' names (`handheld_scores`, `pocket_overlap`, and the blob/cart/shader names); leaderboard moderation kept the stricter rules of both (a lower score never replaces a higher one of the same name; removal by tag in any case or by id, 400 on a bad `board` or `after`, every board of the cart across KV pages, the old single list too); `removeEntry` returns `{ removed, boards }` now, so the older audit test reads `.removed`. The coverage check gained `qemu:re:^diff_fuzz_` (those tests carry the label `backend_conf` and run in the backend-conf job), and its self-test now removes `shader_core_vox` from the linux-console list (linux-x64 runs most other tests, so removing `blob_store` no longer turned the check red). `ide_docs_data.js` was regenerated after the merge; the web modules did not need a rebuild (the input hashes equal the stamp).

## The Far Map: A Horizon For Endless Worlds (2026-12-24, `feat/far-map`)

Done: a far map of 256 x 256 cells of 4 x 4 blocks round the player (about 480 blocks of view), filled nearest first by a `@far` rule with its own per-tick budget, resumable; `far(h, block)` native; `vox_see` returns the far map's hit past the ready near blocks (`h.land`); real land wins where a piece is whole; the near/far seam is sprinkled; native and web upload; example `endless.ember` with snowy ranges, coasts, forests as texture, haze steps and a tower landmark every few hundred blocks. A world with no `@far` is unchanged (pinned shaders byte for byte).

Open (queued, also in TODO.md):
- Web modules in the repository must be rebuilt and `console/web_module_inputs.txt` re-stamped (the far map changed the core and the web host).
- Player-made changes under a far cell: DONE for what the player builds (a far cell that is filled again takes the highest block the player kept in its piece when that is higher than the rule); NOT done for blocks the player takes away (a dug hole is not shown on the horizon) and for edits lost when the store is full. It would need the far map to run the land rule with the stored edits laid over it for such a piece (a tick's worth of work for every stored piece in view).
- The dip of 3 to 4 pictures in one second of a sprint (56 to 58 instead of 60): found to depend on the place, not on an event (open water in view costs about 1.3 ms more a frame; no ladder change, no pace change, no save); to be reduced only by a cheaper far water look.
- The guide's web copy was already over its `MAX_BYTES` budget before this work (361,692 bytes against 352,256); the far pages add about 4 KB. The budget needs a decision.
- A separate far pass (pass B, near and far in two draws) was built and measured on the handheld; it was slower than the far walk inside the engine's pass (draw 5.2 ms against 4.6 ms in the sprint) and was dropped; its picture on the handheld was not confirmed equal to pass A's, so it is not a proven alternative.

## The Picture Of The Tick Before (2026-12-25, `feat/shader-last-picture`)

A shader reads the picture shown at the end of the tick before with `before(x, y)` (colour) and `before_light(x, y)` (light), so a glow that lingers, ripples and fire need no `cls`, no 8-call trick and no grid. Built in the core, the native and web chips and the processor; the first tick reads nothing (0 at light 0); the game cannot read it. See `docs/planning/plan_GPU_SHADERS.md` 10.11 and the guide, GPU Shaders 5g. Still to do: rebuild the web modules, handheld numbers, the filled grid (10.5), native lost-context recovery, J6, J7.
## Regions For Endless Block Worlds (2026-12-25, `feat/region-files`, not pushed)

Step 12 (first half) of the block-world plan: an endless world remembers what the player built, across sessions and at any distance.

**What an author writes.** Nothing. A cart that calls `vox_endless(seed)` is remembered. `vox_saved()` is 0 when everything is stored (bit 1 changes are waiting or being written, 2 the store is full or refuses, 4 a stored region is damaged and left alone, 8 changes could not be kept). `vox_world(id)` before `vox_endless` names the world (default: the seed); `vox_world_erase(id)` forgets one. Listing the worlds is the cart's job.

**The file.** One region (32 x 32 pieces) is one record under (world, rx, rz), in two copies "a" and "b" with a counter and a check sum: the core writes the payload `"ER" 1, world, rx, rz, then for each piece with changes: piece number delta, runs of (gap, block, length) over the 14 bit cell number, a far mask`; the host stores the opaque bytes (native: `<stem>.epr<world>_<rx>_<rz><a|b>` files via tmp, fsync, rename, header "EPR1" 40 bytes; web: IndexedDB records). The older copy is overwritten; a region whose copies exist but none is valid is never overwritten. The core validates a file in one pass (key, ranges, ascending order, exact end, 2 MiB) before it keeps anything.

**Proofs (each with a control that must fail).** `vox_region` (34 checks): hostile files (30,000 fuzzed), tower and pit at home and 100 million blocks out after 5,000 blocks of walking and a restart, a walk of ten minutes writes nothing, at most one write in 30 s, a damaged copy falls back, a region damaged in both copies is never overwritten, a full store loses nothing and says so, a memory cap, worlds side by side with erase, the native bytes pinned as `console/tests/fixtures/region_tower.bin`. `vox_region_kill`: 200 kills of a saving child (SIGKILL by the clock and inside the store's write: before the temp file, half, whole, after rename), about half while a save was under way; the single-copy control is caught. `console_region_store` (node, web module): records, the module writes byte for byte what the native core wrote, loading the native file gives the native world hash, 200 cuts of the store between its steps, a half written single record is caught.

**Open.**
- The web modules in the repository and `console/web_module_inputs.txt` are not rebuilt (rule: not in this branch); `web/console/app.js` feature-detects `_ec_reg_pull`.
- Creatures, crates and crops: design only (`docs/planning/design_SLEEPING_THINGS.md`).
- `vox_base`, `vox_tidy`, `vox_pack`, `vox_unpack` still refuse in an endless world (they are for worlds from `vox_new`).

Round 2 (2026-12-25) of the regions: the real page is tested in Chromium (`tools/page_check/regions_check.mjs`; the controls are the leave events removed, and two tabs without the lock). Findings that changed the design: a browser drops an IndexedDB transaction started in `pagehide` at a reload (the records stayed as they were), so each region write goes into a localStorage journal first and is taken from it by the next read; two tabs with one world would overwrite each other (the second tab's region is not the newest), so a Web Lock per world makes one window the writer and the other is told (core status 4); a browser without IndexedDB is told (status 5). The periodic save is read in slices; the far map's hurry budget is twice, not four times, the normal one.

## Cairnlight View Distance (2026-12-25, `feat/cairnlight-view`)

What the player sees: the options screen has the row VIEW DISTANCE with 40, 80 and 112 BLOCKS (default 80, remembered in the save; slot 7 holds 100 + blocks, old saves read as before: the old NEAR becomes 40, NORMAL and the unknown 80, FARTHEST 80). Without a graphics chip the row stays and the hint line says "NO GRAPHICS CHIP: SEES 20 HERE". The shader's reach is a global read at run time, so switching builds no new program and nothing is saved or compiled at the switch.

What follows the view: the haze (a fixed start at 24.8 blocks and three whole steps up to the reach at 80 and 112; at 40 the old formula, picture byte for byte as before), creatures and sprites (the core's sprite reach goes from 64 to 128 blocks: `vox_look` dist), lamps, the marked block and the title picture (they draw inside the same pass). Underwater the reach stays 14 at every setting.

Measured on the ANS13 (dig tour, 3 jobs per folder, two orders, by day, dusk and night, `EMBER_JIT_LEVEL=2`): after the load second every second is 60 pictures; the draw cost is 5.8 to 6.4 ms at all three distances. The one second of 45 to 49 pictures per run is the island loading (the bench cart starts in the small isle and picks the island).

Slow ticks: the island generator's last passes and the relight change nearly every world row; the chip's three world copies (8 MB each) go up at 512 KB a picture; `gpu()` now answers 2 until each copy has been complete once (`ec_vox_info(11)`). Not spread out.

Open (also in TODO.md): rebuild and re-stamp the web modules; a far sprite end to end test; the first start's shader compile (2.4 s on the handheld, once per game or console update).

## More Scoreboards: Ember Pong Live, Glasskey Hall, and the Three Left Out (2026-12-25, `feat/more-scoreboards`)

Plan and reasons: `docs/planning/plan_MORE_SCOREBOARDS.md`. This section supersedes what "Global Scoreboards for Every Game" says about
Ember Pong shipping dark.

- **Ember Pong is live** (`EP_PAR_MEASURED` 1). A won 1P match scores 1000 / 2000 / 3000 for SPARK / FLAME / INFERNO + 150 per point the AI
  did not score + 5 per second under the tier's par, with the speed term capped at `EP_SPEED_CAP` 995 in `lb_match_points`
  (so the bonus alone never lifts a win over the next tier's base, for any real player). Best possible: 3000 + 1050 + 995 = 5045. The
  pars are the plain P75 of the practiced simulated wins (rule C in `pars.json`; `PONG_WINS=72 node console/tests/scoreboards/pars/calibrate.cjs
  <root> <module.js> ember_pong`): 72 wins per tier from 72, 139 and 262 seeds. SPARK P50 79, P75 97, fastest 36; FLAME P50 415, P75 538,
  fastest 191; INFERNO P50 423, P75 529, fastest 218; pars `LB_TIME_PAR_SECS = [100, 540, 530]` (P75 rounded up to 5 s). 57, 54 and 54 of the 72
  wins earn a speed bonus; 0, 19 and 18 are held to the cap. The median practiced win scores 2050, 3060 and 3760. FLAME's par is above INFERNO's
  because the model wins both in about the same time; whether people do is not known (the check on real players is still open). The
  spec has a control for the cap, one for each pin (par and cap off by a step) and the gate-off case.
- **Glasskey Hall** has four boards, one per song (`main` = song 1, `song2`, `song3`, `song4`); the number is the song's score at its clear
  (the perfect-timing bot scores 13,950 / 29,900 / 36,550 / 46,900); a fall posts nothing. Title SELECT opens the board in browse mode, SELECT on a
  cleared song's card opens the initials entry. Overlay: the shared one with each colour 15 turned into 14 (Romi keeps 15).
- **ROOM 404 and Cairnlight: no board**, with reasons in the plan.
- **Tidewatch and Mosskeep stay dark**: there are no campaign bots, so no honest par.
- The web modules were not rebuilt on this branch; both carts changed, so the rebuild is due. No Market cart changed (no signing due).
- **The server refuses a score above the best possible run of a board** (`BOARD_MAX_SCORE`, both server implementations; before this it refused only scores outside the 2,000,000,000 range). Ember Pong `main` 5045; Glasskey Hall 13,950, 29,900, 36,550, 46,900. Other boards have no row yet. Not deployed by this branch.

## Clear Water in Ember Pocket: LAGOON, the River and the Moat (2026-12-25, branch `feat/clear-water`)

Done: the wish of 2026-12-23 (see "Game Art and Water") is built. LAGOON is an example (`console/examples/shaders/lagoon.ember`, written with `noise`, `layers`, `smoothstep` and a loop with a way out) with a guide section (GPU Shaders, section 6) that builds it in six steps, each a program of its own in `console/examples/shaders/lagoon/` with a picture: depth decides the colour, two waves that bend each other, foam in flat steps, light on the shallow ground, the ground seen bent through the waves, glints on the crests. The river of LANTERN CROSS and the moat of ROMI'S CASTLE use the same ideas in their own palettes (the Castle had no shader; the moat is a 112 x 24 shader drawn in room G0 only, behind every tile, thorn, mote and Romi, never returning colour 15).

Calls made: the river keeps the cart's palette (no palette change); floating logs and turtles throw a shadow and a bow wave, a dived turtle is a dark shape with a ring under the surface, so what floats, what sinks and where the bank is read at least as clearly as before. The guide's web copy budget went from 368 KB to 376 KB for the six steps. The Castle bundle bound went from 360,000 to 364,000 bytes. `shader_gl_test` plays both games (A and START every 16th tick, 600 ticks) and compares chip and processor; `shader_pins.txt` pins the Castle's shader too.

Numbers (ANS13, JIT level 2): LAGOON 61 pictures a second, 3.4 ms of drawing, 0.21 ms of game tick. The river: 61 a second before and after, drawing 4.0 and 3.9 ms. The moat (it returns a colour for every pixel; a first version that left pixels as they were cost 6 ms a frame): ticks 60 a second before and after; display frames 121 a second before (no shader in the frame) and 61 after, drawing 1.3 and 4.1 ms (room G0 only); 8 copies of it still hold 61. In Calm mode (the readback path) the river and the moat hold 60, LAGOON shows 56 (draw 14.5 ms). Processor, on the test PC: LAGOON 36 ms, river 5.7 ms, moat 1.3 ms a picture. A shader costs about 0.8 s of one-off compiling at start.

Open (also in TODO.md): LAGOON in Calm mode; the processor's picture timed on the handheld; rebuild the web modules and re-stamp `console/web_module_inputs.txt`; a look by the owner; water in G2's well and the Undercroft.


### Update 2026-12-25 (later): the moat is shallow

The coordinator's rule, "a picture must tell the truth about the rules": the first moat stood up to the rim, so a player would ask whether they drown. It is now one tile deep (screen y 128 to the floor at 136): Romi wades, Romi's feet and shins are behind the surface line (a second shader, the veil, reads the picture with `pget` and hands it back a little bent and darker; a line of foam crosses everything), the thorns and the star stand in the water as visible as before, rings show at each step and at a landing (a few pixels, from the state the game already has, no new global), and the wall above stays dry with a tide line high on it (y 116) for the moat that was once full. No change to how Romi moves; the dash and the wings read fine over the veil, so the fallback (a dry pit with a stream) was not needed. The Castle's bundle bound is 366,000 bytes. origin/master was merged (Cairnlight's view distance, the scoreboards); the guide's budget is 400 KB, as the region-files branch asks. Handheld: with Romi wading the display holds 60 or 61 a second, ticks 0.63 ms, drawing 6.7 ms (max 13.7). Not measured: this version in Calm mode on the handheld.

## Small Fixes: the Undercroft Walk, Calm Cycles, LAGOON in Calm (2026-12-25, branch `fix/undercroft-walk-calm`, not pushed)

### The Undercroft walk test

`ROMI_UC=walk node console/tests/romis_castle_undercroft_test.cjs` had three red checks (back in the Wine Cellar, down the gap, up the stairs) and no job ran that part. The test was wrong, not the game. Since `2846db24` the Wine Cellar's Rattlepot sleeps while Romi stands at the arch (x >= 120). The walk starts at x 133 and its first leg is one long flutter leap from the east floor to the west door. Before that commit the pot was awake from tick 0 and had hopped to the lip of the gap by the time the bot left; now it wakes when the bot passes x 120 and is mid-hop under the leap. It hit the bot, the bot fell into the gap to the Cellar Stair, climbed back, and did the same three times until one heart was left; the next death put it back in the Moat Garden. A player meets the same pot as an ordinary foe (a bolt kills it, the arch is safe, the room has no trap: the pocket under the Cellar Stair's ceiling gap leaves by a jump or DOWN+A). Repair: the walk part starts in the emptied room (`tpClear`); the pot's own rules stay in the `pot` check. Result: the old numbers come back (8 of 8 checks, 50 s). Not changed: the bot still needs about 28,000 ticks and ends the stair leg on one heart (the Candlesnails' windows leave it no leap; the same figure as at `b9077510`, before the pot rule) - a weakness of the bot, not of the room.

Coverage: every other Castle test and every part of it (hub a..o and s0..s5, edges a..d, foes, glide, still, late, stone a..d, keys, door, exits, polish, music, roof, throne, walk) is in a CI job (`console-romis-castle`); the undercroft's `walk` part was the only one left out of every job. It is now `undercroft:walk` in group seven (the test reads `ROMI_HUB_PART`). Times on the test PC (one core each, run together): walk 229 s, roof 94 s, undercroft (rooms, pot, hatch, boss) 30 s, undercroft walk 50 s, throne 34 s. `tools/ci/check_ci_coverage.py` with the two configured trees (`-DEMBER_BUILD_VST3=OFF`, and with `-DEMBER_BUILD_LINUX_CONSOLE=ON`, `node` on the path when cmake runs): 0 problems. The web gate runs core, stone, edges, door, keys and music; the rest stays in CI only (the gate is at its limit).

### Calm: cycles of three or more colours

Measured first: no bundled cart or example reaches the old limit with a cycle of three or more colours (`tools/calm/cycle_scan.cjs`; the largest count of large reversing pictures a second is the same with 2, 3, 4, 8 or 16 remembered colours for every cart). The guard still had a hole for slow-turning cycles (a 16-step ramp sawtooth changes the screen 33 times a second and reverses 3.75 times), so each cell now remembers its last 8 anchors and a move back to one of them counts as a reversal: the same budgets, the same area, one rule on the web (`createColourGuard`), natively (`ColourGuard`) and on the shader paths (they call the same guard on the read-back picture). Ten bundled games, 600 frames each, show 0 pictures differently before and after (pictures in the work log folder `calm_cycles_pics`: cart, before, after); the two test carts differ as meant. Plan section 7 has the numbers; the web modules do not need a rebuild (input hashes unchanged). Open: the cost on the handheld (a moved cell is compared with up to 8 anchors), shader frames driven by a test on a real GPU.

### LAGOON in Calm: where the 56 pictures a second go (measured on the handheld, not fixed)

Measured through `ans13_bench.sh`, LAGOON, JIT level 2, 1500 ticks, `EMBER_POCKET_CALM` 0 and 1: Calm off 60.7 pictures a second (drawing 3.5 ms); Calm on 56.7 (drawing 14.4 ms; a second run of a build from this branch: 57.7). `EMBER_DRAW_TRACE=1` (the Calm branch of the shader frame now reports its parts) says where one Calm frame goes: submitting the shader 1.9 to 2.4 ms, the read-back that waits for the GPU 11.1 ms (the shader itself), the model (guard, limiter, submitting the display passes) 0.7 to 0.8 ms, then the display passes and the swap about 3 ms; together about 17.3 ms against 16.7. Without Calm the frame is fused (the display draws the shader in its first pass) and the CPU work of one frame overlaps the GPU work of the one before; with Calm the picture must be on the CPU before the display may draw it (its gain and the hold decision come from the picture), so the chain is serial. Tried and measured: reading back only the colours when the frame has no light plane (one ReadPixels less): no change (57.7), left out; `EMBER_SHADER_NOHALO=1` (no halo passes, which changes the look): 58.4, so the halo's 0.9 ms alone does not do it. Not small: 60 in Calm needs about 0.7 ms back a frame, and the only change that gives it for every shader cart is to take the read-back off the critical path (read the picture of frame N after frame N+1 is submitted; the limiter's gain and the guard's hold then act one frame late for shader pictures, or the display is delayed one frame in Calm: a decision for the owner), or to do the guard's cell sums and the mean light on the GPU. A cart whose shader costs less (the river, the moat: 60 in Calm) is not affected.

Handheld numbers for `before()` (ANS13, 2026-12-25, `last_1`, jit level 2, pace on, 27 s each): glow_trail, ripples (now the test cart `last_ripples`) and fire each hold 60 pictures a second (min 60); the chip draws a picture in 6.5, 5.9 and 6.0 ms (median draw_ms), against 4.0 ms for the same lamp with no `before` (the cost of the picture kept each tick and the unfused pass); tick 0.25 ms.

## Cairnlight Look: Sun-Map Shadows, Far Textures, Deeper Shading (2026-12-25, branch `feat/cairnlight-look`, not pushed)

Joined `feat/vox-sun-map` into `feat/cairnlight-look`. `gpu.ember` calls `vox_sun` every tick (the light stays in one upright plane, so the map's lines never turn; the map is swept again, 16 ticks a sweep, while the sun's height changes) and reads `vox_sunlit(h)` in place of the eight sample points (`gl_sun_ray` is gone). Block pictures reach out to the horizon (`vox_skin`), the shade is deeper, loam, sand and turf are calmer. The cart's GLSL is 59,696 bytes of the 64 KB allowed; the shader pin and the level-0 record are renewed.

Handheld (ANS13, level 2, `ans13_bench.sh`): the land picture (mean / worst of 16 views, ms) is 10.64 / 12.66 today, 11.35 / 13.27 with the new pictures and shading alone, 10.28 / 11.99 joined. Tours of 70 s (day 80 and 112, dusk 80, night 80, reeds, forest 112, dig by day, dusk and night at 80 and 112) hold 60.1 to 60.4 pictures a second; a forest tour at 112 once gave 56.9 and a night dig at 112 once gave 59.8, neither came back in two repeats each (60.1 to 60.4, joined and base side by side).

Every tour has one slow second (a 30 ms tick, 44 to 46 pictures) about 10 seconds after the start, with the cart as it was today and with the display ladder switched off, so it is not from this work: cause not found.

## Cairnlight Look: The Review (2026-12-25, branch `feat/cairnlight-look`, not pushed)

Review of the joined look by pictures first (stills at 16 new places and hours, walks, the clock running with a still camera, digging and building, the real game with its HUD, creatures and the marked block), then the code. The chip drew the processor's picture in every colour of every picture of the land compared (about 60 million pixels; one light level differs in about one pixel of a million, as it does with the cart of before). One difference is older than this work and stays: in the small world's real game (hand and HUD on, at its start) five or six single pixels of a picture, on the edges of blocks, have another colour on the chip than on the processor, the same pixels with the cart of before.

Three repairs in `console/carts/cairnlight/gpu.ember`:

- **Shadow edges went there and back.** `vox_sun` was given `sx * 1000` and `sx * 420`, each rounded by itself, so the plane of the light swung by a thousandth from sweep to sweep: with a still camera in mid-morning 42 % of the edge pixels that changed at a sweep changed back at the next (3,358 of 7,980 pixel steps in 125 sweeps). Now x and z are the whole numbers 1000 and 420 and the height alone moves: 30 of 1,545.
- **The evening gold changed a whole plain in one tick.** Its line was a hard height (`gl_glow * 50 > 62 - h.y`), so a flat meadow (28 % of the picture) went from green to olive in one tick and back 17 seconds later, and the same at dawn. The line now fades in over four blocks of height by the ordered dither.
- **The long shadows faded just when they were longest.** The low sun gives the ground little, so on grass the shade had 79 % of the sun's light 33 seconds before sunset, 85 % at 23 seconds, 92 % at 17 and 96 % at 10 (by day 65 %). The shade is now deepened with the glow (up to three tenths, smoothly with the shadow's soft edge): 57 %, 61 %, 65 % and 73 % at the same moments.

Measured: by day the ground in shade has 65 % of the light of the ground in the sun (72 % before this work); the share of the island's open ground in the sun is 92 % three minutes before sunset, 78 % at 45 degrees, 57 % a minute before sunset and 53 % from then on (the shadows are never longer than two and a half times what throws them, so no valley lies wholly in the shade). Walks, by pixels that go A, B, A in three pictures one tick apart (colour, and light by more than 12 of 100; before against now): over the meadow in the gold 0.42 + 0.00 % against 0.20 + 0.19 %; through the forest by moonlight 4.9 + 0.0 against 2.8 + 1.0; past the hut's lamps 0.57 + 0.00 against 0.38 + 0.18; at the cairn at noon 0.62 + 0.01 against 0.58 + 0.05; four walks over the meadow while the gold comes and goes 1.6 to 1.8 against 0.9 to 1.3 in sum (the dither of the gold line does not crawl: 0.47 % with it, 0.45 % with the hard line). Two walks blink more than before: along the fen's bank at dawn 0.24 + 0.09 against 0.71 + 0.14 (the bank beside the player was one flat brown and now has its texture, whose grains pass), and the far teeth at dusk 0.08 against 0.10. On sand the shade has 61 to 66 % of the sun's light by day and 57, 61, 65, 75 and 88 % in the last 33, 23, 17, 10 and 5 seconds before sunset (before this work 65 to 73 % by day and 83 to 97 % in the evening).

On the handheld (ANS13, 70 seconds a tour, two carts in one job, so both meet the same heat): forest at view 112 60.3, 60.3, 60.4, 60.3 and 60.4 pictures a second with the repaired cart (the joined cart 60.1 and 60.3, the cart of before 60.2, 60.4 and 60.3), digging at night at view 112 60.3 (joined 60.3), the tour at dusk at view 80 60.4 (joined 60.3); drawing takes 5.7 to 7.1 ms a picture with any of them. After second 12 of such a run every second has 59 to 61 pictures. Two things are as they were before this work. The bench cart's start costs four seconds under 59 in every cart (two while the programs are made, 43 to 46 and 55 to 57 where loading turns to play). And about one forest run in six is slow as a whole, with every cart: of 18 runs at view 112 on this day one of six with the cart of before (57.1, 33 seconds under 59), one of six with the joined cart and one of six with the repaired cart (56.7, 20 seconds under 59; the cart's work was the same and each unit of it took twice as long, so the handheld, not the picture). Until its cause is found, "no second under 59" holds in five runs of six, as before this work.

Open after the review: the web modules are due; the gold itself (stone and brick turn sandy) and the deeper evening shade are the owner's to judge; the hue of the shade still changes at a hard half (a soft edge has a line of the cooler colour); at the tick the sun sets, faces lit by the sun and not by the moon change their shade hue at once (a few hundred pixels, at the darkest moment); plants beyond 9 blocks are solid boxes.

## Grids A Shader Fills (2026-12-25)

A shader fills a grid of up to 1024 x 1024 numbers (`@grid(w, h) @shader fn name(x: i64, y: i64) -> i64`, `fill(name)` in the tick) that other shaders and the next tick read as `name[x, y]`; inside its own function the grid is what it held before this fill, so water, sand and heat need no second copy. All fills of a tick run first. Built in the core, the processor, both chips and both hosts; examples `pond` (waves in two grids) and `sand`; guide GPU Shaders 5h, `docs/planning/plan_GPU_SHADERS.md` 10.12. One 32-bit cell per grid; sides 1..1024, 4 grids, 4 MB, 8 fills a tick. Still to do: rebuild the web modules, vector cells, native lost-context recovery, J6, J7.

Handheld numbers for grids (ANS13, 2026-12-25, `grid_1`, jit level 2, pace on, 30 s each): a plain picture shader as control, `grid_water` (two 40 x 36 grids), `pond` (two 160 x 144 grids), `sand` (one 160 x 144 grid) and `grid_big` (one 1024 x 1024 grid filled every tick) each hold 61 pictures a second (min 60) on the chip; tick 0.21 to 0.27 ms (median); the pictures were looked at (SHADER_FRAME histograms show the real picture).

## A Lost Context, Array Reads, NaN (2026-12-25)

The native program gets a new graphics context back after a loss (programs, grids, the picture before and the block world are sent again; the processor draws meanwhile), a plain array read outside the array is 0 on the processor as on the chip, and a NaN cast to a whole number is the lowest whole number on both (measured on Mesa and on the handheld's Mali). See `docs/planning/plan_GPU_SHADERS.md` 10.13. Still to do: rebuild the web modules; see a real driver reset.
Handheld numbers for the new pond (ANS13, 2026-12-25, `grid_2`, jit level 2, pace on, 30 s): the control shader and `pond` (two 160 x 144 grids) each hold 61 pictures a second (min 60); tick 0.27 and 0.32 ms (median).
Review of the grids and of the lost context (2026-12-25, `review/shader-grids`, with `feat/shader-lost-context` merged in): repairs with tests (arrays read by a grid's shader on both chips, the pause screen keeps the grids, a second `@grid` line refused, fills made also when the web's run time limit leaves a picture out or turns the chip path off, a fresh web module starts from empty grids, the native host's program check before the fills after a cart switch, an array read outside its bounds is 0 only while a pixel is worked out so the game keeps the language's check, a second lost context in one cart leaves its shaders to the processor). Still open, listed at the end of `TODO.md`: the fill limit counted by tick, one work limit for fills and calls, the processor's budget for fills, textures freed when a cart has no grids, the reset notification and a real driver reset, small leftovers and messages.
## Loading at level 2 no slower than level 0 (2026-12-25, branch `feat/jit-load-time`)

**Where the time was.** Measured on the ANS13 with `EMBER_LOAD_TIMING=1` (new: one `LOADTIME` line per load on stderr, per phase `ms/calls`; off by default, one cached flag when off; `src/load_timing.hpp`). The guess in the plan was only half right. The emitter's own tables were the cost, at every level: every `unordered_map` keyed by a VReg (`vregs`, the homes, `uses_`, the counters of `plan_frame` and `plan_temp_regs`) and the per-block maps of `regs`/`consts` (a new map for each block). Level 2 added about 210 ms on Cairnlight over level 0 (counts +47, `plan_temp_regs` +163, finish +12, mapping +25, less 46 ms of body for the smaller code).

**What was done.** The code that comes out is byte for byte the same: digests of all 27 carts at levels 0, 1 and 2, arm64 and x64, equal to before (host, and the ARM-compiled `jit_level_test` under QEMU for Cairnlight, Steamworks and Mosskeep at levels 0 and 2); level 0 equals `jit_level0_golden.txt` (`jit_level_test`: 529 checks; 2 carts have a source newer than their golden line and are skipped, as before).
- `VTab` in `src/thin_emit_arm64.cpp`: a table keyed by VReg that is a pooled array (one per thread and table, emptied by a stamp, no allocation per function) and falls back to a hash table for numbers far out, so hostile IR costs what it did. Tests `emit_arm64_test` 40c6 (far-apart numbers give the same code) and 40c7 (a negative frame size is still refused first).
- One `analyze()` walk gives the reads, definitions and frame names that `plan_temp_regs`, `use_count` and `direct` counted by their own walks; `plan_frame` keeps lists in arrays instead of a map of vectors.
- Console load, all levels: the emitter no longer gets a copy of every function's IR (it only reads it); the RSS failsafe (a read of /proc) runs once per megabyte of code pages mapped, not once per function; the shader prepass (`shader_prep.cpp`) tests node types by type instead of `dynamic_cast` chains (on the A35 that took `shader_prepare` of Cairnlight from about 1,230 to 420 ms, Romi's Castle 785 to 230, Steamworks 100 to 78; the PC saw only 10 percent).

**Numbers, handheld.** Three runs per cell in one bench per pair of games (old and new binary, both levels, the order of the four runs changes with each rep, one unmeasured start first); ms, medians. Load = the sum of the phases of `EMBER_LOAD_TIMING` (lexing to mapping the code); "emit+map" = verify, copy, planning, emission, mapping.

| Game | load L0 old | L2 old | L0 new | L2 new | emit+map L0 old | L2 old | L0 new | L2 new |
|---|---|---|---|---|---|---|---|---|
| Cairnlight | 4226 | 4453 | 3132 | 3320 | 664 | 874 | 385 | 389 |
| Steamworks | 2359 | 2489 | 2167 | 2277 | 433 | 584 | 259 | 260 |
| Romi's Castle | 2706 | 2716 | 1957 | 1983 | 453 | 569 | 245 | 247 |
| Homefire | 1899 | 2038 | 1687 | 1695 | 457 | 586 | 253 | 260 |
| ember_pong | 568 | 600 | 551 | 521 | 111 | 145 | 73 | 68 |
| last_ember | 507 | 542 | 465 | 467 | 104 | 139 | 65 | 68 |

- The part of loading that depends on the level (emit+map) is now equal at both levels within 7 ms in every game (before: level 2 was 34 to 210 ms more). Per rep the difference between the two levels ranges from -33 to +24 ms, so "no slower" holds to the resolution of the bench, not to the millisecond.
- The load totals at level 2 are still higher in three games (Cairnlight +188, Steamworks +110, Castle +26 ms), but the part that moved is the front end (parse, `sema`, lowering, which do not know the level): in single reps it differs by 20 to 220 ms between the two levels in either direction. The whole-process time (6120 / 6431 Cairnlight old, 4995 / 5220 new, and so on) is noisy by about 100 to 200 ms. More runs per cell are needed to say more.
- Compared with the old binary the same game loads 100 to 1,100 ms faster at either level (Cairnlight 4226 to 3132 at level 0).

**What else costs at every level** (Cairnlight, ms, handheld, level 2): `sema` 1,040, lowering 950, `shader_prepare` 420 (300 in the prepass, 100 in the rename walk; only carts with `@shader`), parsing 96, lexing 72, `verify` 43, one `mmap` and `mprotect` per function 25. Not done: one executable mapping for all functions of a cart (touches `JitModule` ownership), fewer whole-program walks in `shader_prepare` (they go through `std::function`), `sema` and lowering (no profile yet; the PC profile does not show a single hot spot). The whole process takes 1.9 s longer than `ec_load` on Cairnlight (display and shader set-up); not looked at. Web (wasm) load times were not measured; the interpreter path there does no emission, and the `shader_prepare` and `dynamic_cast` change applies to it too.

**Constants filter for call arguments** (open point of round two): counted, not built. Constants the planner turns down because a call argument reads them: Cairnlight 109 of 8,640, Ridge Run 20 of 3,335, Homefire 13 of 6,112, Steamworks 0. No game could show a gain.

**Level 2 as the default** (plan 4.3): point 5 (loading not slower than level 0) is met within the noise of the bench for the emitting part, and not disproved for the whole load (see above). Point 1: 27 carts MATCH the interpreter, 300 ticks, under QEMU at levels 0 and 2 (not 1,800 ticks, not on a Mac or the handheld, level 1 not run). Point 2: `emit_arm64_test` under QEMU, the host ctest (573 tests, without the Linux console, Market, QEMU and live tests) and `jit_level_test` pass; the language suite under QEMU was not run. Points 3 (the old hostile sets were not run again; 40c6 and 40c7 are new), 4 (a night of random programs) and 6 (a week of play) are open. Not compared by hash: filters, a function with a register allocation, custom option word lists.

## What the player waits for (2026-12-25, branch `feat/load-time-2`)

Measured on the ANS13 with `EMBER_LOAD_TIMING=1` (new `LTEVENT name epoch_ms` lines: the script's own clock gives the start), a windowed start as the launcher does it (`--fullscreen --border handheld --display soft --status on`, all 26 games in the scripts folder, the saved GPU programs warm), five runs, medians.

**Before** (the program of `4e1397cf`), ember_pong, ms from the process start: cart loaded 570, SDL video 130, pads 215, audio subsystem 45, window and GL 700 (seven display programs 430, the shader pipeline 240), then 380 to the first picture (audio device 140, border 90, first tick, first swap): 1,973. Cairnlight: 3,470 for the load, then the same 1,630: 5,099.

**Waste found and repaired.**
1. `dynamic_cast` in the front end. A profile on the PC showed `__dynamic_cast` as 50 % of all samples of a Cairnlight load (the checker and the lowerer ask "is this node a CallExpr?" for every node, many times); on the handheld the share was larger. `ast_as<T*>(p)` (`src/ast_cast.hpp`) answers the same for the 41 leaf node classes with one load and one compare of the type_info pointer and falls back to `dynamic_cast` for everything else (a new node class is safe by default). The call sites are untouched in the big files (a `#define dynamic_cast ast_as` after the includes of `sema.cpp`, `codegen.cpp`, `thin_lower.cpp`, `parser.cpp`, `shader_*.cpp`, `console_shader.cpp`, so the other jobs that edit them do not conflict; a plain rename can follow when they are merged). `ec_load`: Cairnlight 3,404 to 1,540, Steamworks 2,191 to 975, Romi's Castle 2,030 to 931, ember_pong 540 to 250. On the PC `sema` 50 to 18 ms, lowering 49 to 25. Checked: digests of all 27 carts, levels 0, 1, 2, arm64 and x64 equal to before; the whole suite (542 tests) green in a build with `-DEMBER_AST_CAST_CHECK`, where every `ast_as` aborts if it differs from `dynamic_cast`.
2. The display's GPU programs. `DisplayGl::init` compiled seven programs (430 ms) and `ShaderGl::init` two (240 ms) at every start. They go through the program cache that the cart shaders already used (`program_cache.hpp`: key = text, driver, build; length and checksum checked; written to a side name and renamed): 670 ms to about 25 ms (`LTCACHE`: loaded 7 and 2). The first start after an update builds and writes them. `shader_gl_test` has the cases (first start builds, second loads, a flipped file is refused and rebuilt, another key finds nothing).
3. The load and the window in a row. The first cart now loads on a thread while SDL, the window and the GL context come up. The frontend calls `opt.wait_load()` before its first use of the console core. The loader thread has its own alternate signal stack. A failed load closes the window and exits 2 as before. The audio device is not opened before the join: the lane filters compile Ember and read the code generation level that the load sets. `EMBER_LOAD_OVERLAP=0` loads first.
4. The launcher script. It builds the controller mapping text from the shipped db and the firmware's 257 KB db with `awk` and `grep` (about 400 ms of its 600 on the handheld). The text is kept in `sdlmap.cache` beside the program and used while a hash of the files, the inherited mapping strings and the budget is the same; a cut file fails its own hash. The handheld's busybox has no `cksum` and no `stat -c`, so the hash tool is `sha256sum`, `md5sum` or `cksum`, whichever exists. `tools/ans13/test_launcher.sh` section 11. 600 to 220 ms.

**After** (ms from the process start, medians of five): first picture Cairnlight 2,159 (was 5,099), Steamworks 1,416 (3,720), Romi's Castle 1,433 (3,572), ember_pong 796 (1,973). Most of what is left is the cart's load (Cairnlight 1,540) for the big games; for a small game: SDL pads 215, SDL video 130, audio device 140, border raster 90, first picture 40. Whole process with 30 ticks and exit: 3,166, 2,333, 2,326, 1,618.

**Not changed:** the pads' 215 ms (a thread of their own would do), the `sleep 1` in the launcher after the menu stops, anything on Mac or Windows. Not measured: the EmuELEC stage one (`systemd-run`) and `systemctl stop emustation`.

## A cache of finished code on the card

Not built, as decided. One page with what it would buy and its dangers (a changed cart, a changed program, a damaged file, code from a file is a door, the disk, testing): `docs/CODE_CACHE_ON_CARD.md`.

## Conditions for level 2 as the default (2026-12-25, branch `feat/load-time-2`)

Plan_ARM_SPEED 4.3 lists what must hold before level 2 becomes the default. The default was not changed. What was run:

1. **Point 3, the old hostile sets at level 2.** `tests/hostile/run_hostile.sh` with the native and the AArch64 (QEMU, Cortex-A35) `hostile_run`: 1,500 programs natively and 150 under QEMU on the interpreter and levels 0 and 2 in one process, plus `tests/hostile/fixed.txt` and `found/`: 0 differences.
2. **Point 1, 1,800 ticks of every cart.** `tools/perf/cart_cmp.sh -n 1800 -a aarch64 -L LEVEL` under QEMU for levels 0, 1 and 2: 27 of 27 MATCH each (same summary line: units, audio records, save slot, picture hash). On the handheld, in eight bench pieces of at most 170 s, level 2: 26 carts MATCH (interpreter against JIT). Cairnlight's interpreter run alone is longer than a bench, so only its JIT run was done there; its summary line equals the one the QEMU comparison matched with the interpreter.
3. **The language suite at level 2 under QEMU:** `EMBER_JIT_LEVEL=2 qemu-aarch64 ... ember_cli test tests/lang --trust-test-flags` (the corpus of `ember_test_cli`, every file in its own process): 1,333 of 1,333 passed in 195 s. Note: QEMU needs `-E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib` (without it the binary hangs at start). `--in-process` shows 16 failures about exit codes above 255 at every level and on the PC too (not a level effect; the spawned mode used by CI passes).
4. **`emit_arm64_test`** at levels 0, 1, 2 under QEMU (it reads `EMBER_JIT_LEVEL`): PASS.
5. **Point 4, the night run.** `tests/hostile/run_night.sh` makes fresh programs (`gen_hostile.py`, a new seed 9000 by default; the fixed sets use 101 and 102) in batches of 300 and runs each batch on the interpreter and levels 0, 1, 2. One process natively and, with the second argument, one under QEMU. It stops at the first difference and keeps the batch and the log. Command:

   `nice -n 19 tests/hostile/run_night.sh BUILD/hostile_run ARMBUILD/hostile_run`

   (`-s SECONDS` default 28800, `-b COUNT`, `-S SEED`; the work folder is printed first.) `tests/hostile/test_night.sh` checks the script in a minute and is in the `hostile-programs` CI job.

## Review of the fast start (2026-12-25, branch `review/fast-start`)

A second pair of eyes on "What the player waits for". What was run: the windowed program under ThreadSanitizer and AddressSanitizer through SDL's offscreen driver and a software GL device, every bundled game once and one game 300 times with random waits put on either side of the loader thread; broken first carts, an empty folder, a cart file, the launcher, a window that cannot be made, SIGTERM and SIGINT during the load; a crash (bad address, stack overflow, abort) on the loader thread at level 2 and level 0; the saved GPU programs damaged, cut, foreign, on a full card, behind a link, read-only, four starts at once, and window dumps with and without them; the launcher script's 58 checks and 27 more; the build that compares `ast_as` with `dynamic_cast` over the whole test suite and all carts.

**Found and repaired.**
1. The loader thread's stack. The core decides at load time, from the stack of the thread that loads, whether a cart's machine code fits. A thread of the default size has 2 MiB with glibc when the stack limit is "unlimited": Cairnlight needs 3 MiB and ran on the interpreter for the whole session (`backend: interpreter (stack: need 2980 KiB, headroom 1958 KiB)`, PC and ANS13). The ANS13's menu gives games 8 MiB, so it did not bite there. The thread now gets the main thread's room.
2. The locale. SDL's X11 start calls `setlocale(LC_ALL, "")` and sets it back; a first cart with shaders that writes its GLSL in that moment under a locale with a decimal comma gets `0,5`. The writer no longer follows the locale.
3. `ast_as` rested on "nothing derives from these classes". They are `final` now and the build checks it.

**Open.** The alternate signal stack of the ended loader thread (AddressSanitizer builds); `getenv` against `setenv`; the wording "tap to first picture" (it is the process start; from the tap, with the script and its `sleep 1`, about 1.8 to 2.0 times as fast on the ANS13); status 1 instead of 2 when both the cart and the window fail; Windows, Mac, ArkOS and the handheld's GPU driver were not run.

## Fix round after the review of the fast start (2026-12-25, branch `feat/load-time-2`)

The review (branch `review/fast-start`) was merged first; then:

1. **Loader thread:** `SS_DISABLE` at the end of its work; the switches it reads are read before it starts. A `getenv` interposer over a windowed start (dummy video) showed that the loader thread reads no variable; the new SDL side threads read `SDL_*` ones, and no code of ours calls `setenv`.
2. **Status 2:** a cart that does not load is 2 whatever became of the window.
3. **The tap.** From the first line of the script, ember_pong, the menu running when the script starts (handheld, three runs of each alternating, medians): first picture 5,630 ms before, 4,383 ms after. The `sleep 1` waited for the menu to let go of the screen. `systemctl stop` is synchronous and no process holds `/dev/dri` when it returns (probe on the handheld: the menu is the only holder; stop takes 1.6 s), so the wait is now a poll of `fuser` (or a scan of `/proc/*/fd` without it), every 20 ms, one second at most; it was over at the first look (13 ms) in all runs. ArkOS: the script stops no menu there and never slept.
4. **Saved GPU programs:** the key no longer holds the date of the build. It is the text of the program(s), the driver's vendor, renderer, version and GLSL version, and `ProgramCache::kFormat`. Tests (`shader_gl_test`): same picture built, written, loaded; a changed text, another driver and a flipped or cut file are refused and built again.
5. **Rename:** `dynamic_cast` to `ast_as` by script in the front end; CMake option `EMBER_AST_CAST_CHECK` for the comparing build. Digests of all carts (levels 0, 1, 2; arm64 and x64) equal the reference, in both builds.
6. **`emit_dtor`:** a mislabelled phase, the whole emit; no destructor cost (see TODO).
7. **Shader pre-pass:** templates and one census; `sh_prepass` 217 to 185 ms (Cairnlight, handheld).
8. **Pads and audio device on side threads: tried, measured, taken out.** The joystick part (215 ms) and the audio subsystem with the device (45 + 140 ms) were opened by two threads beside the window and the load. Ember_pong's first picture went from 778 to 678 ms, Cairnlight's did not change. But `SDL_InitSubSystem` is not made to be called from several threads at once: its reference counters and the start of the events subsystem, which the video part and the joystick part both ask for, have no lock. A start that fails or hangs once in some thousand times on somebody's handheld costs far more than 0.1 s in a small game, so the code, the switch (`EMBER_SDL_OVERLAP`) and the texts are gone; SDL starts in a row on the main thread as before. The loader thread stays: it touches no SDL, only the console core, and the main thread does not touch the core before it has joined it.

Open: the rest of the 4.4 s (the script twice, the menu's 1.6 s stop), the audio filters' 130 ms (on the loader thread right after the load: the filters touch no SDL until the device is open), the pads' 215 ms and the device's 140 ms (in a row on the main thread), the old key's files in the folder.

## Own fonts, pinned actions, a total for world files, the second signature (2026-12-25, branch `fix/own-fonts-and-limits`)

1. **Fonts.** The stylesheet from a third-party host is replaced by `web/console/fonts.css` (`font-display: swap`) and six woff2 files in `web/console/fonts/` with the OFL texts: 141 kB (Archivo 98 kB in four files, JetBrains Mono 43 kB in two, shared by the weights asked for). Screenshots at 1280 and a phone width: every glyph of the page is identical before and after; the only differing pixels are in the console's screen and its frame edge, and the same area differs between two runs of the same old page and between two runs of the new one (the screen effect moves). The generated stylesheet of the old page had `font-stretch: 100%`, which is the initial value.
2. **Actions.** 70 `uses:` lines pinned (annotated tags followed to their commits). `tools/ci/check_action_pins.py` fails on an unpinned or comment-less action (it caught all 70 on the old tree).
3. **Total of world files.** 64 MiB per cart, both copies of every region of every world. Honest use: about 3 KB a minute at one build every two seconds (88.7 KB in half an hour, one copy), and the existing worst case (a block a second for 100 hours) is 1 MB; so the total is some twenty times that of 100 hours of the busiest play. When it is reached: status 6 of `ec_reg_written`, `vox_saved()` bit 16 (bit 2 stays for a store that refuses), one log line, nothing stored is touched, shrinking writes and an erase make room, the writes are tried again.
4. **Second signature.** The console verifies `meta_signature` against the pinned (or test) key over the words as delivered; wrong means no official standing in any rule (`words_wrong`), the record keeps a right one only.

## Lists and maps: shared temporaries and text values (2026-12-25, branch `feat/map-text-values`)

**A. Shared temporaries.** Sema marks the block it wraps around a list or map statement (`BlockStmt::tc_scope`); the lowering opens a scope there. The temporaries of a finished statement (the ad-hoc homes and the spill slots of the values made inside it) return to a pool by class (width and type) and the next statement and the sibling blocks use them again; a scope's frame extent is its own slots plus the largest nested scope, so a walk never shares bytes with what runs in its body. Before the spill pass every definition and use is checked against the scope tree; one value used outside the scope subtree it was made in makes the function lower again without sharing. Sharing is off when the function has IR passes, the inliner or the GC environment (they may stretch a value past its statement); the console has none of them. Frame bytes (x64 lowering, `main`): 78 text walks 33,264 to 1,728; 400 text walks refused to 6,880; 78 number walks 22,016 to 960; 78 list walks 14,496 to 864; 78 text puts 10,896 to 1,664; 78 list pushes 8,160 to 144; 78 `ys = xs` 32,592 to 320 (400 of them were refused). Proof: `list_frame_test` has an audit that two homes that overlap in bytes belong to scopes that do not nest; a control (fault 1: a nested scope takes its parent's slots) must make the audit fail and, in `tests/list_safety`, change the result of the nested-walk, break/continue/return and list-copy fixtures on both back ends; fault 2 forces the retry path. Same result and unit count at levels 0, 1, 2 on x64 and arm64 (qemu).

**B. `map[K]string`, stage 1.** The store holds text values (see TODO). The language side is not built: a clean tested store stage first, because the sema places to change are many (parse_type, the validators, index read and assignment, `get`, `has`, `remove`, walks, copies) and each needs a hostile test of its own.

Open: see TODO.

## `map[K]string`: the language (2026-12-25, branch `feat/map-text-values-2`)

**Built.** `map[K]string` for every key type, on the store of stage one. In the parser the value type `string` makes the compiler's `map$text {a, e}` for the entries and a letters slice `b` (shared with text keys). In sema the read `m[k]` and `get(m, k, d)` is a `u8[]` view `b[v[at].a .. v[found].e]` (`IndexExpr::tc_lowered`, swapped into the tree after checking, so no lowerer sees it); the escape rules are the rules of the key of a walk (`const_view_source`, `is_local_array_view`, `const_view_write_root` follow `tc_lowered`). `m[k] = text` is `put` then `__ember_map_set_text(place, text)`; the text is copied first, so `m[a] = m[b]` in one map is safe. Copies copy the texts a value names. `op=` and writing into a text are errors.

**Free letters.** A text that is replaced or removed is counted dead (`blive`) and stays where it lies, so a view held over the change still reads the old, valid letters; compaction or growth reclaims. A rewritten entry therefore cannot eat the allowance: 100,000 rewrites hold constant memory (tested at store level and in a hostile program).

**Tests as they went.** `ember_cli test tests/lang` 1379 of 1381 at every JIT level (the two failures need `--trust-test-flags` and were failing before); the new fixtures give the same exit code on the tree walker and JIT levels 0, 1 and 2 on x64; `console_headless_test` passes (20,000 rewrites, quota, hot swap, `blob_load` refusal, the dialogue example). Hostile and arm64 results: see the diary and the report.

**Not done.** The wasm emitter refuses lists and maps, so the JavaScript twin could only be checked by reading. List-model control 19 and 17 are not visible to a model (see TODO).

Open: see TODO.

## `map[K]string`: the review round (2026-12-26, branch `review/map-text-values`)

**Repaired.** The borrow pre-pass of sema read `says[who] = what;` as a store that keeps the pointer, so the plainest helper (`fn say(who: u8[], what: u8[])`) could not be called with a literal, a text of a map or a view of a buffer; and it read a map that was given a view as a holder of a stack view. A store into a map of texts copies, for the map and for a reference parameter (`store_copies_text`). The messages for a text that is returned or kept name the map's text instead of a stack local, a string handle as a text is explained, and a local map appears under its own name in the messages of the store.

**Tried.** Every way out of a function for `m[k]` and `get(m, k, d)` (return, helper, ternary, struct and array literal, lambda, defer, coroutine, global, field, a parameter the callee keeps, natives that write) is refused or gives letters the map still owns; guard pages and an address sanitizer build saw no access outside the map's blocks. The scenario `tval` and the rows of `gen_scope.py` now hash the letters. Open points: see TODO.

## Page checks in CI (2026-12-26, branch `fix/page-checks`)

The 14 of 18 page checks that no job ran had gone stale: phone_check's 267 points were one cause (the page boots the launcher unless `?cart=` names a cart), the others were counts and places that changed on purpose (docs natives 83 to 166, 21 guide pages, 14 buttons, the Music tool's tabs, five cart buttons in the phone menu, the Plus shell's hidden keys, carts of more files). Four real faults of the page came out: the sprite panel left a wide sprite clipped after its stage settled (the zoom now keeps fitting until the user zooms), the embed code view's screen shrank to 160 px (shell as a flex container), the strip of keys widened the screen column (editor 138 px, page 743 px wide), and the Publish button showed in embeds. CI now runs all of them in the `wasm` job (four groups at once) and `check_page_checks_in_ci.py` keeps it so.

## One pass for a call that has the picture beneath it (2026-12-25, branch `feat/one-pass-leaves`)

A picture with exactly one `shade` call used to take the one-pass way only when the call had nothing beneath it. A call that keeps the game's pixel (a shader that may return a negative number, or reads the picture with `pget`) went the long way: upload of the snapshot, a merge into a texture, the shader into its own target, a fix-up pass, two merges, then the display's first pass. The fused main now reads the game's pixel from a snapshot texture (`u_snap`) where the shader leaves a pixel, and the call fuses like any other; Calm and calls in twos or more stay as they were. Because that fall-back is the same picture, no picture test could see it, a test now counts the draw calls, framebuffer switches and texture uploads of a picture against a list per game (`pocket_gl_counts`), so a game that falls back to the long way fails by its numbers. Measured on the handheld and listed in TODO.md; the web host has the same path (`web/console/shader.js`), to be checked against rebuilt modules at landing.

- [x] Counters in `Gles2` (`GlCounts`), `GLCOUNT` line with `EMBER_GL_COUNTS=1`, `console/linux/test_gl_counts.sh`, `console/tests/gl_counts.txt`, ctest `pocket_gl_counts`.
- [x] `u_snap` in the fused main, one upload of colour and light, `pget` from the same texture; `vox_leave` example.
- [x] Knobs for tests and benches: `EMBER_SHADER_KEEP_PICTURE=1` (every call keeps the picture), `EMBER_NO_FUSE_SNAP=1` (a call with a snapshot takes the long way).
- [ ] At landing: web modules and `web_shader` (see TODO.md).

## A Mute Button On The Console (2026-12-26, `feat/mute-button`)

The toolbar's Sound button is out of reach while one plays on a phone, so the console has its own: a small speaker beside the ? button (Pocket), between L3 and the face buttons (Plus), under R3 when a phone is held sideways (`wideLayout`: R3 moved up to share its column). It is the same setting (`prefs.muted`), is remembered, and the key M does the same while the game has the keys. An embedded frame keeps its one Sound button. `tools/page_check/mute_check.mjs` reads the gain that reaches the speakers at five sizes.

## Wave Three: Ember Brawl, Things That Wake, Author Tools, Handheld Settings (2026-12-26, `feat/wave-three`)

Five packages, each built, reviewed once and repaired once, then joined. What a player or author gets:

- **EMBER BRAWL** (`console/carts/ember_brawl`): a 2D fighter with four fighters, a ladder of four fights and King Grate, practice, a move list in the pause menu and a card after a defeat that says what took the health. The fight is a model in whole numbers (`docs/planning/ember_brawl/brawl_model.cjs`); the cart equals it tick by tick on every back end.
- **Things that wake** (`@wake fn woke(id, kind, slept)`): a crop has grown when the player comes back. `vox_world_count` and `vox_world_nth` list the stored worlds. The console is version 1.3.0 (10300), and a game that needs a newer console is refused with a plain sentence.
- **Author tools on the page:** a Palette panel that writes only the changed digits, help for every shader word, 30 examples that open as the author's own cart, and plain words when the shader guard steps in (TRY AGAIN, CARRY ON).
- **Cairnlight:** the surface seen from below, a shade that fades by dither, a make page in five groups.
- **The native console:** a settings screen (SELECT on the pause screen: volume, look, border, calm, speed) that is kept in `settings.txt`, a pause when the window loses the focus, and `--watch FILE.ember` for authors.

The open points of each package are in `TODO.md`, "Wave Three".

## Cairnlight: Smooth Light, Far Block Pictures, The Picture Under Water (2026-12-26, `feat/light-and-water`)

The owner's wish, planned with measured trials first (`docs/planning/plan_CAIRNLIGHT_LIGHT.md`), then built and reviewed.

- **Distance.** The haze began at a fixed 24.8 blocks and its second step replaced every colour, so block pictures ended at about 43 blocks whatever the view distance. It now begins at a tenth of the view and rises with the third power; its brightness runs smoothly and its hue follows a table made from the palette (`tools/make_cairnlight_tone.cjs`). `vox_see` crosses 64 groups of columns instead of 48, so a view of 160 blocks has no holes on the diagonals.
- **Light.** Light past a colour's own full strength bends over softly and takes the brighter neighbour, warm light uses the same table, hues change in spots that lie still on the blocks, the sun map's shadow edge is softer.
- **Under water** `sea` is a program of its own (`gpu_sea.ember`): the walk's result is read a pixel or two beside (the sway costs 0.1 ms, a second pass over the picture would have cost 1.5 to 1.8 ms), beams are samples along the ray through the sun map, a net of light moves over the bed.
- **Speed** (handheld, chip per picture): under water 17.0 to about 13 ms, because the map of heights now also holds the ground below a liquid and a walk that starts in water steps by it; land 13.3 to 13.9 ms.
- **Tried and dropped:** a second full pass (+1.8 ms), half resolution (+1.9 ms, the chip still works out every pixel), mixing with the picture before (+1.5 ms), both looks in one program (its build takes over 4 s).

## Wave Four, First Part: A Faster Interpreter, Walks Over Maps, Checked Calls, Honest CI (2026-12-26, `feat/wave-four`)

- **Interpreter.** The values of a function lie in one dense block from an arena of the thread, and the side tables are made once for each function and kept. Games on the interpreter (community games on the handheld, games on the page before they are compiled, shaders on the processor) run 2.6 to 5.1 times faster on the handheld and 1.5 to 2 times faster on the web, with the same units and pictures. Natives may take any mix of numbers.
- **Lists and maps.** `for (k, v in m)`, `for (i, x in xs)`, `keys(m)` and `values(m)` into a list, `resize(xs, n)`; `pool[spawn()]` sees what `spawn` pushed. A program's own functions of these names keep their meaning.
- **JIT.** A call through a function handle checks that the target has the layout the caller expects and stops with a bad call target otherwise, as the interpreter does (console, x64 and arm64). `cse` and `gvn` no longer carry a value past a write of its place.
- **CI.** All 29 games are compared at level 2 and level 0 with the interpreter on Linux and on a real Mac; the language suite runs under the sanitizers, also on the interpreter; a weekly run on an old system library; the pins of that run are rehearsed on every pull request.

The open points are in `TODO.md`, "Wave Four, First Part". Real stairs, slabs, doors and ladders (`cairnlight-shapes`) are the second part.

## Blocks That Are Not Cubes, and the Light of Big Changes (2026-12-27, `feat/block-shapes`)

- **One table of boxes** (`kShapes`, plan in `docs/planning/plan_BLOCK_SHAPES.md`): slabs low and high, stairs in four directions, thin panels for doors, shutters and ladders. The picture (chip, processor, browser), the pick, bodies, light, sun and the paths of creatures all read it.
- **Drawing:** a second pass, drawn only while a shaped block is in view (+0.03 ms without one; a village of 470 shaped blocks +1.6 ms, the game holds 60 pictures a second). The first walk's text stays as it was: anything added to it halves the threads of the handheld's chip.
- **Cairnlight:** doors and shutters that swing, stairs walked up without a jump, half blocks, ladders; old saves get their directions once (save version 3).
- **Light:** a big `vox_box` or `vox_ball` takes the old light out and lets the new in with one queue for all its cells; a relight from nothing is left for changes of more than 32,768 cells.

In endless worlds the chip still shows shapes as cubes. The next work on block worlds is the endless Cairnlight (`docs/planning/plan_LONG_LAND.md` comes with it). Open points: `TODO.md`, "Cairnlight: Stairs, Half Blocks, Doors and Ladders".

## Games Start Faster (2026-12-27, `review/faster-start`)

- **Where the time went** (handheld, a cart of 612 KB with 925 functions, 2.74 s): lowering 0.76, back end 0.68, sema 0.53, the shader pre-pass 0.34, parser 0.19, lexer 0.13, GLSL and globals 0.10.
- **What was done:** lowering, code generation and GLSL run on up to three threads (one core stays free) and write one executable mapping, which is never writable and executable at once; walks that every function repeated over the whole program are gone; a token takes 56 bytes instead of 72, a binary operator 64 instead of 272, an instruction 168 instead of 240; the text is hashed once; the allocator grows in larger steps. Now 1.09 s.
- **Dropped:** starting on the interpreter or at level 0 and swapping later (0.1 to 0.23 s more, but it touches the crash guard and the hot swap), compiling on first call (the same), a fourth thread (6 to 9 %).

Open points: `TODO.md`, "Games Start Faster".

## The Long Land, Wave One (2026-12-27, `feat/long-land-one`)

- **The world.** An endless land in Cairnlight's own colours with a horizon at 480 blocks: a net of old watch fires, one in every square of 320 blocks. Light one, and its neighbours answer with smoke. Eight lands, each a condition of its own (cold, wet, wind, buried in sand ...) and a tower one knows from 170 blocks away. The rule makes a piece from the seed and the place alone; only what a player changes is kept.
- **The first ten minutes:** wake before the cold tower with an ember pot in both hands, mend its stair, light it, choose a smoke, build over a river, light the second fire. Played by a bot with sticks and with the D-pad on five seeds.
- **The rule of the land is frozen as number 1** (600 pinned pieces in `console/tests/cairnlight_land_pins.json`): a change needs a new number, so that nobody's house ends inside a hill.
- **The picture:** the coarse start of the rays is made by the chip, stairs and doors are drawn in endless worlds too; the display's passes run beside the tick (a village with 48 lamps on the handheld: 58.3 pictures a second with a lowest second of 55 before, 60.5 and 60 now, with sound).
- **Kept:** both islands and the Builder with their saves.

The next waves and what was dropped, each with its reason: `docs/planning/plan_LONG_LAND.md`. Open points: `TODO.md`, "The Long Land, Wave One".

## Water and Lava That Flow (queued on 2026-12-27, done on 2026-12-28: see "Water and Slag That Run")

First package of the Long Land's third wave (`ll-flow`): liquids spread with levels, fall, run dry and make new sources; water and slag share the mechanism. What it is for, the rules it must keep and how it is proven: `docs/planning/plan_LONG_LAND.md`, section 5.1b. It replaces the decision of the first plan to leave flowing water out.

## Two Games Repaired After the Owner Played Them (2026-12-27)

- **Wildfire Karts** has one continuous perspective (`docs/planning/design_WILDFIRE_KARTS.md`), as Cinder Run got one before it. The sprite at any size is a word of the console now (`spr_fit`), for every game in which things come nearer.
- **Lantern Cross** reads at first sight: a road with vehicles, a river with logs and turtles. The lesson for every game: a bot that knows the rules proves that a game can be won, not that a person understands the picture. Its new test plays with a reaction time and a clumsy thumb.
- **Sticks:** one askew push no longer counts as two directions in games with steps.

## Textures That Reach the Horizon in Cairnlight (2026-12-28)

- Every block keeps a visible picture at every distance, at 60 pictures a second on the handheld (at most 0.4 ms more). The rule lives in the console's own shader helper `vox_skin`, so every block game has it. Next to it: glass and ice with the same rule for their frames.

## The Long Land, Wave Two (2026-12-28, `feat/wave-two-land`)

- **What is new:** the boat, kegs, villages that wake with folk of their own, lamps that move, sparks on the horizon. How they are met one after the other, and what each costs: `docs/planning/plan_LONG_LAND.md`, sections 5 and 6.7. The rule of the land is still number 1: not one pinned piece moved, and a world of wave one loads and wakes.
- **For every block game:** `vox_model` and `vox_body` (bodies of up to 16 boxes, drawn by the processor with a distance for every pixel), looks by shape number in `vox_block`, a far map with sun and lamps that goes to the chip in thin rectangles (about 2 KB a picture at a walk), the coarse start of the rays on the web page too, `Hit.farx`.
- **One rule for the surface of blocks.** The textures at a distance and the pictures that slide were written apart. Now the slide moves the place a picture is read at, block and texel, before the rule picks anything, so whatever the size, the pattern moves as one piece. Lesson: ask of every new block whether it is stuff, a thing with lines or a plant. Slag had been filed under things and lost its flow after 14 blocks.
- **Two versions side by side:** a browser may keep the old console module beside a new page or the other way round. Each now knows the other's form of the far map. The next change of a form between page and module needs the same thought.
- **Next:** wave three (flowing water and slag, orders, glass). It has to bring its own room at the start: the second wave used what the faster start had won.

Open points: `TODO.md`, "The Long Land, Wave Two".

## Water and Slag That Run (2026-12-28, `feat/flow-land`)

- **What is new:** liquids run in every block world, bounded or endless; Cairnlight's Long Land has them. The rule, what was tried and dropped, and what each part costs: `docs/planning/plan_FLOW.md`.
- **The idea that carries it:** only springs and solid blocks are real, and what runs is a function of them alone. No order of work, no edge of the made land, no restart in the middle can change what a flood comes to, only when. That is why it could be proven against a plain model, and why a tick may stop at any point.
- **What the review taught.** A budget has to cover every stage: the looks kept to it, the layers of sixty-four hollows did not, and one tick took seconds. A test that compares two pictures must also ask for what they should show: chip and processor agreed for a day on water that was drawn too high. And a game's own words have to be tried with the buttons: the bucket said X, and X opened the satchel.
- **For every block game:** `vox_flow` and its four companions, `vox_run` in a shader, a bit of `body_size` that lets running liquid carry a body.
- **Next in wave three:** glass, then what the slag is good for, then orders. `land` stands at 57,896 bytes; the limit is 62,000.

Open points: `TODO.md`, "Water and Slag That Run".

## Glass and Ice One Sees Through (2026-12-28)

- **What is new:** windows let the day in and the view out, bent near by; greenhouses; walls of glass that keep their frame at every distance; ice with a face of its own that lets a lamp glow through. How it works, what was tried and dropped, and every price: `docs/planning/plan_LONG_LAND.md`, sections 5.7 and 6.1.
- **The lesson about numbers.** For a day this package was measured with a run time limit that left out every second picture after a compile, so ice looked like 58 pictures a second and was 25. Now each view is measured by itself, as time a picture times the chip's load, with a count of the pictures left out. Nothing that was guessed about the price held: not the reads, not the length of the text, not the number of live values. What helped was asking for less: bend only where one sees it, end the look where the material says so.
- **For every block game:** `vox_behind`, clear shapes 33 and 34, a look table whose small pictures decide what is frame and what is hole.
- **For every shader game:** the walk of the next picture is handed to the chip early, and the driver gets no notes.

Open points: `TODO.md`, "Glass and Ice One Sees Through".

## Old Worlds Stay True, and a Save Is One Moment (2026-12-28)

- The land of an endless world can grow with later versions without moving the ground under a player's house: each region keeps the rule it was built under. Next in Cairnlight: caves with signs, doors that ask for light, small places.

## Track and Rail Carts (2026-12-28)

- **What is new:** one lays a railway of one's own through Cairnlight's Long Land by walking, and rides it in a mine cart with wagons. How it works and what it costs: `docs/planning/plan_LONG_LAND.md`, section 5.4.
- **The idea that carries it:** a piece of track is a whole block whose number follows from its neighbours, and a cart is no body but a place on the line. So a line is right after any edit, blast or restart, a cart cannot leave it or get stuck, and neither costs the picture anything.
- **Lesson of the join:** a game that asks `== WATER` in forty places has to learn a second water in each of them, also in the packages that were written beside it. Whoever adds a kind of a thing adds the question (`is_water`, `is_slag`, `ct_thin`) and looks for the places that still compare numbers.
- **Lesson about sounds:** they can be judged without ears, by measure against sounds a game already has: loudness, the share over 3 kHz, how many a second. The wind of a fast ride was a hiss that nobody would have borne for a march.
- **Lesson about gates:** a test that no gate runs is a test for its author. The track's test and the limit of lines a file were both missing until the join asked for them.
- **Next:** faster land (`ll-fast`), then the limit goes to 10 blocks a second; orders and loads; stations as links between villages.

Open points: `TODO.md`, "Track and Rail Carts".

## Many Worlds in Cairnlight, Each With Its Version (2026-12-28)

- **What is new:** up to twelve endless worlds side by side, each with its name, its seed, its save and the version of the land it was made with; new worlds get the newest land, old ones grow only when their player asks for it. How another cart does the same: the guide, "Many worlds in one cart".
- **Together with the first night:** the gentle night, the hours and the first pick belong to one world each.
- **Lesson of the join:** two packages that are both right can be wrong together, and no conflict marker says so. The page waited for a slow store up to a limit, and read four slots one after the other; with sixteen slots the same line passed the limit and the game would have begun without its saves. Look for the numbers that the other side has multiplied.
- **Lesson about state:** as long as a program held one world, a reload emptied everything. With two worlds in one session, whatever is not reset walks over into the next one. A world is read onto an empty slate now.
- **Next:** the caves (land 2), with GROW for the worlds of today.

Open points: `TODO.md`, "Many Worlds in Cairnlight" and "The First Night and the First Tools".

## Caves, Light Doors and Small Places (2026-12-29)

- **What is new:** the land of Cairnlight's Long Land grew for the first time. Land 2 adds caves with signs, stone doors that open for light with a keeper's room behind them, and twelve kinds of small places. How they are built and what they cost: `docs/planning/plan_LONG_LAND.md`, sections 4.6, 4.7 and 4.9.
- **The promise that carries it:** a published world never changes by a block unless its player says so. The console holds a world at the rule it was made with (`vox_land`), each region keeps the rule it was built under, and a test plays saves of every version there ever was and compares 200 pieces of land with what the game before made of them.
- **For every endless game:** put what a new rule adds into lots that lie wholly inside a region. Then no border between old and new land can cut a thing in two, and there is no seam to hide.
- **Lesson of the join:** a place one can shut has to be asked what it means to every rule that knows shelter. The night did not know the keeper's room, the door did not know the sleeper, the boat's lamp did not know that a cave is dark by day. Each part was right by itself, and its tests were green.
- **Lesson about growing:** what lies in the save's own block (the player, heaps, bundles) moves with no region. It has to be put on the ground by hand when the land under it changes. What lies in a region is safe by itself.
- **Lesson about size:** text is code. Ninety-six short sentences, each in a call of its own, were the second largest function of the game.
- **Next:** faster land and horizon (`ll-fast`), orders and loads for the villages. Land 3 comes with wave 6.

Open points: `TODO.md`, "Caves, Light Doors and Small Places".

## Ember Window: Games in a Browser Window, Checked on a Server (2026-12-31)

- **What is new:** a second host for Ember games beside the console: a canvas of any size, the whole keyboard and the mouse, rules in fixed steps. A page records what the player did, and a server without a screen plays it again and gets the same score to the last bit. Six files to copy, no game inside: `window/README.md`. Writing a game: `docs/EMBER_WINDOW.md`. The sample is `window/sample/`.
- **The rule that carries it:** a run depends on the engine build, the source, the seed and the recorded input, and on nothing else. Drawing cannot change it, also not by a list, and what it costs to draw or to sound is not counted where the rules are counted.
- **Lesson of the join:** two sides that must agree have to be compared in everything that can end a run, not only in its result. Hash and score were the same with sound and without; the work was not, and near a limit the page would have finished a run that the server broke off.
- **Lesson about measuring:** the first second of a WebAssembly module is twice as slow as the rest. A number without "after how many steps" says little.
- **Lesson about samples:** a bot that plays the real page finds what no unit test asked: enemies that stand still, a tune that nobody could hear because it was refused in silence.
- **Next:** a person plays it; its first user puts it to work; then games compiled ahead of time (0.0035 ms a step instead of 0.26).

Open points: `TODO.md`, "Ember Window: the three packages are one".

## Ember Window: Games Compiled Ahead of Time (2026-12-31)

- **What is new:** the developer turns a game into a `game.wasm` once, with a command that needs only the built files. Page and server hand it to the engine beside its own module. Checking a run of a minute costs a few milliseconds instead of a third of a second, also on Workers, which cannot compile at run time.
- **The rule that carries it:** nothing else may change. Interpreter and compiled code take the same lowered program, count the same work at the same places and share every native, so a log does not even say how it was played. What cannot be the same is refused when it is made, with a line and a reason, and that game stays on the interpreter.
- **Lesson about size:** ask who pays. The compiler would have cost every player an eighth more download for something only the developer runs; in a second file it costs nobody anything.
- **Lesson about guards:** a file that carries hashes of its source and its engine is kept from being mixed up, not from being forged. The document says which of the two a server gets.
- **Lesson of comparing:** a comparison of two ways finds faults of the old one. A sweep that filled the memory showed that the interpreter called an honest run false when its engine was full.
- **Lesson of the review:** the one who builds tests what he thought of. A generator that knows nothing of the design, only of the language, found in its first minute what 9,000 plays of the other corpora had not: a text in a structure. And a mutation of old programs found that two texts were compared by their addresses, which no comparison of the two ways alone would have called a fault of the *interpreter*.
- **Next:** a person makes a `game.wasm` with nothing but the built files, on Windows too; later, if wanted, `try` and lambdas in the emitter, and the console's carts get the same repair.

Open points: `TODO.md`, "Ember Window: games compiled ahead of time".

## Ember Window: Params, One Source for Every Room (2026-12-31)

- **What is new:** a run is given whole numbers beside its seed, and the game reads them with `param(i)`. A dungeon played room by room is one source now and one `game.wasm`, whatever the server puts into the next room. The log records the numbers, and a server refuses a log that was played with others.
- **What it was for:** the server of the first user wrote the numbers into the source text, so each room was another game and had to be read anew. A check of a room took about 35 ms; it takes a fifth of a millisecond, because the game is compiled ahead of time and the engine keeps the source it has read.
- **Lesson about caches:** a cache that nobody may notice is a question of ownership first. What comes out of a source was split from what a run owns; after that, keeping it was a page of code, and forty times as many runs fit into the memory as a gift.
- **Lesson about cold starts:** the first check was not slow because of the work in it but because the JavaScript engine translates code when it is first used. Smaller code helped by a few per cent; doing it before anybody waits helped fourteenfold.
- **Lesson of the review:** memory that is lent has to come back when there is none, and giving it back needed some. Looking for that with an instance filled to its last kilobytes also found the older and worse one: a picture that had no memory for the words of its trap changed the run.
- **Lesson about controls:** a control that lets compiled code follow wrong addresses spoils the engine it runs in. It had gone unseen until the engine had something worth spoiling; such a control gets an engine of its own.

Open points: `TODO.md`, "Ember Window: params, one source for every room".

## Room in the Shader Texts, and a List That Stays Open (2027-01-01)

- **What is new:** the writer of the shaders leaves out what changes nothing, so Cairnlight's two long programs have 27,000 of 65,536 bytes free again (500 before). Conveyor belts, rings on water and drifting rivers no longer fail for want of room.
- **Lesson about a smaller text:** the chip's compiler takes as long as before (5.6 s for the largest program on the handheld). It works on the program, not on its letters.
- **Lesson about a test that is red now and then:** the editor's list of names failed in three runs in two days and had been taken for a slow machine. It had asked twelve times for ten seconds: no machine is that slow. Behind it stood a real fault that anyone who types fast could meet.

Open points: `TODO.md`, "Room in the shader texts".

## Cairnlight: The Stores Lie in the Land (2027-01-01)

- **What is new:** in the Long Land there is no fixed number of crates, lit lamps, seedlings and bundles any more. Each is a thing of the land and sleeps and wakes with it; a crate keeps what is in it where it stands.
- **The rule that carries it:** the land never knows more than a safe block. What one changes is first an entry in the game's own block, beside the satchel; the land follows when that block is stored. So one fact stands in one file at any moment, and a battery that dies finds nothing halved.
- **Lesson about old worlds:** the same rule carries them over. An entry of an old list is one whose block is safe and whose land is not here yet; no second piece of code was needed, and none can be forgotten.
- **Lesson about saves in two files:** "written in the same tick" had been true for the game's saves and not for the console's own clock beside them. Nobody had counted. Four of ten writes came between two saves.
- **Lesson about tests of crashes:** kills at random moments found nothing wrong in a version that was wrong on purpose. Kills in the moment in which one file is stored and the other is not found it in six.
- **Lesson about costs:** the dear part was not the new things but every old question ("is a boat near?") that looked at them. The console now answers a question for a kind nobody has without looking.
- **Lesson about a test that plays too kindly:** every item was counted after thousands of actions, and two grave faults stood beside it. The test played in a world that stops while a crate is open, and with a store that never refused anything. What is never let fail is not tested. Now the battery dies at every moment at which something has reached the store, and every third write may fail.
- **Lesson about asking too much at once:** "is everything stored?" was the wrong question. One damaged region far away answered it with no for ever. The console can say it of one place now (`vox_unsaved`), and each crate asks for its own.
- **Lesson about a repair that breaks the net under it:** the land was written only with the game's saves, and the saves passed over a region that had failed once. Each was right by itself; together a region that failed once was never written again.
- **On the handheld:** a tick in a full base costs 0.1 to 0.5 ms more than before, a later start 0.1 s.
- **Next:** the belts of wave 5, for which 48 to 60 are free.

Open points: `TODO.md`, "Cairnlight: crates, lights, crops and bundles are things of the land".

## The Compilers Get a Second Pair of Eyes (2027-01-01)

- **What is new:** one wrong result of the x64 code generator is gone (register allocation with JIT level 1 or 2; no game and no filter of ours was hit), correct programs that copy arrays into globals compile under every pass, and a compiled module nobody signed is refused unless the user says he trusts its maker.
- **Lesson about switches that combine:** the wrong result needed three of them at once: a pass, register allocation, level 2. Each had its tests. Nobody had run all three. Now every program of the new fuzzer runs under every combination we ship.
- **Lesson about a rule with an exception:** "two values never share a register" is true in the allocator and was relied on in the emitter, but a promoted variable is not a value: it is read and written in one instruction. What a pass takes for granted now stands in its header, with the name of whoever keeps it.
- **Lesson about a mark in a field for values:** a 1 that meant "the global is the target" stood where other instructions name value number 1. It was right until something looked at every instruction alike.
- **Lesson about checking by patterns:** a check that knows the shapes of correct code grows with every shape and refuses the next one. The new check of loaded modules follows values instead: each has a number, and what is known is known of the number. It is shorter, accepts as many of our programs, and says in its head what it takes for granted.
- **Lesson about a judge:** a fuzzer that waits for a crash sees few of the faults there are; a small machine that knows for every byte who may touch it sees them without one. But it knows only what its author knows. What both the check and the machine had left out, where a register lies and who may write over that place, came to light when the accepted modules ran on the real interpreter and through the real loader. So the nightly job does all three.

Open points: `TODO.md`, "The compilers and the module loader after the review of 1 January".

## Agent kit round 3 (2027-01-01)

- **What is new:** the kit (1.3.0) plays sticks and the Plus buttons, reads fields of structs, keeps endless worlds between plays (`--saves FILE`, the page's own file), finds its old live page again after a restart, opens the live page only with a one-time key, and plays a report through all the versions of a hot swap.
- **Safety:** the live address holds a key that is spent at first use and a cookie after; saves files go through the same folder check as every other file; printed commands quote file names.
- **Open points:** `TODO.md`, "Agent kit round 3".

## 2027-01-01: a stored save is kept from a game that never looked at it
- **What the player gets:** closing a game in its menu never touches the save. A game that loads at its very start finds its save there. A card that could not be written for a while forgets nothing.
- **For who writes games:** `blob_load` in `@entry`, names in shaders as one likes, and a skill for agents whose numbers are compared with the engine.
- **The rule that carries it:** the console asks a game for what it holds only when it can know that the game holds something: it has loaded, it has saved, or there is nothing to lose. And it asks slot by slot, because a game may have loaded its settings and not its world.
- **Lesson about a repair that reaches too far:** on 31 December every game that knows `blob_save` began to be asked, so that no first world is lost. The right question had been "is there something to lose?", and nobody had asked it.
- **Lesson about two places:** the order of two saves was left to which place is read first. A number that goes on over both places, and a note of what follows what, need no clock.
- **Lesson about names:** the first way gave every name of a game a beginning of its own. It was right, and every handheld would have built every shader again. Only what really meets is renamed now; all other texts are the same to the letter.

Open points: `TODO.md`, "Saves of a game that is closed, and the console's other repairs".

## The Interpreter Gets Faster (2027-01-01)

- **What is new:** A game in the browser costs a quarter of the time from its first moment, before its compiled version is ready; shared links and community games, which stay on the interpreter, keep that. A browser without WebAssembly, where most games needed 4 to 40 ms a tick, needs under 1 ms for nearly all of them.
- **How:** an instruction reads a local, a constant or a register where it lies and writes its result where it belongs; what the carts run most often together (an element with its bounds check, a compare with its branch, the end of a loop) is one instruction. What a program means, costs and reports has not changed by a unit or a letter.
- **Lesson about counting first:** the order was "give array elements their own instructions". The counts said that every fourth instruction did not run on its fast path at all, because of a repair made two days earlier that was right and far too wide. Making that one test exact gave 1.3 to 1.5 times; the array elements are 4.5 % of what runs now.
- **Lesson about limits nobody tells you:** V8 compiles no function above a certain size to fast code and says nothing. The interpreter had crossed that line in the JavaScript fallback long ago. A check of the built file holds it now.
- **Lesson about proofs:** programs made by the lowering never show what the lowering never makes. Random ThinIR against the slow, plain handlers found four faults in the new decoder.
- **Lesson about what is left in:** three fused instructions were built, counted and taken out again, because each saved less than a hundredth.

Open points: `TODO.md`, "The interpreter gets faster".

## The Language: Texts in Order, and Traps Taken Away (2027-01-01)

- **What is new:** two texts can be put in order (`if (name < best)`), a case may be the name of a constant (`case HALL:`), and a game with `defer` runs as WebAssembly on the web when nothing in it throws. Whoever writes `if (x = 5)`, `int x = 5;` or `push(rows[f()].xs, v)` is told what to write instead.
- **Wrong answers that are gone:** `<` between two texts compared where they lie; so did `==` between two views of numbers and between two lambdas. `"hi" == t` was false for every `t` in `ember run`, because a literal on the left was first taken for a `string` and stayed one for the code. `rooms[0].items[f()] = v` was lost when `f` made the list `rooms` longer. `static_assert` added signed numbers up in 64 bits.
- **Nobody waits for the compiler:** a source of 2,000 wrong names took 10 s and takes 0.6, a name of 400,000 letters more than 100 s and now 0.9, a switch of 40,000 cases 35 s and now 0.5, a function of 50,000 variables 27 s and now 3 (all on a busy machine).
- **How texts are compared:** by one function of the lists' store, `__ember_text_cmp`, and a comparison of its answer with 0. Every back end could call such a function already, so none of them had to learn anything, and none can differ.
- **How `defer` came to WebAssembly:** a block with `defer` that calls a function has a handler around it in case that function throws. In a program without a `throw` that can be reached there never is a first throw, so no handler is ever used. What is left is that 256 may be open at once; without recursion that is known beforehand, with it the module counts.
- **Lesson about a guess that is taken twice:** the left side of an operator is looked at first without knowing what is wanted, and again when the right side is known. The second look has to take back everything the first one left. The new test for the order of texts found it on its first run on the interpreter: the JIT had been answering wrongly without a word.
- **Lesson about an old block:** lists keep their old memory for good, so that a view never points at nothing. That makes a late write safe, and silent. Where code runs between finding an element and using it, the language has to say no; it now looks whether that code can make a list longer, so that harmless calls stay as they are.
- **Lesson about memory in a destructor:** the list of nodes that wait to be freed lay in new memory. It hangs in the nodes themselves now, which have no other use for that place any more.
- **Lesson about the second row of a fuzzer:** new kinds of programs went into a row of their own, asked for by name. The thousand programs of the first row are the same to the letter, so what they prove did not move.

Open points: `TODO.md`, "The Language, a Round of Repairs".

## The Same Numbers on Every Machine: NaN, and No Fused Products (2027-01-01)

- **What was wrong:** x86-64 sets the sign of the NaN it makes, AArch64 does not, WebAssembly leaves it open. The language had always said that nobody may see that, and three places showed it: the bytes with which a global starts (folded by the compiler's own processor), the new natives `f64_bits` and `f32_bits`, and a NaN as text. Now a program knows one NaN. The arithmetic is as fast as before: the pattern is chosen where the bits are looked at.
- **What was found beside it:** the products of `mat4` and `quat` had another last bit on AArch64, because GCC joins a product and a sum into one rounding there. A list of files that must not do so had been kept by hand; these two were not on it. It is a rule for the whole project now.
- **Lesson about a red light nobody reads:** the nightly arm64 run was red from its first night. Each night named another seed, so it looked like a new fault each time; it was one. A job that has never been green says nothing when something new breaks.
- **Lesson about the fuzzer:** its result held a float times sixteen, as a whole number. A wrong last bit could not be seen in it. With the bits themselves in the result every rounding counts.

Open points: `TODO.md`, "The same numbers on every machine".

## Slim Bundles (2027-01-01)

- **What is new:** a game of several files is delivered without the spaces its lines begin with, a tenth of its text. Cairnlight has 190,000 of 1,048,576 bytes free again (125,000 before). Whoever opens, copies, downloads, shares or imports a game sees the files as their authors wrote them, to the byte.
- **How the spaces come back:** a rule that goes by the open brackets is right for all but 167 of our 134,000 lines. Those stand in the last line of the text: 398 bytes for 29 games. A rule alone would have asked every author to write as the rule does; a list alone would have cost as much as it saves.
- **What it does not give:** much speed. Cairnlight's text is read into words in 10.6 ms instead of 12.4, of some 250 ms for the whole start (the least of 16 runs on a PC); and packed for the way the text is only 3 per cent smaller. It is about the limit.
- **Lesson about measuring what "must" be faster:** at first the shorter text was read slower, 14.9 ms. The list of words had room for one in three bytes, and without the spaces two games have more than that, so it was copied whole into a larger one. One number in `src/lexer.cpp`.
- **Lesson about a rule that is published:** texts that are signed today are read with it in five years. So the mark carries a number, the test holds a text from the first day, and the rule has a bound (51 spaces), since a text can also be written by somebody who means harm.
- **Lesson about readers:** finding who reads a bundle was as much work as the code: seventy tests and tools read one, many of them for lines with their indentation, two places on the page showed a game of several files as one long text, and the import refused the three largest games for having more than 32 files.

Open points: `TODO.md`, "Slim bundles".

## The First Minute of Every Game (2027-01-01)

- **What is new:** somebody who starts a game for the first time is told which button begins, what the game wants, and after a loss what it was. 21 games were repaired, each in its own manner and without a change of rules, scores or saves; the new lines go away once the thing was managed.
- **How it was found:** every game was played three ways: nobody at the buttons, a newcomer who walks and presses A, and a reader who does what the words say. The third one found the two worst faults. In Cinder Run a sign asked for a button that did not count yet; in Ridge Run nobody who only holds the gas passes the first steep hill.
- **What keeps it so:** a test that reads the screen as a person does, letter by letter, over all games. A new game has to say how its run is lost and which words say so.
- **Lesson:** a sign is part of the rules. Whoever obeys it must not lose by it, and it has to stand long enough to be read.

Open points: `TODO.md`, "The first minute of every game".

## The Same Cart in Two Windows (2027-01-01)

- **What is new:** a cart can be open in two windows. What is typed in one appears in the other and runs there, so the code can stand in one window and the game in the other. Typed in both at once, one text stays and the other is kept; one line says so and brings it back.
- **Lesson about looking before writing:** it is not enough. Two windows are two programs, each with its own view of the storage: both looked, saw nothing and wrote, eight times out of eight. The text that lost arrives a moment later as news, and that is where it is saved.
- **Lesson about "did you know my text?":** without an answer to this, every window has to keep a copy of everything to be safe, and somebody with one window drowns in copies. A record of a hundred bytes beside each text gives the answer, also days later.
- **Lesson about tests with chance:** the plain cases passed at once. Random windows that sleep, are killed and meet a full storage found four more ways to lose a text within seconds.
- **Lesson about promises:** "a frame keeps nothing" was checked with games that have nothing to keep. With a game that has shaders and big saves it was not true.

Open points: `TODO.md`, "Two windows, worlds that do not fit, a frame that keeps nothing".

## Audit of the open boxes, 2027-01 (`docs/todo-audit`)

Every open box of `TODO.md` was looked at again on 2027-01-01 against the code, the history and the CI runs of master. 29 were ticked with their evidence, 521 stay open, ten "not pushed" headings name their pull request. What is open is in `docs/planning/plan_OPEN_2027-01.md`: the twenty most worthwhile, then twelve groups with what each gives the user, its size, what it needs (the owner's device, ears or a decision, or nothing) and which lanes can run at the same time; at the end one list for the owner, shortest first. New open items: the nightly `fuzz-arm64` finding and Firefox in the `window` CI job.
- [ ] Reduce and fix the `fuzz-arm64` nightly finding (seed 28000113) and add Firefox to the `window` job.

## Tests That Clean Up After Themselves, and the Shaky Ones (2027-01-01)

- **What is new:** a test that makes a scratch folder takes it away when it passes and keeps it, with its path printed, when it fails or when `EMBER_KEEP_TMP=1` is set. One small helper for each kind of test (`tools/test_tmp/`: node, shell for bash and plain sh, C++). The helper only removes what a test made itself, in a folder with a unique name directly under the temp directory; it never follows a link and never removes a whole folder in one command.
- **Lesson about a cleanup that is too clever:** the helper is tried against a scratch folder with links to a folder outside, a path that is `/`, empty, the home folder. A control that follows links must empty the outside folder, or the test proves nothing.
- **Lesson about old cleanups:** several tests removed their files by name at the end, also after a failure, and so hid what a failed run had made. Where that was all they did, it is gone.
- **Lesson about shaky checks:** the three that were looked into were each a real cause, not a long wait. The Log link: a compile that ended after the tap took the bubble back to the first error (product, `editor.js`). "Saves again": a press reached a restarted game before its saves were read (test). The run time limit of the shaders: the judgement went by the clock of a machine that may be busy; the pace now reads a clock the test moves (`ShaderGl::test_clock`), and what the test claims about waiting is counted on the fence calls.
- **Next:** the tests that still make folders without the helper (listed in `TODO.md`), the Python tests, and the page of `blobs_check` that did not come up once in eleven runs.

Open points: `TODO.md`, "Tests that clean up after themselves, and the shaky ones".

## The Market's Server and Its Store (2027-01-01)

- **What is new:** scores sent at the same moment all stay on the board, and a player's best is never replaced by a lower one. The boards that are there go on as they are. Every board of our games is in a table that a tool makes from the games' sources. What an administrator decides stands by itself.
- **The store is not a database:** it answers with what it knew a minute ago, and of two writers of one key it keeps one. So what may not get lost is a key that is written once and never changed, and everything that is a list is made from such keys and may be wrong for a moment.
- **A score is its own key:** the whole entry stands in the name of the key, best score first. Nothing has to be read to write one, and a board is one list of keys.
- **No great move:** 38 boards of 50 names would have been two days of the store's writes. The old record is simply one more source that is always read, so there was nothing to move and no moment at which something could get lost.
- **Lesson about costs:** one list of keys for each look at a board would have ended the free plan's 1,000 lists by noon. The plan limits four things, and the one nobody had asked about was the tightest.
- **Lesson about a minute:** whoever writes a record writes all of it, from a copy that may be a minute old. So each record has one kind of writer, and a decision of an administrator stands in one that nobody else writes.
- **Lesson about a test store:** a Map in memory answers at once and is always right, which no store on the network is. The model is 100 lines: late, a minute old elsewhere, with limits of a day, and it can stop at any call.
- **Costs:** an ordinary day of 150 finished runs and 600 looks takes about 430 of 1,000 writes and 340 of 1,000 lists.

Open points: `TODO.md`, "The Market's server and its store".

## Cairnlight: Belts (2027-01-01)
Belts and spouts in the Long Land (`feat/ll-belts`, wave 5, the owner's wish): a crate, a spout, a line of belts, another crate, and it works by itself while one does something else near by. A kiln in between makes bronze of copper, tin and boards.
- **The rule of the stores, the other half:** what rests lies in the land, what moves lies in the game's own block. A stack that goes from crate to crate over the border of two region files moves inside one file. So there is no moment at which a battery that dies finds half of it, and no save is needed because something moved.
- **Lesson about the easy way:** changing the crates in the land at once looked right, for both crates are in one region file most of the time. It breaks where the player joins in: what one takes out of a crate goes into the block, and the block can be newer than a region whose write failed. The state one takes from must be in the file one writes to.
- **Lesson about what was read before:** a review found two ways in which goods doubled, and random play had seen neither. A kiln that used some of its copper marked its entry as changed, and the step of that entry, read two lines before, was then written over the mark. And a list of bundles, at most four ticks old, still named one that had just been taken up. Read after everything that can change it, and ask for the thing that is in hand before the land. Random play finds what it plays: kilns that are fed, lit, dug and slept beside are now in it, and the first long run of it found a third fault: "there is none" is no answer while a piece of land is still waking.
- **Lesson about costs:** the first version looked at every good on every belt every fourth tick and cost 33,000 units a tick with 32 lines. Now a good is looked at when its time has come (a wheel of 64 ticks) and its cell is found by its number: 9,400, where 6,000 was the aim. A branch nobody takes costs its units all the same, so the seldom things moved into functions of their own.
- **Lesson about the picture:** the slats must go exactly as fast as what rides on them, or one sees it at once. The speed became a number of the console's block flags and not a second picture of the game.
- **Lesson about the night:** a moat of belts does not stop what walks faster than a belt. It makes the cold ones slow, and whoever does nothing behind it is struck all the same.
- **Next:** cords, plates, pulls, the lift and the bells, for which 53 to 60 are free.

Open points: `TODO.md`, "Cairnlight: belts and spouts".

## Cairnlight: Cords (2027-01-01)
Cords, pulls, plates, the lift and the dusk eye in the Long Land (`feat/ll-cords`, wave 5): a door that opens before one and shuts behind one, lamps that light themselves at nightfall, a lift up the cliff, a line of belts one can stop.
- **The rule that carries it:** keep the cause, not the effect. The number of the pull's block is the truth; cords, lamps, doors and points are told. Nothing about a net is saved, and whatever went wrong between two files (a battery, a write that failed, land that slept) is put right by telling everybody again when a source comes near.
- **Lesson about gates:** the wish for two switches on one lamp is the first thing that seems to ask for logic. A rope has the answer: who pulls at one end moves the other end, too.
- **Lesson about lifts:** the two marks need no block and no setting. The cord beside the shaft is the way, and its ends are the marks.
- **Lesson about things that run for ever:** the only one that was left came from a heap that lay half on a plate and half on a lift. Taking whoever stands on the edge to the middle is what a player wants anyway, and it ends the circle.
- **Lesson about "is it pulled?":** a cord shows the state of its net, a pull and a plate show only their own. One place asked the picture where it had to ask the net, and random play needed 45 rounds to meet it.
- **Lesson about work that is spread over ticks:** what was looked through in one tick and written in the next may have changed in between. A net writes only where a cord still is. And a control must not hang on what a seed happens to do: the scene that shows the fault is played before the random rounds.
- **Next:** sounds and weather of wave 5; the old belt works of wave 6 as the place where one meets belts and cords.

Open points: `TODO.md`, "Cairnlight: cords, plates, pulls, the lift, the dusk eye".

## Cairnlight: What the Slag Is Good For (2027-01-01)
The last three kinds of fire of the Long Land have a question of their own (`feat/ll-slag-2`), and slag and clinker have work to do.
- **A question is a sight, not a list of steps:** slag glows round the bowl, water leaps over it, sand runs back into the stair. What to do about it follows from what these things do everywhere else, and there are three ways each.
- **Lesson about the quick way:** the bucket of slag lit its tower in nine seconds, without water and without a flame, and was the best in every place. Counting seconds alone did not show what it cost, because it cost nothing. Now the gift of such a tower waits until somebody has cooled it, and the three ways are chosen about as often.
- **Lesson about a draft:** in the older draft slag beside the bowl lit it by itself. Any block put down near the rim sets the slag going, so the tower would have lit itself. Play a rule in the real land before writing the next one.
- **Lesson about a test's own fault:** the bot that digs took "a block was dug" for "the block I meant was dug", and one pool in four stood for ever. A bot must ask for what it wanted.
- **Lesson about clocks:** two conditions of "every so many ticks" on two clocks can miss each other for ever. 32 and 30 share the factor 2, so after a death that moved the clock by an odd number the lands gave no hint any more.

Open points: `TODO.md`, "Cairnlight: what the slag is good for".

## Cairnlight: Fast Land (2027-01-01)
Ten blocks a second on rails, with the horizon made ahead, and a later start that does not read the text again (`feat/ll-fast`, wave 4).
- **Lesson about a budget that was too small:** the plan had worked out how many far cells a tick are needed on the diagonal and how many units that costs, and asked for more units. The number of cells was the thing to look at: a view is round, the map was filled as a square, and the corners nobody can see were a third of the diagonal's work.
- **Lesson about order:** nearest first is right for what appears, and wrong for what it costs. A rule that remembers what is near a place wants its questions side by side. By distance alone the round cost more a cell than the square had; in shells of four cells, each along its arc, the same cells cost a tenth less.
- **Lesson about measuring first:** by units the rule was everything. By the clock two thirds of the far map's time went into a sweep that had no units at all: the shade of far hills, twenty places far apart in memory for every cell. Row by row it costs less than half.
- **Lesson about what is sent:** the largest waste was not the whole piece for one block but the piece on its way: empty, then with its blocks, then with its light, three times each.
- **Lesson about a test that was written too late:** the first round map had a hole. Its list ends at 123 cells, and it said "all nearer than 124". Nothing showed it but the check that asks every cell, and that check had been written and not run.
- **Lesson about trust:** a checksum proves that a file is whole, not who made it. What is run without the front end's checks needs a key that does not lie beside it.
- **Next:** the handheld's numbers; then the sun map, which is sent whole all day.

Open points: `TODO.md`, "Cairnlight: fast land, carts at ten, a quick later start".

## Cairnlight: The Voices of the Lands (2027-01-01)
Each of the eight lands has its own tune, its own sounds and a small creature (`feat/ll-voices`, wave 5): whoever shuts his eyes knows where he stands.
- **The idea that carries the music:** eight modes of one scale. Every land begins on another note of the same seven, so each has its own colour and every border fits. The tune of the next land waits in the console's queue for a bar line while the lanes sink; nothing is ever cut or begun anew.
- **The idea that carries the sounds:** one door. Every sound of a place asks the same function, and that function knows how loud everything is that sounds just then. So no list of what may meet has to be right.
- **Lesson about an edge:** every note of the console began within three thousandths of a second. That is right for a jump and wrong for wind, and no number of short notes hides it. The console has notes now that swell and go.
- **Lesson about costs:** a loop and a function are paid for as a whole, with the branches nobody takes. The four loops over the creatures carried the drawing and the thinking of all nine kinds in their bodies, for sixteen places, also where nobody was. Taken out into functions, a land with four new creatures costs less than it did without them.
- **Lesson about dice:** the sounds use a hash of their own clock. With the game's dice the same player would have met other creatures whenever the wind blew.
- **Next:** the owner's ears.

Open points: `TODO.md`, "Cairnlight: what one hears, and who lives there".

## Cairnlight: Water That Lives (2027-01-01)
The owner loved the new water and wished for more life in it (`feat/ll-water`). Rivers drift along their bed, rings spread where something happens, a rowed boat draws its wake.
- **A river needs a rule, not a slope.** All water of the Long Land stands at one height, so nothing in the land says which way a river runs. Any order of the marches will do, as long as it is one order for all: then no meeting of rivers swallows or makes water. The fire farther east on the left gives one that can be said in a sentence and even helps: rivers run south.
- **Lesson about flowing patterns:** pushing a pattern along a bending way tears it. Looking upstream for a few seconds and beginning anew does not, if the ripples lie down round that moment, and where the run is 0 it is the still water to the pixel. The seam at a river's mouth was not repaired, it cannot arise.
- **Lesson about the size of the text:** the first version did the same with 12,600 bytes; 6,000 were allowed. Asking the rule of the land for its own border instead of working it out again made it a third as long and ten times as exact (from 86 to 99.6 of 100 steps on water).
- **Lesson about rings:** a list with a bit for every square they reach was quicker to draw and twice as long to write. Six rings and one box round them all are enough.
- **Lesson about the chip:** two looks that fade into each other cost 1.7 ms a picture, one look with a calm band is as good and cost half of one. What paid for the rest was asking the sun's shadow in one place for land and water, and the ground under the water only near by.
- **Lesson about measuring:** how long the chip builds a program is measured with one program a start. In a cart with four to six of them one took 20 to 29 s, another one each time; alone they all take 6.
- **Next:** drops in the air and mist over the water, with the weather.

Open points: `TODO.md`, "Cairnlight: water that lives".

## The Glow in Few Stages (2027-01-01)
"If possible, we should make all of that into shader stages to make everything as efficient as possible" (the owner, about the screen's look). It was on the chip already, and that was the trouble: in seven passes, and every pass costs a handheld's driver half a millisecond of the processor (`perf/halo-cpu`).
- **The plan asked for the opposite.** Step 2 of the ARM plan wanted the glow on the processor, and by its numbers that was right: 4 ms a picture less. Since then one dispatch had taken the place of the passes on the one handheld it was measured on, and was cheaper than both. The first measurement of today's program showed it, before anything of the plan was built.
- **A chip is asked, not looked up, and not without being told to.** The dispatch had been held back from every other driver, because nobody could try them. The program can try it by itself now, with a note on the card that is written before and not after: what a start finds unfinished is not tried again. For the first package that only happens where somebody asks (`EMBER_HALO=try`): every other driver keeps the programs of its seven passes (the calls around them are new for all: `EMBER_HALO=flat` is the way out).
- **Lesson from the review:** the old way was thrown away when the new one was better, and with it the one thing known to work on a driver nobody here can try. A new way needs the old one behind it: dispatch, three passes, the seven of 2026, the flat screen. Each start says before what it does, and whatever hangs costs the player one start (`fix/halo-safe`).
- **Seven passes were a habit.** Each did one step of a recipe. The steps are sums, and sums of sums are sums: worked out before, with the edges as they were, they fit into two. The picture came out nearer to the reference, because it is rounded less often.
- **Lesson about small uploads:** sending only what changed saved nothing at first. A call costs the driver as much as half a picture, so many small calls are a large one. One call from the first changed row to the last is the whole trick.
- **Lesson about a menu:** the costliest thing on the menu was twelve sparks of one cell each. They took turns, so that every tick had a new picture. Moving together they are as fast, and the chip sleeps for two ticks of three: 3.8 ms of the processor became 2.0. What a game moves matters less than in how many ticks something moves.
- **Lesson from the second review:** a rule that only goes down ends at the bottom. The first trial took every start that ended early for a fault, and so a slow card or a few power switches would have led a healthy handheld to the flat picture, for good and without a word. Who notes failures must also note what else could explain them, forgive the first, and have a way up (`perf/halo-trial`).
- **Next:** the trial on the two ArkOS handhelds, by hand; then for everybody; and the title screens.

Open points: `TODO.md`, "The glow in few stages".

## The Sound Thread of the Handheld (2027-01-01)
The two games that are played most paid nearly a quarter of a core for their sound. They pay a third of that now, and sound the same (`perf/sound-thread`).
- **Where it went:** a third of the filter was its equations. The rest was work for every sample that is the same for thousands of them, and a generator that carried every number to the stack and back.
- **Lesson about the brake:** the script came first, and the filter took a third of what it took. What was left was the language's, and mending that made it a third again.
- **Lesson about fractions:** an equation with ten divisions may need one. Carry the fraction along and divide at the end.
- **Lesson about proof:** parts were compared one by one, each before the next was touched. So the one tune of 152 that stood out for a while could be explained in a minute: a compressor that tips on a last digit.
- **Lesson about exact tests:** before one is loosened, ask who relies on it. The synth gave the same bits for blocks of any size; runs of frames broke that, the synth's own test was softened, and the music plugin's test, which had built a promise on it, found it a day later. It is exact again and costs nothing one can measure.
- **Lesson about a hot address:** it says where, not why.
- **Next:** the way from our samples to the speaker, which is the larger half now: a thread that sleeps in silence, and no second thread that looks for sound cards.

Open points: `TODO.md`, "The sound thread of the handheld".

## Scoreboards for the Last Two Games (2027-01-01)
Ember Brawl and Wildfire Karts have their global scoreboards (`feat/two-boards`). With them every game has one in which a number says something about the player; `plan_MORE_SCOREBOARDS.md` says why ROOM 404 and Cairnlight have none.
- **A ladder is a distance first.** The score of the cards alone would have put a clean loser above a tired winner, and would have paid for stopping in front of the king. A fight won is worth more than any points, and the number is taken where a fight is won, so there is never a reason not to try again.
- **Lesson about measuring:** the players that were asked for (who presses anything, who reads the signs, who is good) all said the score was fair. The one nobody had asked for, who taps his guard and lets the clock run, got twice the points of the best of them. A board wants a bot that plays for the board.
- **Lesson about honest clocks:** the game said that its clock cannot be cheated, and a test showed that it keeps the ticks when one leaves. Nobody had asked what happens when one does not leave but pulls the plug. The clock has to be looked at after every tick, not at the places where the game is so kind as to save it.
- **Lesson about a time nobody can beat:** a board of times needs its limit at the other end. It can be worked out from the game's own numbers, and stays right when they change.

Open points: `TODO.md`, "Scoreboards for Ember Brawl and Wildfire Karts".

## The picture on the chip: few stages, and depth for later stages (2027-01-01)
The user asked for the whole way to the glass in shader stages. It is there already: palette, pixel cells with their gaps, glow, vignette and the scale to the window are drawn by the chip; the processor draws the 160 x 144 picture of games without a shader, and the border once.
- **Lesson about stages:** on the Mali of the handhelds a small stage costs the processor about 0.5 ms in the driver, whatever it draws. Seven stages for the glow cost 5 ms a picture more than one compute dispatch, more even than working the glow out on the processor. So: everything on the chip, in as few stages as possible.
- **Next:** the dispatch on the ArkOS handhelds behind a trial that remembers its result; then a distance that later shaders can read (`depth(x, y)`), which the block world's picture has already but keeps to itself.

Open points: `TODO.md`, same title.

## Agent kit round 4 (2027-01-02)

- **What is new:** `init` lays down a game in seven files (main, player, world, levels, art, hud, music); two new skills, `ember-music` (how a good tune is built, tunes to copy, cues, sound effects) and `ember-look` (five ready shader looks with pictures); the way of working starts with a plan and ends with a list every game goes through, with pictures.
- **Why:** the owner's first game made with the kit was one file, its music poor, with no shader, and the editor did not see the tune.
- **Built:** kit 1.5.0: a starter game in seven files, the skills `ember-music` and `ember-look`, `music` (notes as a picture, weak points in words), `login`/`publish` (device code, a pass for one game and one hour, the person's yes on `/agent/login`), `link` writes a play page, the `/agent/` page shortened with two games made this way. A link game keeps its saves.
- **Open points:** `TODO.md`, "Agent kit round 4" (round 3 of the trials, the editor gap for reverb/glue/send/pad, the login page reviewed).

## Agent sign-in repairs (2027-01-02)

- **What is new:** kit 1.5.1. The agent sign-in holds up against a stranger and a busy address: made-up input costs no KV write, delete or list; every limit is a counter of its own; the codes of agents have their own count; the page says who is signed in, knows names that wait for review, and may not be framed; the kit refuses a site nobody agreed to and keeps its pass out of git and away from tests.
- **Open points:** `TODO.md`, "Agent sign-in repairs" (a second look, the account menu link, the `ember-music` skill after the Music tool change).


- **Limits for shaders (2027-01-02):** 32 shaders and 1 MB of chip text in a game, the console's own names closed to games, builds counted; the Market asks the same.

## The Console Page, Laid Out Anew (2027-01-02)
The editor page had grown by addition: two rows of buttons that wrapped, a Share menu with twenty entries in five groups, a Publish form with ten fields that spoke the server's language. It was planned anew from what a person wants to do, and the old parts were taken out rather than covered.
- **Lesson about menus:** most of the old buttons were answers to "where do I put this?". Asked the other way round (what does somebody do here?), three places were enough: the game (its name), the tools (tabs), giving it away (Share).
- **Lesson about forms:** eight of the ten fields of the old Publish form could be worked out. What is left are the four things only the author knows.
- **Lesson about messages:** the sentences for refusals are tested against the servers' own source. The test found ten answers without words on its first run.
- **Lesson about page checks:** they had pressed things behind the page (`select.value = ...`, `panel.open = true`). Rewritten to press what a person presses, they found real faults at once: a link in the Log that did not bring up the code, a game opened under the name of the one before it, Copy link offered for a link that no browser takes.
- **Next:** Android's Back button for dialogs, a phone held sideways, a calmer first look at Music.

Open points: `TODO.md`, "The console page, laid out anew".

## The Music Tab Knows Every Tune of a Game (2027-01-02)
Agents write music as `music(r"""tune NAME ...""")` in a function of their own, and use all the engine can do. The tab only knew what it had written itself.
- **Lesson about two readers of one format:** the tool's copy of the engine's reader had fallen behind by five words, and nothing noticed, because both were only tested with the tool's own tunes. The list of words is now taken out of the engine's source by the test.
- **Lesson about writing into somebody's text:** printing it anew is easy and loses what one did not know was there. Comparing what the tune said before with what it says now, and changing only those words, keeps the rest without having to understand it.
- **Lesson about a second player:** the tab had its own, and it had fallen behind as well. Now a second console plays the tune (16 ms to make, 32 MB), and there is nothing left to keep in step. Comparing the two found an old fault: a section that says nothing about the bass was printed with a triangle.
- **Next:** knobs for the pad, the reverb and the glue.

Open points: `TODO.md`, "The Music tab knows every tune of a game".

## Agent kit round 6: time, looks, puzzles (2027-01-02, `feat/agent-kit-6`, kit 1.6.0)
From the third trial round (two games made and published by agents alone; 56 minutes each, 26 soak calls of 4 runs for one game).
- [x] `soak` plays its runs in several processes (`--workers`, default the processors here, at most 8), 40 runs by default, and says "enough: 40 runs without a fault; again only after a change of rules" or "not enough yet". The skill puts the soak ONCE at the end.
- [x] `play` notes when the same pattern covers 70 percent or more of every picture, and when the last picture is almost one colour; ember-look has "A picture needs a PLACE" (horizon or ground, near and far, one thing that moves by itself).
- [x] Puzzle levels: `puzzle/solver.mjs` (breadth first, one number per state, par, limit) and a recipe: levels are made, solved and sorted by the solver, the test plays each solution in the game (`console_puzzle_solver`).
- [x] `publish` says on the real site "your friends can open this link"; a Market on this computer says the link opens only here.
- [ ] Round 4 (coordinator): whether `check` can warn when a game has one tune for everything or none at all.
- [ ] Soak is still slow per run on a busy machine (the engine's own tick is the cost); a faster tick for soak (no drawing between the frame hashes) is the next lever.
- [x] (round 6, later) `check` warns about tunes (one for everything, none played, all started in one place) and about a score that is never sent to the scoreboard; `soak` takes the time as its measure without `--runs`.
- [x] (round 6, boats and post) `check` says "No @shader in this game" (and `play` names the flat area: one colour over 35% of every shot); ember-look: the hero is recognisable, `play --crop px,py` cuts it out at 4 times; a pretend scoreboard (`play --board on|full|empty|broken`, `game.board()`, `game.sent()`) so that sending and showing can be tried; skill: look at the published page before `logout`; a theme that returns (`tunes/theme.ember`), stories (`story/dialogue.ember`, `story/readers.mjs`, B skips only pages already read), and `play` says "nothing new to see or hear from tick A to B".
- [ ] `// @board` lines (pars, feat/boards-for-all): when they stand, the scoreboard section of the game-maker skill changes (time kinds, no more "100000 minus the time"), `check` warns about a board without a line, `publish` prints `cart.boards`.
- [ ] Later kit: `music --wav` through the console itself (`EP.MusicEar`, feat/music-listen 9c23ad88), see TODO.md.

## Agent kit round 7: drawing, words, loudness (2027-01-02, `feat/agent-kit-7`, kit 1.7.0)
From round 5 with the smallest model: both games finished and published; what was weak was drawing.
- [x] A box of twelve figures of our own (`ai-skills/ember-look/art/`: person, runner, bird, fish, sailboat, ship, car, robot, ghost, tree, house, lamp; 2 to 3 frames, outline, tones), `palette.ember` with `art_palette()` and `art_map` to recolour, one sentence in each on turning it into something else; not in the game until copied and imported. `title.ember`: big two-row lettering with a shadow.
- [x] `play` puts the hero (the pair of globals `px,py` on the screen, else the middle) at 12 times its size in the last cell of its sheet by itself.
- [x] Words: `play` finds the console's letters in its pictures (`findText`) and says when a long line of text stays in every shot, and when small text stands on a moving ground without a plate or an outline; rules in ember-look.
- [x] `music` measures the mean level of each tune (as the kit plays it) and says QUIET or LOUD against the tunes of our games (-27 to -15 dB).
- [ ] The hero from the sprite drawn most often near the middle needs a draw-call record in the engine (the kit only sees pixels and globals); today it is the globals or the middle.
- [ ] pars' `// @board` words (see above).
## Listening, Back, and a Phone Held Sideways (2027-01-02)
Three small things that were each in the way every day: a tune that sounded otherwise in the tool than in the game, a Back button that left the page, and a handheld that used half of a phone held sideways.
- **Lesson about the history of a page:** an address written while an extra entry is on top is written into that entry only, and going back brings the old one. Whoever adds entries has to carry the address too; a check that only asked "is the dialog gone" did not see it, one about something else did.
- **Lesson about thumbs:** a button that leaves the game must not lie where a thumb rests, however good it looks there. The corners over the hands are free; the ones under them are not.
- **Lesson about ways in:** there were eight ways to open a game and each tidied up after itself, or did not. One function that says where the person stands afterwards is shorter than all of them, and the check walks every way.

Open points: `TODO.md`, "Listening, Back, and a phone held sideways".

## Functions the Interpreter Did Not Decode (2027-01-01)

- **What is new:** games that hand small structs to their functions are as fast on the interpreter as all others. Such a function had become slower than before the rewrite, up to 2.4 times.
- **Lesson about counting what runs:** the rewrite was checked with "every function that the carts run is decoded". True, and no help to somebody who writes another game. The count now takes every function of every cart and of the language tests, whether it runs or not, and fails at the first one that is left out.
- **Lesson about falling back quietly:** a way back that is always right is never noticed. It has to say how often it is taken.

Open points: `TODO.md`, "Functions the interpreter did not decode".

## The Fast Machine Code on Every Handheld (2027-01-02)

- **What is new:** the program for handhelds runs games with the lean machine code (level 2) by itself. A tick takes about half the time: Ridge Run 1.28 to 0.57 ms, Wildfire Karts 1.35 to 0.60. The games are the same, picture by picture. Who wants the old way writes one line into `ember.conf`; a game that crashes goes back by itself.
- **Why only now:** it was ready on 2026-12-23, and the plan had written down before what must be true first. The list took ten days, and working through it was worth more than the switch: see `docs/planning/plan_ARM_SPEED.md`, section 12.
- **Lesson about random programs:** they only test what their author thought of making. Ours had made millions of programs, and not one struct above about 200 bytes, so a whole kind of instruction was never written by any of them. Ask of every generator: which limits of the machine does it never reach? Those go into the list of `gen_far.py` and `gen_limits.py`.
- **Lesson about a second judge:** the table of cases found what it was made for. What nobody had thought of was found by the reader of the finished machine code, which knows nothing of the table.
- **Lesson about a bench:** a script that reads a value the program does not print reported "0 ms, none slower". A missing number must be a failure, never a zero.

Open points: `TODO.md`, same title.

## Open Points From "The Twenty Most Worth Doing" (2027-01-02)
Four points of `docs/planning/plan_OPEN_2027-01.md` and some small ones (`fix/open-twenty`).
- **The handheld's sound** was named twice by the user in December, as chunky and as duller than the web's. Measured again over whole games, both are over: every note starts at its own sample, and the handheld is within 0.2 to 0.4 dB of the page in every game of ours. What was left was only to be heard in tunes that other people write, and in a game that stumbles. Both are repaired.
- **Lesson about old lists:** of three entries that read like work for days, two were done and one half done; the same for five points of the command line. Measuring came first, and it also showed that the page, which was the model, is the less even one of the two today: its notes start when its loop comes round.
- **Lesson about a limit set by speed:** the handheld filtered one lane because a lane took 45 % of a core. Three weeks later a lane took 1 to 4 % (counted under QEMU), and the limit still stood. A limit that comes from a cost should be looked at again when the cost falls.
- **Lesson about a lock:** the game's thread waited for the sound thread's lock. Nobody has to wait who only wants to leave a note: an inbox that is emptied where the waiting one would have been let in keeps every sample as it was.
- **Lists and maps** run as 32-bit WebAssembly in a test now, whole, with every fault of the store's own. The store was right; the WebAssembly command line did not know lists and maps at all.
- **More machines for the same tests:** the console on ARM64 under QEMU, Ember Window in Firefox.

Open points: `TODO.md`, "Open points from 'the twenty most worth doing'".

## The First Thing One Sees: Titles and the Start Menu (2027-01-02)
A walk over the live page began where a player begins, and found two things no test had looked at (`fix/title-words`).
- **The line about the scoreboard** lay over the game's own words on four titles. Each game now says where it stands, and a test follows every word of every title through cursor, camera and text size and tells which two lie over each other.
- **The start menu** began on the Market, so the first press of A did not start a game. It begins on the game played last, and its words are for people.
- **Lesson about a shared line:** the same place for all games was chosen when the line was new and has been wrong since the first title that wrote something there. What a shared part draws needs a place from each game, and a picture of each.
- **Lesson about states:** three of the clashes show only after somebody has played. A title is looked at twice: as it is the first time, and with the widest numbers and all rows.

Open points: `TODO.md`, same title.

## A Stranger's Walk over the Live Page (2027-01-02)
All checks were green, and a walk of an hour over the live page found ten things.
- **Lesson about checks and eyes:** the offer to install covered the whole bar of a phone. Its check listed what it must not cover and the bar was not on the list, because it stood there on purpose. Nobody who wrote the page had met it, for it comes after half a minute and only on the live site.
- **Lesson about first pages:** the page explained what a game cannot do before it said how to make one. Four steps first, the rest after.

Open points: `TODO.md`, "A stranger's walk over the live page".

## Boards of Times and Names of Boards for Every Game (2027-01-02)
A game from the community says at the top of its text what its scoreboards count and what they are called, as our own games do in the table (`feat/boards-for-all`; decisions in `docs/planning/plan_MORE_SCOREBOARDS.md`, section 6).
- **One line for each board:** `// @board main time "BEST TIME" from 900`. Times and "the fewest is the best" are possible, the Market's page shows the names as a list and writes a time as a time, and the practice board does the same before the game was ever published.
- **Lesson about a changed meaning:** it was not enough to begin a new list when a board turns from points into times. Players keep the older version and go on sending the old numbers to the same name, so a score now has to come from a version that knows the new meaning.
- **Lesson about a list everybody reads:** what is kept with every game is not free to send with every game. The list of all games has a limit to its size in every player's program, so the boards stay out of it.

Open points: `TODO.md`, same title.
- [x] Kit 1.7 boards (`// @board` words of feat/boards-for-all, 8d6ed0b0 merged): game-maker skill text (put the lines first, time is ticks, no "100000 minus"), `check` hints (a board the game sends to with no line, a wrong line the Market would refuse, "big number minus the time"), the pretend board follows the lines (lowest first for time/fewest, refusals, status 3), `play` lists the refusals, board_words.js in PAGE_FILES, `publish` stops on a line the Market would refuse and prints the page's hint and the boards. Not tried end to end: publish to a live Market (no test Market holds a pass here).

## Agent kit round 8 notes (2027-01-02, `feat/agent-kit-7`, kit 1.7.1): what round 6 showed
- [x] The ground: `ember-look/looks/ground.ember` (snow, water, sand, grass, stone, sky; three palette colours; a speed), in the starter of `init` (the air between the trunks), one line in the game-maker checklist; `check` asks "Ground: flat or shader?" with the answer; `publish` asks again and goes on only with `--flat`.
- [x] The hero cell: `// @hero sx sy` (two globals with the screen place), else globals that are on the screen and not over empty ground, else the thing near the middle that holds still while the rest changes; never an empty cell: "hero: NOT FOUND" and the way to say it.
- [x] Taught: turns, a ghost and no game over for children; a test that presses every direction after every other for walking figures (the flashlight that pointed the old way); an `import` line takes no comment after it.
- [ ] More kinds of ground (lava, ice, void) and a per-kind look of the same three colours; a title that uses the ground.

## The web console: what a player waits for (2027-01-02, branch `perf/web-runtime`)
The user, 22 December: "What can we do to optimize our web runtime?" The three steps that were left of the five are done or decided: `docs/planning/plan_WEB_RUNTIME.md`.
- **For a player** (measured in a browser slowed down to a phone; seconds until Ridge Run can be played): a phone on 4G 10.0 to 7.5 at the first visit, 7.0 to 1.7 at the next one, 6.5 to 2.5 at the first visit after an update of the site. Cairnlight, the largest: 14.7 and still 14.7 at the first visit, 8.4 to 3.5 at the next, 8.9 to 5.4 after an update. That is the page online on 2 January against the one after it, by turns, as the public host serves them. The first seconds of play no longer stutter.
- **Corrected on 2 January:** this entry said 3.2 to 2.3 for the next visit and 6.7 to 2.2 after an update (cheap phone 5.7 to 2.4 and 15.1 to 4.1). Both sides of those had the offline worker installed, and no visitor of the public site ever had it: the host refused it from 15 December on. It also said 8.2 to 4.2 and 13.8 to 7.9 for the first visit, from an earlier day and an earlier page; for Cairnlight that did not hold.
- **Lesson about test hosts:** ours answered more kindly than the real one, so every check was green while the worker reached nobody. Rules copied from the real host, and one look at the real site after every go-live.
- **How:** the program is a file of its own that the browser compiles while it arrives; nothing else uses the line before the first picture; less to fetch; and what a start works out about a game is kept.
- **Not built, with numbers:** the console in a worker. It helps only when the page around it is busy, and a player's page is not any more.
- **Lesson about measuring a slow line:** the browser's own slowed network gives every part of a page a line of its own. The worker that took the line from the program the player waited for was invisible until both went through one.
- **Lesson about what is measured:** every measurement of a start ended with the first picture, so nobody saw that the game then stood still for as long again as its compile had taken. The question "when can I play?" found it in an hour.
- **Lesson about old plans:** the list had the worker before loading because a tick took 7 ms when it was written. The step before it had made that 0.05.

Open points: `TODO.md`, "The web console: what a player waits for".
- **Drafts (2027-01-02, in work):** one short link for a game in the making, in no list, gone after 7 days (docs/planning/plan_DRAFTS.md).

## The Sign of a Game That Is Coming (2027-01-02)
Whoever opened a link to a published game saw the start menu for seconds, and then suddenly the game.
- **Lesson about "it needs a sign":** before drawing one, look what is waited for. 31 pictures were fetched one after another, and the game had to wait for the last of them. With the order put right most openings take under a second, and the sign is for the slow line it was meant for.
- **Lesson about bars:** bytes alone are a bad measure. On a second visit the program is there at once, and the bar would have stood at nine tenths while the Market was awaited. Waiting for an answer counts as a share too.

Open points: `TODO.md`, "The sign of a game that is coming".

## Whose Game It Is, on Every Browser (2027-01-02)
- **Lesson:** a list that shows what lies in this browser must not say "nothing" about what lies elsewhere. The sentence was true for the storage and wrong for the person. The same mistake stood in three more places: Publish offered a new game, My games asked "which of your games is it?", and the Market offered a remix of one's own game.
- **Lesson about two copies:** "newer" cannot be told from clocks. What can be told is whether each side still is what it was when they were last the same, so that moment is kept as two hashes.
- **Lesson about the installed app:** a link without a target takes the place of the app, and there is no address bar to come back with. Tried with a really installed app, not with a picture of one.

Open points: `TODO.md`, "One's published games on every browser".

## The Card of the Keys (2027-01-02)
- **Lesson:** the card was a table of everything the console can do, and grew by a row with each thing. What a player needs is what THIS game reads, and the code says it: a walk over `btn()`, `btnp()` and `stick()` knows the buttons of every game of the page.
- **Lesson about places:** a card fixed to its button goes where the button is, also out of the window. It now asks for the free side: beside the handheld, under the picture, beside it.

Open points: `TODO.md`, "The card of the keys".
