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
   self-hosted compiler (by-ref capture remains gated on GC integration).
5. **The ember-written ember lexer/parser/sema** ✓ shipped 2026-07-11 —
   all three stages ported to ember (`self_hosted/lex.ember`,
   `parse.ember`, `sema.ember`), each validated against the C++ reference.
6. **The ember-written ember codegen** ✓ shipped 2026-07-11 — emits x86-64
   and ARM64 from ember (`self_hosted/codegen.ember`) + the `call_raw`/
   `make_executable` execution natives. **The self-hosting milestone is
   reached**: `full_pipeline.ember` compiles + runs ember end-to-end.
7. **Subset → full language** (ongoing) — slices `T[]`, `for-each`, `defer`,
   `try`/`catch`/`throw`, and non-capturing + by-value capturing lambdas are
   now shipped across all 3 ABIs; remaining surface is by-ref captures,
   coroutines/`yield`, annotations, cross-module linking, and the IR backend.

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
  non_serializable (falls back to the tree-walker). The general `iterable()`
  hook surface is documented below (only the array case is implemented now;
  map and host collections are the follow-on).
- **`match` (pattern)** ✓ shipped 2026-07-11 (Tier 1, v1 form) —
  `match (expr) { pattern => body, _ => default }`. Patterns: integer/bool
  literals + `_` wildcard. Each arm is a separate branch (no fallthrough, no
  break). Body can be a block or single statement. The IR backend marks
  functions using match as non_serializable (falls back to the tree-walker) —
  `src/thin_lower.cpp` treats `MatchStmt` the same as `ForEachStmt` for Stage A.
  Struct destructure + guards are a later refinement.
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
  space setup. The IR backend falls back to the tree-walker for coroutines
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
- **Namespaces** - **✓ SHIPPED** (Tier 6). `namespace Name { fn... global...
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
  1. **R1 Register allocation** (per-block local → CFG-aware linear-scan) — **SHIPPED.**
     Fixes the BinExpr per-expression spill + the CallExpr arg stash; handles
     cross-block SSA phi VRegs via backward CFG liveness. Stage 1 → 3.
  2. **R-loop LICM** (loop-invariant code motion) — **SHIPPED.** Fixes
     loop-invariant exprs re-evaluated per iteration. Stage 1 → 2.
  3. **P1 Peephole** (redundant-guard trimming + `setcc;movzx`) — **SHIPPED.**
     Per-site byte savings on div/overflow/bounds/call-target guards. Stage 1 → 2.
  4. **I1 Instruction selection** (smart immediate forms) — **SHIPPED.**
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
  pattern (which ember has) is the C-style answer, not virtual methods.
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
  — full language parity + self-hosted ARM64 codegen + coroutines.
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

## CLI tooling (Family A shipped; B shipped; C TODO)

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
  sema-only, expect OK; everything else → parse-only, expect OK. It reuses the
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
separate sub-registration functions, still future).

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
