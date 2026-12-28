# ember - safety & sandbox spec

Detail doc for ../planning/DESIGN.md Section 5. Every "what happens when X goes wrong"
case, the shipped safety boundary, and explicitly deferred mechanisms.

Code written before the December 2026 audit may now be rejected by the compiler,
the `.em` loader or the CLI policy flags; see
`../MIGRATING_AUDIT_2026-12.md` for each change with a before/after.

## 1. Threat/trust model (explicit, so nothing is assumed)

- **Script source is untrusted-but-not-hostile-network-input**  - 
  the target use case is game mods/gameplay scripts, not sandboxing
  arbitrary internet-supplied bytecode against a malicious author
  trying to escape the process. Goals are: (a) a buggy script cannot
  corrupt host memory or crash the process, (b) a buggy or slow
  script cannot hang the game loop forever, (c) a script cannot call
  host functionality it wasn't explicitly given access to. Goals are
  **not**: defending against a script author who has also compromised
  the host binary, or side-channel/speculative-execution-class attacks.
  This scope matches the surveyed native-JIT language's and AngelScript's actual guarantees
  (../RESEARCH_NOTES.md) - we are not claiming a stronger sandbox than
  either.
- **Native functions are trusted.** Once a host registers a
  `NativeFn`, ember assumes it behaves per its declared signature
  (correct arg count/types honored by the host implementation, does
  not itself corrupt memory). Ember cannot and does not verify native
  function *bodies* - same trust boundary as AngelScript/the surveyed native-JIT language
  bindings.
  *(Note: Ember also ships an AOT WebAssembly emitter, `ember emit-wasm`, via
  `src/thin_emit_wasm.cpp`, and `ember_cli` passes `console_free = true` to
  `ext_io::register_natives` so `print`/`println`/`print_i64`/`print_f64` run
  without `--ffi` while file/path/dir/process/`read_line` remain `PERM_FFI`-gated.)*
- **`.em` bundles are a DISTINCT, STRONGER attack surface than script source (F2,
  docs/spec/SPEC_AUDIT_2026-07-10.md F2).** A `.em` module is raw x86-64 native
  code (em_file.hpp `EmFunctionRecord::code`; codegen.cpp finalize `out.bytes =
  cg.e.code`; em_loader.cpp `alloc_executable_rw` + `seal_executable`) that gets
  mapped executable and called with the host's privileges — it is NOT text the
  parser/sema/codegen pipeline validates. v1/v2/v3 `.em` carry a build/abi
  IDENTITY hash (FNV1a of compiler/ABI string literals) + a TYPE signature (sema
  arg-checking), NOT content authentication: a malicious `.em` from the same
  compiler/ABI with valid identity+type-sigs still injected arbitrary x86. **v4
  closes this (implemented 2026-07-10):** a v4 `.em` is the v3 layout + an additive
  Ed25519 signature block; the loader verifies the signature over the content
  (header → name directory) BEFORE `alloc_executable_rw` and rejects on mismatch
  (no exec page published — a tampered `.em` is rejected, not executed). The
  crypto is a vendored Ed25519 (`thirdparty/ed25519/`, public domain); the signing
  key stays OFF the host. **Host trust decision (secure-boot-style opt-in):** a
  host supplies an `EmVerifyPolicy` keyring to `load_em_file`/`link_em_file`. A
  non-empty keyring = SIGNED-ONLY (v1/v2/v3 unsigned modules rejected; v4 loads
  only if its signature verifies against a trusted key). An empty/null keyring =
  DEV MODE (unsigned v1/v2/v3 accepted — the development convenience; a v4 module
  rejected with a clear error, since a v4 module IS signed and running it unverified
  is worse than honest unsigned dev code). **Correction (2026-12 audit, F138):**
  an earlier revision of this paragraph named a CLI `--verify-em-key <path>`
  flag; no such flag exists, and no shipped host (`ember_cli`, the bundler
  stub, the bundler) fills the keyring. A host opts into signed-only mode by
  passing a non-empty `EmVerifyPolicy` keyring itself (`src/em_loader.hpp`).
  What `ember_cli` does control is script `link` policy (F90/F117, D1(d)): a
  script's `link "x.em"` refuses unsigned `.em` modules by default until the
  operator passes `--allow-unsigned-em` (accepts all-IR v5/v6 modules that the
  loader re-emits and validates) or `--allow-raw-em` (also accepts raw native
  code, v1-v4 and v5 `is_ir=0`, and implies `--allow-unsigned-em`);
  `--link-any-path` lets the link path leave the script's directory. `--load-em`
  / `pipe` modules are named by the operator and keep the back-compat raw opt-in
  unless `--deny-raw-em` asks for the secure default there too. Re-emitted IR is
  budget/depth-metered only when the loading host passes
  `EmLoadPolicy::context_reg_guards = true` plus a `trap_stub` (F124; `ember_cli`
  and the bundler stub do); with the default policy a loaded IR module runs
  unmetered.
  A host that loads `.em` from an untrusted source WITHOUT a keyring is
  loading a code-injection vector; a host that loads only signed `.em` with a
  trusted keyring gets cryptographic content authentication. This is the standard
  "signed native artifact" model (analogous to signed DLLs / signed firmware).
  **This holds for IR modules too (2026-12 audit).** The v5/v6 re-emit removes
  raw native code and validates every direct frame and globals access, but it
  is not a memory-safety verifier for hostile IR: it does not track pointer
  provenance (a `FieldAddr` / frame-based `IndexAddr` to the saved fp/lr
  followed by a `StoreAddr` redirects the return, reproduced on AArch64), and
  it does not require a `BoundsCheck` before an `IndexAddr`. `ember_cli`
  therefore refuses unsigned script `link` loads by default (D1(d)); passing
  `--allow-unsigned-em` (or calling the C++ loader directly without a keyring)
  runs that module's author's code with host privileges, so link only modules
  you trust. Only raw-x86 v4 modules can be signed today; signed-only mode
  rejects every v5/v6 module (see `docs/audit/BACKLOG_2026-12-01.md`, D1).

## 2. Execution entry point & non-local abort mechanism

The shipped `ember_call_void` and `ember_call_i64` functions are **raw B1
thunks**: they install the caller's `context_t*` in `r14`, invoke the supplied
entry pointer, and preserve the incoming nonvolatile `r14`. They do not reset
the context and do not establish a recoverable resume point.

A host requiring recoverable traps must set `has_checkpoint`, establish the
`__builtin_setjmp` checkpoint, invoke the raw thunk, and clear the checkpoint,
as `examples/ember_cli.cpp` and the safety tests do. A host may wrap that
pattern in its own safe-call API. A trap stub records the reason and performs
`__builtin_longjmp` to that host-managed checkpoint. `context_t` stores one
checkpoint; a nested checkpoint stack and a core safe-call wrapper remain
deferred. Calling trap-capable code through a raw thunk without a checkpoint
is not recoverable.

**Every guard is opt-in for library hosts.** A default-constructed
`CodeGenCtx` emits no budget or depth checks, no trap stub (a trap site
executes `ud2`/`udf`, i.e. SIGILL / process death) and no call-target guard
(Section 7a). `CodeGenCtx::safe_defaults()` turns on ONLY the budget and depth
checks. A host compiling untrusted scripts needs all of:

1. `trap_stub` plus `trap_ctx` (or `use_context_reg`), so a trap reaches the
   host instead of executing `ud2`;
2. `safe_defaults()` (budget + depth checks) and real `context_t` budget /
   `max_call_depth` values;
3. the function-reference allowlist: `build_fn_allowlist(...)` kept alive for
   the module's lifetime, with `fn_allowlist_base` / `fn_slot_count` set;
4. typed `globals_offsets` for aggregate globals;
5. every entry call made through `ember_call_*` under a host checkpoint
   (`has_checkpoint` + `__builtin_setjmp`), as described above.

`ember_cli` wires all of these; the minimal example hosts in `examples/` do
not necessarily, so do not copy their setup for untrusted input.

**The RSS failsafe is not a trap (F101).** Separately from the recoverable
traps above, `safety::check_memory_limit()` (`src/safety.hpp`) runs from
`alloc_executable` (finalize, hot reload, call_raw stubs), the pass pipeline
and GC heap growth (every ~64 MiB of live bytes, so a script allocating
through `gc_new` reaches it). When process RSS has grown by more than
`safety::memory_limit_kb()` (default 2 GiB) since its baseline it prints a
diagnostic and calls `std::abort()`: process death, no unwind, no
checkpoint. The baseline is the RSS at the first check, or at the last
`set_memory_limit_kb()` call, which re-baselines; the limit is
process-global (shared by every engine) and `set_memory_limit_kb(0)`
disables it. An embedder that must never be killed by it, or whose own
memory may legitimately grow by more than the limit while ember is loaded,
sets 0 or a host-sized value at startup (`BINDING_API.md`).
- **Trap during a native call made from script** (host code called by
  script itself faults or throws a real C++ exception): this is
  outside ember's control by definition (Section 1, native code is trusted)
  - a C++ exception thrown across the native->script->native boundary
  is **undefined by ember, documented as the host's responsibility**
  to not do (native bindings should not throw; if they must, they
  should catch internally and translate to `runtime_exception()`,
  Section 7). Ember does not install a top-level `catch(...)` around JIT'd
  code in v1 (would add per-call-site cost, and can't safely resume
  code mid-frame after a foreign exception regardless) - this is
  documented as a known boundary condition, not silently handled.

### 2a. Debug trap locations (GA-DIAG-04)

Release builds report a trap as `<detail> (<reason>)` with no source position.
A host that sets `CodeGenCtx::debug_trap_locs = true` and
`CodeGenCtx::debug_source_map` (a `std::shared_ptr<const SourceMap>`, the map
`resolve_imports` fills) gets the position too. Set both from the same
source as `checked_arith` (`ember_cli --debug`).

- **Capture before the stub.** Under the flag, and only when `trap_stub` is
  set, each trap block first calls a capture function and then runs the
  unchanged stub sequence. Host stubs and the `TrapStub` signature do not
  change, so every embedder gets the location for free. Without the flag
  nothing extra is emitted and no table is built.
- **`context_t::last_trap_loc`** (a `TrapLocation`, appended at the end of
  `context_t`): `known`; `site` (`fn`, `file`, `line`, `col`; the file comes
  from the `SourceMap`, or is `<script>`); `callers` (innermost first, at most
  `kMaxTrapCallers` = 8) and `callers_truncated`; `operand_count` and
  `operands[2]` (index and length for a bounds check); `thrown_value`.
  It is cleared by `reset_for_call()`, so a host reads it after the stub fires
  and before `reset_for_call()`.
  Operands are reported for array/slice index checks only; a sub-slice range
  check (`s[lo..hi]`) reports the location with no operands. The safe keyed
  call APIs reset the context themselves, so they copy the location into
  `CallResult::loc` / `LeaseResult::loc` first.
- **Frame walk.** The capture function follows the frame-pointer chain only
  through frames whose return address lies in registered JIT code, so it never
  dereferences a native frame. Tail calls (`tco`) drop a caller frame.
- **Message format.** With a location the CLI prints
  `<file>:<line>:<col> in <fn>: <detail> (<reason>)` followed by
  ` [index I, length N]` (bounds) or ` [thrown V]` (throw), then one
  `ember:   called from <file>:<line>:<col> in <fn>` line per caller. Without
  a location, and in every release build, the text is exactly
  `<detail> (<reason>)` as before. `format_trap_message` and
  `format_trap_callers` (`src/trap_locs.hpp`) implement it.
- **Interpreter.** The interpreter fills the same field when its `CodeGenCtx`
  has the flag. `interp_last_trap_loc()` is unchanged. A trap raised from a
  block terminator has no instruction location and stays unknown.
- **`.em` files.** Code loaded from a `.em` carries no locations, so its traps
  print the release text.

## 3. Instruction budget

- **Mechanism (implemented M4 model)**: `context_t` holds a single
  `int64_t budget_remaining` counter. Codegen's recursive
  `block_cost(function.body)` estimator is charged once at every function
  entry, after the frame, hidden return pointer, and parameters are safely
  established and before annotations/body execution. Existing
  body-cost charges on taken loop back-edges (`while`, `for`, and
  `do-while`) remain, so repeated work continues to consume budget. The
  estimator is **reach-aware**: it counts not only AST statements but the
  emitted work they reach - expression node count (`expr_cost` recurses
  BinExpr/UnaryExpr/CallExpr/CastExpr/Ident/literal operands), native-call
  setup (+2 per call site) plus one per marshalled argument, aggregate
  by-value byte copies (a struct/array copy of N bytes charges ~N/8,
  floored at 1; a slice copy charges 2), switch compare chains
  (`sw->cases.size()`), and `for` init/step expressions. **Amendment
  (2026-12, GA-PERF-07):** the base of an index, a field access or a view is
  charged for its own nodes only when it is a place (a chain of identifiers,
  dereferences, field accesses and index expressions), because the access
  addresses it and copies nothing: `big[i]` on a 128 KB array costs a few
  units, not 16,384. A base that is a call, a ternary, a literal or a cast is
  materialised into a temporary and is still charged as a copy, as is every
  whole value that is read, assigned, passed or returned, an identifier that
  is a lambda capture, and each element a `for` over an array of structs
  copies. The ThinIR lowering (`thin_lower.cpp`) and the tree-walker
  (`codegen.cpp`) apply the same rule. Trusted native
  BODY execution time is intentionally OUTSIDE the unit (a single `nap()`
  returning under budget is intended, not a counter-example): only the JIT
  call-site setup and in-script lowering are charged. **Amendment (2026-12,
  R18):** garbage-collection work a script triggers through a native
  (`gc_collect`, or the collect-before-alloc of `gc_new` / a GC lambda env)
  IS charged: `ext_gc` subtracts the collection's work (live objects + root
  slots + trace candidates) from the METERED context's `budget_remaining`,
  saturating at 0. The metered context is the one GC-attached on the calling
  thread (`gc_attach_context`), else `ember::tls_worker_context` (a
  `thread_spawn` worker's context, in-context or keyed, or one a host
  declared for metering only). On the JIT backends the next budget check (function entry
  or loop back-edge) traps `BudgetExceeded`; collection work never traps
  mid-native there, so straight-line code after the native runs until that
  check. The ThinIR interpreter (WASM) re-checks right after a native returns
  and traps `BudgetExceeded` there when the native left the budget at
  `<= 0`. **Round 3 (RC58):** once `budget_remaining <= 0`, `ext_gc` REFUSES
  further script collections: `gc_collect()` returns 0 without walking
  anything and the collect-before-alloc is skipped (the allocation still
  proceeds). With a metered context, collector work done for a script is
  therefore bounded, per budget refill, by its budget plus the one cycle that
  crossed zero. **With no metered context** (no attachment on that thread and
  no `tls_worker_context`) script collections are neither charged nor
  refused: collector work is unmetered, so a host running untrusted scripts
  must attach (or at least declare) the context it calls them with.
  `ember_cli` does so on every script-running path (round 3b: `pipe`, `live`
  and `run --load-em` used to run collections unmetered). Code with no
  budget checks at all (a raw `.em` built without context-register guards)
  never traps, so once collection work has used up its per-call budget its
  later collections are refused and its heap grows until the RSS failsafe. The host API
  `ext_gc::gc_collect()` is never metered. See `MEMORY_AND_GC.md`
  ("Collection is budget-metered"). This is a coarse
  static cost model, not a cycle or exact instruction count. The charge
  saturates at `INT32_MAX` via `cost_add`; a large legal function can never
  truncate into a negative or small `imm32` charge.
  ```
  load budget_remaining
  if budget_remaining <= 0 or budget_remaining <= coarse_cost_imm32: trap
  budget_remaining -= coarse_cost_imm32
  ```
  The compare-before-subtract form prevents an already-negative counter near
  `INT64_MIN` from wrapping positive and bypassing exhaustion.
  The recursive estimator and encoding saturate at `INT32_MAX`; a large
  legal function can never truncate into a negative or small `imm32` charge.
  In B1 mode the counter is addressed through the per-call `r14` context.
  The `while` back-edge charge runs on a **dedicated charged latch** label
  that is also the `continue` target (mirroring `for`'s step label and
  `do-while`'s cond label), so a `while (true) { ...; continue; }` loop
  charges every iteration rather than jumping straight to the condition and
  bypassing the charge. `for`- and `do-while`-`continue` already charged
  correctly through their own latch labels.
- **Exhaustion behavior**: traps via the shared budget-trap stub,
  same non-local unwind as bounds/div-by-zero (Section 2). The host's
  checkpoint wrapper resumes and observes "budget exceeded" through
  `last_error`/`last_trap`.
  Script does **not** get a chance to catch this - no in-language
  exception handling exists (../planning/DESIGN.md Section 2), matches "abort, don't try
  to let a runaway script gracefully handle its own runaway-ness."
- **No budget set (default)**: `budget_remaining` starts at
  `INT64_MAX` (or budget checks are simply compiled out entirely if
  the module was compiled with budgeting disabled - a module-level
  compile flag, since baking the checks in costs a compare/subtract at entry
  and per loop iteration; hosts that don't need budgets
  at all, e.g. a fully-trusted internal tool script, can compile
  without the checks for zero overhead - explicit opt-in cost). The entry
  charge and every back-edge charge are both omitted when disabled.
  Enabling/disabling is decided at `ember_compile` time via an engine
  flag, not per-call, since it changes what code is emitted.
- **Wall-clock budget** (optional, in addition to instruction count):
  v1 does **not** implement a wall-clock deadline check compiled into
  the code (would need a syscall-class clock read on a hot path,
  expensive) - instead, wall-clock limiting is a **host
  responsibility** achieved by setting a conservative instruction
  budget calibrated to the host's frame-time target, exactly the
  surveyed native-JIT language's model. A true preemptible wall-clock timeout (e.g. via a
  watchdog thread that can force-unwind another thread's execution)
  is explicitly deferred - cross-thread forced unwind of running JIT
  code is a hard problem (needs safe-points, thread suspension,
  register-state inspection) with no current use case justifying the
  cost; instruction budgets are the v1 answer, documented as an
  approximation of time.

## 4. Combined script/native call-stack depth guard

- **Mechanism (implemented M4 model)**: `context_t` holds `int32_t
  call_depth` and a configured `max_call_depth`. Every script-issued call
  increments/checks before invocation and decrements after normal return:
  ordinary and indirect script calls, cross-module script calls, ordinary
  native calls, hidden-pointer struct-return native helpers, native operator
  overloads, and emitted string decrypt/conversion helpers. A native remains
  counted while it runs. If that native re-enters script and the re-entered
  script calls another native, those active edges compose into one combined
  stack depth. Sequential calls that return are therefore never mistaken for
  nesting or accumulated as a lifetime call count.
  In **B1 mode** (`use_context_reg = true`) the max is loaded **per-context**
  from `[r14 + context_offsets::max_depth()]` at each check, so two contexts
  sharing one compiled body observe different runtime depth limits. The
  emitted sequence loads `call_depth` and `max_call_depth`, rejects a negative
  depth or `depth >= max-1`, then increments/stores only on the valid path.
  This preserves the historical `++depth < max` boundary while preventing
  `INT32_MAX` from wrapping negative. The compile-time
  `CodeGenCtx::max_call_depth` is retained **only** for the legacy baked
  (non-context-reg) branch, where `max` is an `imm32` baked at compile time.
  ```
  load depth, max
  if depth < 0 or depth >= max - 1: trap
  depth += 1
  call ...
  depth -= 1
  ```
  Combined with Section 3, the shipped model is **coarse function-entry plus
  loop-back-edge budget + combined script/native active-call depth**.
  Native bodies remain trusted; this counter bounds nesting across their
  script-visible boundary, not their internal C++ stack usage.
- **Why not just rely on OS guard-page stack-overflow (SEH) instead**:
  catching a real stack overflow via SEH on Windows is possible but
  leaves the stack in a state where you cannot reliably continue
  running *any* code (including cleanup) until the guard page is
  reset with `_resetstkoflw`-equivalent handling - fragile, and the
  explicit counter is one `inc`+`cmp` per call, cheaper and fully
  under our control, and gives a much better error ("call depth 512
  exceeded" vs "stack overflow, best of luck"). SEH-based overflow
  handling is a documented defense-in-depth backstop only (the host
  process should still set a reasonably sized stack; ember does not
  try to guarantee correctness if the depth limit itself is set
  absurdly high relative to actual stack size - that's a host
  misconfiguration, not an ember bug).
- **Embedder requirement: the stack must hold `max_call_depth` frames
  (FX17/RC54).** The depth counter bounds the NUMBER of nested calls, not
  their bytes. Every backend caps one function's frame at
  `THIN_MAX_FRAME_BYTES` (128 KiB), so one script frame plus call overhead
  can take up to `kHostScriptFrameBoundBytes` (132 KiB, `src/lifecycle.hpp`).
  A process main thread holds only ~60 such frames on 8 MiB (macOS/Linux)
  and ~5 on 1 MiB (Windows), far below `DEFAULT_MAX_CALL_DEPTH` (512): a
  script recursing with large frames then overruns the native stack and the
  HOST dies (SIGSEGV / access violation) before the StackOverflow trap. A
  host that runs untrusted scripts must therefore do one of:
  1. run script calls on a thread whose stack is at least
     `host_script_stack_bytes(max_call_depth)` (`ember_cli` runs its whole
     command, and its `--tick` loop, on such a lazily committed stack: 512
     frames ≈ 66 MiB + 16 MiB reserve; `game_host` runs its whole host on
     one too); or
  2. set `max_call_depth = host_stack_depth_limit()` on the thread that
     makes the call, right before it (it reads that thread's real remaining
     stack, keeps 256 KiB for natives, and never returns less than 2).
     `game_host` also does this before every call as the fallback for when
     its big-stack thread cannot be created; on its own, on an 8 MiB main
     thread, it cuts the depth from 512 to ~57, so ordinary small-frame
     recursion deeper than that traps (R3-1).
  The worst-case bound is pessimistic (typical frames are tiny), so option 2
  on a small thread (a DAW's audio thread, 512 KiB-1 MiB) cuts the depth to
  a handful of calls. **Byte-based stack limit (TC43, GA-SAFE-06, shipped):**
  `context_t::stack_limit` holds an address on the stack the script runs on,
  the lowest one a script frame may start at (the thread's stack floor, the
  reserve the frontend's guards keep, and room for one more worst-case frame
  plus the natives; on a stack smaller than about 1 MiB that room shrinks to
  a third of the stack). Every `ember_call_*` entry arms it for the calling
  thread (`safety::script_stack_floor`), coroutine and thread switches save
  and restore it with the call depth, and the x64 and ARM64 emitters compare
  the stack pointer with it at every depth check (`CodeGenCtx::emit_stack_limit_check`,
  on by default with `use_context_reg`; one compare and one branch, no
  store): below it the call traps `StackOverflow`, the same trap and message as
  the depth count. 0 means unchecked (a coroutine or private stack, whose
  bounds are unknown: the depth clamp above still applies there). The count
  limit stays, so a recursion that fits the stack stops at `max_call_depth`
  on every backend; the byte limit only decides when the stack is smaller than
  that depth needs, and so, unlike the count, the depth it stops at depends on
  the backend's real frame sizes. A bundle's raw code has no checks: its stub
  (`ember_stub_main`) catches the fault at the stack's lower edge and exits
  70 with the same message. Fixtures: `examples/stack_limit_test.cpp`
  (`stack_limit`, with a `stack_limit_control` that must crash without the
  check) and `tests/bundle_stack_overflow.cmake`. Coroutine and
  `thread_spawn` bodies run on a fixed 64 MiB lazily committed stack
  reservation (`ext_coroutine` / `ext_thread`), not one sized from
  `max_call_depth`; their depth is clamped to what that reservation holds at
  the worst-case frame bound (`THIN_MAX_FRAME_BYTES` + 4 KiB = 132 KiB per
  call, 256 KiB kept for natives): at most (64 MiB - 256 KiB) / 132 KiB =
  494 frames, below the default 512 (a coroutine counts from its entry
  depth). Raw guard-free code
  (`ember bundle`, raw `.em` records) has no depth check at all and is
  trusted by definition.
- **Exhaustion behavior**: same shared-trap/non-local-unwind pattern
  as Section 3. A non-local trap necessarily skips decrement instructions
  on abandoned frames. Before a later outer entry, the host must call
  `context_t::reset_for_call()` (or equivalently reset `call_depth`); that
  method explicitly clears the combined depth while preserving the host-owned
  budget. Normal returns remain balanced without host intervention.

## 5. Bounds checking

Fully specified in CODEGEN_SPEC.md Section 9 (exact instruction sequence).
Summary of the safety-relevant policy decisions:
- Always checked, in both debug and release builds - unlike signed
  integer overflow checks (`--debug` only, Section 7), bounds checks are **never** compile-flag-disabled,
  because an out-of-bounds access is a direct host-memory-corruption
  vector (the actual security-relevant property ../planning/DESIGN.md Section 5
  promises: "no raw pointer arithmetic exposed to script" is only
  true if every indexed access is actually checked, always).
- Trap, not clamp/saturate - an out-of-bounds index aborts via the
  shared trap stub (non-local unwind, Section 2), it does **not** silently
  clamp to a valid index or return a zeroed value. Silent clamping
  would hide script bugs and could produce subtly-wrong game behavior
  that's harder to diagnose than a hard stop.
- Compile-time-constant-index-into-fixed-array is checked at compile
  time with zero runtime cost (TYPE_SYSTEM.md Section 3, CODEGEN_SPEC.md Section 9)
  - this is a performance optimization, not a safety weakening, since
  the check still definitely happens, just earlier.

### 5a. Extension store handles (generation-tagged)

Every extension store (`string`, `array`, `map`, `vec2/3/4`, `quat`, `mat4`,
the `sync` atomics/swap buffers/queues, `thread`, `coroutine`, `lifecycle`
routines, `io` dirs and procs, and the self-hosted shared coroutines) is a
`HandleTable<T>` (`src/handle_table.hpp`). A script-visible handle is an `i64`:

    handle = (generation << 32) | (index + 1)

- `0` is the null handle and is never issued; every issued handle is positive.
  In a fresh process the first handle of a store is `1`.
- Freeing a slot bumps its generation, so a stale handle (freed, or freed and
  reused by another object) is **rejected** and never acts on the slot's next
  owner. The natives keep their existing defined errors: they return `0` (or
  the type's neutral value) or do nothing. A forged handle (random high bits,
  an out-of-range index, a negative value) is rejected the same way.
- `reset()` (between `ember test` cases, `--in-process`, hosts that reuse a
  process) invalidates **every** handle issued before it: the table epoch moves
  past the highest generation ever issued.
- Handle values can therefore exceed 2^32 after a slot is reused or a store is
  reset. Scripts and hosts must not keep handles in 32-bit fields. Handles above
  2^53 would lose precision if they ever reached JS as numbers; generations stay
  far below 2^21 in practice and the epoch bump is kept minimal.
- A slot whose generation would pass 2^31-1 is retired and never reused.
- Existing per-store caps still apply (maps 100000, sync slots 2^20, 1 GiB per
  container). Per-context byte and handle quotas sit below them (5b).

Lock rules (for extension authors): a table's mutex never covers blocking or
re-entrant work (no script code, no queue wait, no join, no fiber switch, no
call back into the same table); stores whose objects block or run code hold
`shared_ptr` slots and work on a copy-out lease; a native with two handles of
one table takes one lock, never nested ones; GC trace callbacks walk a store
with `for_each`. The host accessors `ext_string::slot()` and
`ext_array::get_bytes()` return raw pointers and are **not safe with concurrent
contexts**; use `ext_string::copy()`, `ext_array::copy_bytes()` or
`ext_array::with_bytes()`.

### 5b. Per-context store quotas and the `OutOfMemory` trap

Every `HandleTable` allocation and every growth of a stored object (array
push/resize, map insert) charges the **calling context's** `StoreQuota`
(`src/store_context.hpp`): one handle, plus the payload bytes, plus a fixed
**64 bytes of per-handle overhead** (so a flood of tiny objects, vec3 or
atomics, is bounded by the byte quota too, not only by the handle quota).
`free`, shrinking and `reset()` credit the quota **the entry was charged to**
(the entry keeps a `shared_ptr` to it), so a context that dies before its
handles leaves no dangling accounting.

Which context is charged (`store_context()`): the thread-local scope a host
opens with `StoreContextScope(&ctx)` around its script calls (the CLI, the
engine's keyed safe-call API, every `interpret_thin_*` entry, `ember_wasm`,
`ember_stub_main`, `game_host`, the console runtime), else `tls_worker_context`
(an in-context `thread_spawn` worker), else the **process-default quota** (same
limits). With no context, an exhausted quota is a plain refusal: the native
returns `0` and nothing traps, exactly as before quotas existed.

| limit (per context) | default | how to change |
|---|---|---|
| `bytes_limit`   | 256 MiB (`DEFAULT_STORE_BYTES_LIMIT`) | `ember_cli --mem-limit SIZE`; embedders set `ctx.store_quota->bytes_limit` |
| `handles_limit` | 4,194,304 = 2^22 (`DEFAULT_STORE_HANDLES_LIMIT`) | embedders set `ctx.store_quota->handles_limit` |

`SIZE` is bytes with an optional `K`/`M`/`G` suffix (powers of 1024); `0` lifts
both caps. `--mem-limit N` and `--mem-limit=N` both work for `run`, `test`,
`bench`, `--tick`, `live` and `pipe`; in an `ember test` file the header
`// flags: --mem-limit=N` applies to that file (a value at or below the default
is always honoured, a larger value or `0` needs `--trust-test-flags`, like
`--ffi`).

**Why these defaults (measured, in-tree, peak per context including the 64 B
overhead; defaults are 4x the largest peak rounded up to a power of two):**

| workload | peak handles | peak bytes |
|---|---|---|
| `ember bench self_hosted/full_pipeline_test.ember --fn main --ffi` (25 runs of `main` on one context, no reset) | 645,925 | 55,991,575 |
| the full `ctest` set (extension, gc, conc, engine, console, self-hosted tests) | 200,129 | 32,000,264 (one 32 MB container) |
| `tests/lang` (689 fixtures, one process each) | 1,004 | 32,000,064 (one 32 MB container) |
| `demo/game --tick --tick-count 200` | 13,500 | 1,026,000 |
| `examples/scripts/*`, `demo/main`, `demo/compiler` | 35 | 2,442 |
| console carts (3600 ticks each) | 0 | 0 |

645,925 handles x 4 = 2.6 M, hence 2^22 handles; 56 MB x 4 = 224 MB, hence
256 MiB. Not measured: `bench/run_bench.sh` (the harness needs MinGW), the
`vst3_wrapper` hosts.

**Delivery.** A native cannot longjmp, so a refused charge (or a `bad_alloc`)
returns `0` and records a *pending trap* on the context
(`raise_pending_trap(ctx, TrapReason::OutOfMemory, "<store> quota exceeded")`:
first one wins, `budget_remaining` is saturated to 0). The trap is delivered
after the table lock is released (a table lock is never held across trap
delivery):

- **interpreter** (`thin_interp`, WASM console, Pocket): immediately, at the
  native call that was refused;
- **JIT** (x64, ARM64, the Win64 tree-walker): at the **next budget check** (a
  function entry or a loop back-edge) as `BudgetExceeded`, except code compiled
  with `CodeGenCtx::native_budget_recheck` (the console), which traps right
  after the native with the recorded reason (`context_t::pending_trap_flag` is
  the byte it reads). Code between the
  refused native and that check sees the null handle (`0`) and keeps running, so
  it must treat `0` as "no object", as it must for any failed allocation;
- hosts report it with `effective_trap(ctx)` / `effective_trap_detail(ctx)`
  (the pending reason/detail when set, else `last_trap`/`last_error`) and must
  also look at `pending_trap` after a **normal return** (a program with no
  budget check after the refusal). The CLI prints
  `ember: RUNTIME TRAP: string quota exceeded (out of memory) (raise with --mem-limit)`
  and exits 70; the keyed safe-call API reports `ok=false, trapped=true,
  trap=OutOfMemory`; `ember test` matches `// expect-trap: out of memory`.

`reset_for_call()` clears the pending trap, not the quota usage (handles live
until their store is reset). A pending trap survives coroutine and thread
switches (it is not part of any saved state; `budget_remaining` is shared).

**RSS failsafe.** `safety::check_memory_limit()` (section 8) is now also called
from store growth, throttled to once per 64 MiB of cumulative charged growth,
outside the table lock. The quota is the recoverable limit; the 2 GiB RSS
abort remains the last resort for what the quota does not see.

**Long sessions.** Handles are only reclaimed by `reset()` (GA-RT-01 is still
open). `ember run --tick` and a game host never reset, so a session that
allocates every frame now ends in `OutOfMemory` instead of growing to the RSS
abort. At the defaults, `demo/game` (about 73 handles, 5.6 KB per tick) runs
roughly 48,000 ticks (about 13 minutes at 60 Hz) before the byte quota ends it;
raise it with `--mem-limit`. `ember live` builds a new context per tick, so its
quota restarts every tick and the RSS failsafe is its bound.

## 6. FFI permission gating (`PERM_FFI`)

- Every `NativeFn` registration carries a `permission` bitfield
  (BINDING_API.md Section 1); `PERM_FFI` (value `0x01`, matches the surveyed native-JIT language's
  constant, ../RESEARCH_NOTES.md) marks a native function as requiring
  explicit per-module opt-in to call.
- **Enforcement point**: compile time, at the call-site sema check
  (CODEGEN_SPEC.md Section 8) - if script code calls a `PERM_FFI`-gated
  native function and the compiling module wasn't granted that
  permission (`set_permissions`/`get_permissions`, mirroring the surveyed native-JIT language's
  API, ../planning/DESIGN.md Section 8), it's a **compile error**, not a runtime
  check. Rationale restated from CODEGEN_SPEC.md Section 8: this makes
  permission-checking genuinely zero-cost at runtime (no branch ever
  emitted for it) while still being a real gate - a module that
  doesn't have the permission literally cannot produce code that
  calls the function, there's no "check bypassed" path to worry
  about since the call site doesn't exist in the compiled output.
- **Why gate at the module level and not finer-grained
  (per-function/per-context)**: matches the surveyed native-JIT language's model exactly
  (`set_permissions(engine, flags)` is engine-wide in the SDK surface
  we surveyed) and avoids a much more complex per-caller ACL system
  with no demonstrated game-scripting need yet - if a host needs
  finer granularity later (e.g. "this mod's module can't touch
  filesystem natives but this other trusted module can"), that's
  already expressible today by registering the sensitive natives on a
  separate `engine_t` instance used only for the trusted module's
  compilation, no new mechanism required (YAGNI).
- **Who grants it: the operator, never the script.** `PERM_FFI` unlocks
  more than I/O: it also gates `call_raw`, `make_executable` and
  `free_executable_ptr`, i.e. running raw native code. A host must derive it
  from its own configuration (`ember_cli run --ffi`, `ember bundle
  --permissions ffi`), never from script or file content. `ember test`
  reads per-file directives (`// flags: --ffi`), so it honours that
  permission-widening header only when the operator passes
  `--trust-test-flags` (RV16); without it such a file is reported `not ok`
  and is not run. Non-widening directives (`// flags: --gc-env`,
  `// expect-trap:`) stay automatic. `tests/run_lang_tests.sh` honours the
  header unconditionally because it only ever runs the repository's own
  `tests/lang` corpus, the same trust level as the script itself.
- **Unregistered function name called from script**: ordinary compile
  error ("unknown function"), unrelated to permissions - not to be
  confused with a permission failure in error messages (different
  error codes/messages so host tooling can distinguish "this script
  tried to call something that doesn't exist" from "this script tried
  to call something it's not allowed to call").

## 7. Runtime error / exception model (non-bounds/budget/depth cases)

A function with a result that runs off the end of its body without returning
traps with its own reason, `MissingReturn` ("missing return"), on every back
end; the message names the function (`missing return in function 'f'`). Sema
rejects the paths it can see; this is the case it cannot, e.g. an enum value
built by arithmetic that is none of the variants of an exhaustive `match`.

Native-triggerable runtime errors (a native binding decides mid-call
that something is wrong - e.g. an engine API rejecting invalid game
state) use the same non-local-unwind machinery (Section 2) via two
host-callable functions (mirrors the surveyed native-JIT language's `runtime_error`/
`runtime_exception`, ../RESEARCH_NOTES.md "Prior native-JIT scripting language"):
- `runtime_error(context_t*, const char* msg)` - records the message,
  triggers the same checkpoint-unwind as Section 3/Section 4/Section 5's traps. Intended
  for "this is definitely a bug, abort this call" situations
  (equivalent severity to a bounds-check trap).
- `runtime_exception(context_t*, const char* msg)` - same unwind
  mechanism, but recorded distinctly (`exception_pending`/
  `exception_value`/`exception_type`/`exception_clear`, ../planning/DESIGN.md
  Section 8-style surface) so host code that called `ember_call` can
  distinguish "a hard internal-invariant trap happened" (bounds,
  budget, depth, div-by-zero - arguably an ember/engine bug or
  resource exhaustion) from "the script or a native function
  signaled an application-level error" (game-logic-level, expected to
  happen sometimes, e.g. "tried to equip an item that doesn't exist").
  This distinction matters for host error-handling/logging policy,
  not for the underlying unwind mechanism, which is identical either
  way.
- **Integer traps.** Three arithmetic traps exist, recorded through the same
  unwind (`TrapReason` in `src/context.hpp`):
  - `DivByZero` ("integer division by zero"): `x / 0` and `x % 0` at any
    integer width, in every build.
  - `DivOverflow` ("signed division overflow"): signed `MIN / -1` and
    `MIN % -1` at the operand's declared width (`i8`..`i64`), in every build.
    Before this batch `i8`/`i16`/`i32` wrapped silently and `i64` reported
    itself as a divide by zero.
  - `IntegerOverflow` ("signed integer overflow"): **only in a `--debug`
    build** (`CodeGenCtx::checked_arith`; off by default for the CLI,
    `ember test`, the console and embedders). A signed `+ - *`, unary `-`,
    `++`/`--` or `+= -= *=` whose exact result does not fit the operand's
    declared width traps. Release builds wrap; unsigned arithmetic wraps in
    both. Design: CODEGEN_SPEC.md Section 10.3. Float-to-integer `as`
    never traps: it saturates (TYPE_SYSTEM.md Section 6).
- **`OutOfMemory` is a pending trap** (5b): a store native that is refused
  records it on the context instead of unwinding; the interpreter traps at the
  native call, the JIT at the next budget check, and hosts read it with
  `effective_trap`.
- **All traps funnel through one unwind primitive.** There is exactly
  one "abort this guarded entry" mechanism in the whole engine
  (Section 2's host-managed checkpoint); bounds/budget/depth/div-zero/overflow/
  runtime_error/runtime_exception are all just different *reasons*
  recorded before invoking the same unwind - this is a deliberate
  simplification (one code path to get right, one thing to test)
  rather than N special-cased error-propagation mechanisms.

### 7a. Call-target provenance (first-class function refs — the call-target-provenance guard, shipped v1.0)

First-class function references (`&fn` / `handle(args)` / the `fn` type
keyword, `../ROADMAP.md` Tier 2 ✓ shipped) open a new runtime surface: a
script can carry an i64 around and later use it as a call target. The
i64-as-call-target surface (the i64-as-call-target vector the safety writeup names)
gets two guards, one at each layer:

- **Compile-time first line** (sema, `src/sema.cpp`): sema is meant to reject
  every integer -> `fn` conversion (assignment, integer literals, arithmetic
  and compound assignment on handles, integer arguments to `fn` parameters) so
  that `&fn` (and a native that returns `fn`, the `register_routine`-style
  shape) are the only sources of a fn-typed value. Earlier releases accepted
  several of these forms (for example `let h: fn = 5;` and `h + 1`); since
  the 2026-11 audit (K1) sema enforces them: no integer -> handle conversion
  or arithmetic, and no zero-initialized handle (a fn handle or lambda, also
  inside a struct or array, must be explicitly initialized; a zero-filled
  handle would be slot 0). Keep treating the type rule as defense in depth
  next to the runtime guard.
- **Runtime last line** (codegen, `src/codegen.cpp` `emit_call_target_guard`,
  and the ThinIR lowering/emitters): **when the host configures an allowlist**,
  the JIT'd code validates the handle against that host-built bitset before
  indexing the dispatch table.

> **Call-target provenance (Tier 2).** A first-class function handle is an
> i64 = dispatch-table slot index. When the host has configured an allowlist
> (`CodeGenCtx::fn_allowlist_base` / `fn_slot_count`, from
> `build_fn_allowlist`), every indirect call site (`handle(args)`) validates
> the handle against that bitset (one bit per registered script-fn slot)
> before indexing the dispatch table; a handle that is out of range or whose
> bit is clear traps via `emit_trap(BadCallTarget)`. **With the default
> `CodeGenCtx` (no allowlist) no guard is emitted and the indirect call
> indexes the dispatch table with the unvalidated handle** — the script, not
> the host, decides whether `&f` / `fn` values appear, so a host compiling
> untrusted source must always configure the allowlist (`ember_cli`, the
> `.em` loader, `ember_wasm`, `game_host`, `vst_dsp_harness` and the VST3
> processor do). The type-level rule is the compile-time first line; the
> configured bitset guard is the runtime last line. The two paths that
> serialize native code for ANOTHER process (`ember_cli emit-em` raw records
> and `ember bundle`) deliberately leave it unset: the guard bakes the
> allowlist's process-local address, which has no relocation, so their raw
> (trusted, guard-free) code carries no call-target guard. A v5 IR record
> is re-emitted by the loading process with that process's own allowlist.

`BadCallTarget` is a `TrapReason` (`src/context.hpp`) routed through the
same shared unwind as every other trap (Section 7 / Section 2). The allowlist
is built by `build_fn_allowlist(script_slots, slot_count)` in
`src/codegen.hpp`; the host pins its `.data()` base for the module's
lifetime and sets `CodeGenCtx::fn_allowlist_base` / `fn_slot_count` before
compiling. The guard is **not emitted at all** when no allowlist is configured
(`fn_slot_count == 0`): that is fail-OPEN, safe only for trusted scripts.
See `examples/function_refs_test.cpp` (ctest
target `function_refs`) for the out-of-range and in-range-unregistered
handle trap tests. Two open items are documented at `../ROADMAP.md` Tier 2:
the **bare-`fn` signature hole** and **cross-module handles** (deferred to
v2+; the allowlist is per-module).

> **CORRECTED (2026-11 audit F1/F4/F27).** Earlier text here and in
> `TYPE_SYSTEM.md`, `../ROADMAP.md`, `../planning/plan_FUNCTION_REFS.md`,
> `../planning/v1.0_INTEGRATION_NOTES.md` and the 2026-07 audit reports
> called the bare-`fn` hole "a type-soundness hole, not a sandbox
> violation". It was a sandbox violation on every backend: slice bounds come
> from the caller's unchecked `{ptr,len}` words, so a mismatched call forged
> slices and struct pointers and leaked pointers.

The bare-`fn` hole (a `fn`-typed slot with
no recorded signature does not check its callee's signature) is NOT merely a
type-soundness issue: the allowlist guard validates only the slot, so an
arity or layout mismatch on a slice, struct, lambda or handle argument or a
struct return hands the callee forged `{ptr,len}` / env / hidden-result
pointers. Sema rejects those shapes (K1): a handle may be coerced
into a bare `fn` only when its recorded signature is scalar-safe (at most 4
params, each a plain integer/bool/float, and a plain integer/bool/float or
void return; never a lambda), and a call through a bare `fn` passes at most 4
plain scalar args. These rules keep slices, structs, lambdas and handles from
crossing an unchecked call; they do not make a residual arity/type mismatch
harmless: the callee still reads whatever its argument registers hold (wrong
values, possibly stale register contents), so do not rely on bare `fn` for
anything a script must not observe.

The K1 rule set, as sema enforces it after the 2026-11 audit and its repair
round:

- **Bare vs recorded.** A bare `fn` and a recorded `fn(Args) -> Ret` are
  distinct types (`Type::same` is exact); coercion into bare `fn` is allowed
  only for the scalar-safe shapes above. A 16-byte lambda `{slot, env}` and an
  8-byte fn handle are never interchangeable.
- **Signature-less exports.** A handle to, or a call of, a `.em` export with
  no recorded signature (a v1 module) is rejected.
- **No callables across modules.** An intra-module fn handle is a slot in its
  own module's dispatch table and a lambda env points into its creating frame,
  so no fn handle or lambda (bare, recorded, inside an aggregate, or as a
  return value) may cross a module boundary: a cross-module call or `&mod::fn`
  whose signature holds one is a compile error.
- **Qualified lookups.** A direct call or `&f` takes its dispatch slot from the
  `FuncDecl` it is type-checked against (`Ns::f` and `f` no longer collide in
  the host's bare-name slot map); a name the host slot map knows but the
  module does not declare is an error, never an unchecked call.
- **Reserved names.** Function and parameter names starting with `__` are
  reserved for compiler-generated entities (`__lambda_N` bodies, the hidden
  `__env` parameter), so a user declaration cannot impersonate them.
- **Escaping lambdas.** When a lambda that may carry a capture environment
  escapes its creating frame (returned, stored in a global, passed to a
  retaining or opaque callee), sema marks the function
  (`FuncDecl::lambda_env_escapes`) and every backend refuses to compile it
  unless GC lambda environments are on (`CodeGenCtx::use_gc_env`); a by-ref
  capturing lambda never escapes.
- **Interpreter runtime check (WASM).** The ThinIR interpreter additionally
  compares an indirect call site's argument word layout with the callee's
  declared parameters and traps `BadCallTarget` on a mismatch, so a forged or
  mismatched handle cannot reinterpret slice / struct words there.

## 8. What is explicitly NOT checked (documented gaps, not oversights)

- **Native function argument validity beyond type/arity.** If a host
  registers `set_health(entity_id: i64, hp: f32)` and script calls it
  with an `entity_id` that doesn't correspond to a real entity, that's
  the native function's own responsibility to validate and signal via
  `runtime_error`/`runtime_exception` (Section 7) - ember's type system
  guarantees the *shape* of the call (right number of args, right
  types, matches CODEGEN_SPEC.md's calling-convention placement), not
  domain-level validity of the values.
- **Aliasing/data-race safety across threads.** ../planning/DESIGN.md non-goals
  already exclude multithreaded execution **inside one `context_t`**;
  v1.0 adds the multi-context model (Option D + B1, see Section 8a
  below) so a host may run **one `context_t` per worker thread** against
  shared compiled code — the dispatch table and JIT'd code are read-only
  after compilation except during a hot-reload slot swap
  (`../HOT_RELOAD.md` Section 5); that slot-swap's atomicity is the only
  thread-safety guarantee made on that shared state. Script-visible global
  mutable state shared across contexts is a host-design question, not
  something ember arbitrates. There is no script-level primitive to create
  a data race **between two threads on one context** — running two ember-
  calling threads against a *single* `context_t` still races (a trap on one
  could longjmp to the other's checkpoint — the generalized `--tick` bug);
  the discipline is one-context-per-thread (Section 8a), not in-context
  threading. The sync-queue primitives (`extensions/sync/`) let a script
  coordinate with host threads on host-owned shared state behind i64
  handles under the **U2 contract** (script side single-threaded per
  context; host producer/consumer threads touch only the queue HOST storage
  via the `_host` accessors, never the context) — they do not make a
  `context_t` safe for concurrent calls.
- **Handle reclamation.** Quotas bound the stores; they do not shrink them.
  Handles are freed only by explicit `*_free` natives and `reset()` (GA-RT-01),
  so long `--tick` sessions end in `OutOfMemory` at the quota (5b).
- **Speculative-execution/side-channel classes** (Section 1) - out of scope,
  consistent with every other embedded-scripting engine surveyed.

## 8a. Context thread-safety (Option D + B1 — shipped v1.0)

The non-local-abort machinery in Sections 2–4 was originally
single-threaded-by-assumption: a checkpoint, a budget counter, and a
depth counter lived on one `context_t`, and a trap longjmp'd to that
context's checkpoint. v1.0 makes the per-`ember_call` state
**per-thread** so one compiled module can serve N concurrent caller
threads, each with its own `context_t`. Two pieces (plan:
`../planning/plan_CONTEXT_THREADSAFETY.md`):

- **Option D — one `context_t` per thread.** Each concurrent caller
  thread allocates its own `context_t` (private `checkpoint` /
  `budget_remaining` / combined `call_depth` / `last_trap`); they share the
  dispatch table, JIT'd code, and module registry, all of which are
  read-only after compile. A trap on thread B longjmps to thread B's own
  checkpoint — no cross-thread checkpoint corruption. `context_t`
  (`src/context.hpp`) is restructured to a **POD prefix** — the JIT-read
  fields (`budget_remaining`, `call_depth`, `max_call_depth`, then
  `last_trap`) come first and are POD, so `[ctx_reg + offsetof(field)]`
  is standard and stable across compilers (the trailing `std::string`
  `last_error` is non-POD and stays out of the offset math).
  `context_offsets()` gives the exact byte offsets the codegen bakes
  into `[r14 + off]`.
- **Option B1 — the per-call context register.** With
  `CodeGenCtx::use_context_reg = true`, the entry/back-edge budget and
  combined-depth/trap emits
  (`emit_budget_check`, `emit_depth_check`, `emit_depth_leave`,
  `emit_trap` in `src/codegen.cpp`) read `context_t` fields through `r14`
  — the per-call context register, set by the host at entry and
  **callee-saved** so a script-to-script call forwards it (the callee
  inherits the same ctx). The trap stub's first arg (`rcx`) is loaded
  from `r14` rather than a baked imm64 pointer. The load-bearing
  consequence: **one compiled body serves N per-thread `context_t`s** —
  no per-context recompile. The host sets `r14 = ctx` at entry via the raw
  `ember_call_void` / `ember_call_i64` MinGW B1 thunks
  (`src/engine.{hpp,cpp}`); those thunks do not establish checkpoints.
  Legacy non-B1 hosts keep the baked-pointer
  behavior (`use_context_reg = false` is the default).

The globals-lookup emit-time fix that came with it: codegen now prefers
`ctx.globals_index` / `ctx.globals_types` (threaded through `CodeGenCtx`)
over the legacy process-wide `g_globals_for_codegen` pointer (which races
under parallel compilation); the legacy pointer stays as a null-by-default
backward-compat fallback so existing hosts keep working.

Pinned by `examples/thread_safety_test.cpp` (ctest target `thread_safety`):
the keystone two-thread proof — thread A (big budget) finishes and returns,
thread B (tiny budget) traps `BudgetExceeded` on its **own** `context_t`,
and neither thread's longjmp corrupts the other (the `--tick` bug,
generalized). The CLI `--tick` path is the first host to consume B1: commit
`c6457cd` wired `ember_cli --tick` to compile with `use_context_reg = true`,
call `@entry` via `ember_call_void(entry, &ectx)`, and run the tick thread on
its **own** `context_t` (`tick_ctx`) via `ember_call_void(f, &tick_ctx)` —
fully isolated from the main thread's `ectx`, so a tick trap stops the tick
thread, never the main thread. See `../planning/v1.0_INTEGRATION_NOTES.md` §1/§5.

**What this does NOT change.** The shared compiled code is read-only
after compile except during a hot-reload slot swap (`../HOT_RELOAD.md` Section 5);
in-context multithreaded execution (two ember-calling threads on one
`context_t`) is still a non-goal and still races — the model is
one-context-per-thread, not in-context threading. The sync-queue primitives
in `extensions/sync/` coordinate on host-owned shared state under the U2
contract; they do not remove the one-context-per-thread rule.

**Legacy coroutines and workers (2026-12, F68 / F93 / F96).**

- A suspended legacy (identity-mode) coroutine and an unjoined `thread_spawn`
  worker keep running script code after the outer call that created them
  returned, so each holds a `HotReloadExternalPins` pin
  (`src/hot_reload_domain.hpp`) for its whole lifetime. Every
  `HotReloadDomain` treats an active pin like an execution guard: a page
  retired after the pin was taken stays retired (it is not freed by
  `reclaim()` / `quiesce()`) until the pin is released. A long-lived
  suspended coroutine therefore pins every later retirement and a reload
  eventually fails closed at the retired-page cap. Reset coroutines and join
  workers before expecting reclaim or shutdown to free code.
- Coroutine natives work only on the thread that called `coroutine_init`
  (the store's owner). On any other thread `coroutine_start` /
  `coroutine_next` / `coroutine_done` return 0 without touching the store,
  so a worker thread cannot unmap a running coroutine stack or block on the
  owner's mutex.

## 8b. Growable lists `T[..]` (2026-12)

Design and rules: TYPE_SYSTEM.md §17. What a script can and cannot do with a list, as safety properties:

- A list operation names a **place** of the module's globals block; the store refuses (trap, nothing changes) a place that is not
  one of the module's list places, a pair that is not the one it last published, an index outside `0..len` (the check after the
  native is the same one a bounded list has), and any growth past the quota.
- Memory a list gave up (growth) is **kept** until the module is freed: a view is valid for as long as the module is, and no
  script can free memory. `clear` keeps the memory too.
- A view of a list can go down into calls and locals; it cannot be returned, stored in a global or a field (the same rule as a
  view of a stack local).
- All back ends behave the same, including units (a refusal raises a pending trap that the very next check of the program turns
  into the trap; budget used is the same on interpreter, JIT and WebAssembly).
- Tests: `tests/list_safety` runs hostile programs under guard pages (every block ends at an unreadable page, a freed block is never
  reused) on the interpreter and the JIT, and four fault controls (an old block freed, a half block, a length published one
  too large, an insert that moves one element too many) must each kill a program on both back ends.

### 8b.1 Maps `map[K]V` (2026-12)

Rules: TYPE_SYSTEM.md §18. In addition to the list properties above:

- A map native acts only on a **map** place, a list native only on a list place; either refuses the other kind. Both pairs of a map place
  must be the pairs the store published, or the call is refused ("was changed by the host"); all 32 bytes zero is a host reset and an empty map.
- The key is compared by its own width (low `sizeof(K)` bytes), so a key can never read outside the key array; the index is never handed to a
  script and is checked only by natives, under the store's lock. A growth is all or nothing (three blocks charged and made, then committed).
- Work is bounded: probes, bytes moved and rebuilt index slots are charged to the budget before anything changes, so keys chosen to collide
  cost what they take (`tests/list_safety/budget_map_collide.ember`; control: store fault 7, probes not charged).
- Tests: the hostile programs `h_map_*` under guard pages with maps of unequal key and value sizes (faults 2 and 3 must kill a map program on
  the interpreter and the JIT; fault 1 cannot be seen by a script, a map has no views, and `list_store_test` reads old map blocks instead),
  `list_model` (random programs against a vector of pairs; faults 8, growth loses an entry, and 9, `remove` fills the hole with the last
  entry, must be found), `list_store_test` (wrong kind of native, two pairs, quota with three blocks, hot swap).
