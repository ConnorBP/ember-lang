# plan_CONSOLE_JIT: Ember Pocket carts on the native JIT

**Status:** plan, 2026-12-20. Branch `plan/console-jit` (from `origin/master` 4df8ecc). Line references are to that commit.

**User decision, verbatim:** "They NEED TO USE JIT". Console carts must run on the native JIT, not the ThinIR
interpreter (ROADMAP, "Ember Pocket on the ANS13: Carts on the JIT and Tick-Timed Audio", PR #61).

## 0. Summary

A prototype (uncommitted to this branch; see Appendix A) ran every shipped cart through the engine's existing JIT
backends on the host (x86-64 SysV) and on the Gaminja ANS13 (RK3326, Cortex-A35, AArch64). With **no optimization
passes and no register allocator**, only the emitters that already exist:

| Cart (1,800 ticks, the scripted input of 5.1) | ANS13 interpreter | ANS13 JIT | Speed-up | Host x64 interp -> JIT |
|---|---|---|---|---|
| `last_ember` | 3.94 ms/tick (max 6.2) | **0.20 ms** (max 0.38) | 19.6x | 0.26 -> 0.026 ms |
| `cinder_run` | 32.1 ms (max 44.9) | **0.96 ms** (max 1.47) | 33x | 1.97 -> 0.047 ms |
| `ridge_run`, as shipped | 64.3 ms (max 100.3) | **falls back** (see below) | - | 3.41 -> 0.057 ms |
| `ridge_run`, measurement variant (A.3) | 66.9 ms (max 111.9) | **1.19 ms** (max 1.86) | 56x | - |

Budget is 16.7 ms. Every JIT run produced the **same framebuffer hash, units (steps), audio record count and save
slot 0** as the interpreter, on all 16 carts on the host, and on every cart the ARM64 JIT can compile under QEMU and
on the device (5.2).

What this means:

1. **The JIT alone puts every cart far under budget on the ANS13.** The slowest measured, `ridge_run`, uses about
   7% of the frame. No codegen-quality work (passes, regalloc, hot natives) is needed for the goal.
2. **One real ARM64 blocker:** the ARM64 emitter cannot pass more than 8 integer argument words (AAPCS64 stack
   arguments, GA-PLAT-01, `docs/ROADMAP.md:1162`, refused at `src/thin_emit_arm64.cpp:1826-1838`). Four shipped carts
   have such a function: `homefire` (`place_item`, called by `rebuild`), `ridge_run` (`h_line`, `b_line`,
   `draw_buggy_pose`), `steamworks` (about 20 functions), `updraft` (`em_ledge`). With whole-cart fallback they stay
   on the interpreter on ARM64 (ridge_run about 64 ms). **Stage 3 (AAPCS64 stack arguments) is therefore required
   for the ANS13 goal.** x86-64 has no such limit.
3. **One trap-parity gap:** when a drawing native exhausts the budget, the interpreter traps right after the native
   returns (`budget exceeded (work charged by native 'cls')`, `src/thin_interp.cpp:1657-1670`); the JIT traps later
   at the next budget check with a different line and message, and keeps drawing until then. The headless suite
   caught it (section 10: "trap message names native 'rect'"). Stage 2 adds a post-native budget check to both
   emitters.
4. **The ARM64 JIT passes the full language suite on the real device:** 1,718 passed, 0 failed, 0 skipped in
   155 s on the ANS13 (QEMU: the same, 291 s). See section 6.
5. **Floats:** no shipped cart uses floats, so a dedicated float cart was run: 84 traced values identical for the
   interpreter and the JIT on x64, QEMU AArch64 and the ANS13 (4.4).

The rest of the contract (trap reasons and locations, hot swap, saves, units) already holds in the prototype. The
sandbox needs four additions to be "no weaker than the interpreter" (4.6): the post-native check, a script stack
sized for the depth limit, a per-call signature check on indirect calls, and noexcept natives.

---

## 1. Why carts use the interpreter today

The console core was designed web-first, then reused natively. The reasons are in the code and the plans:

1. **The web cannot JIT.** WASM has no user-allocated executable memory, so the WASM backend is a C++ interpreter
   over ThinIR (`src/thin_interp.hpp:1-14`). The console was specified as "a web page" whose core "runs it in the
   ThinIR interpreter (`src/thin_interp.cpp`) with per-call budget and depth limits"
   (`docs/planning/plan_RETRO_CONSOLE.md:70-75`).
2. **One core, one behaviour.** The same core builds natively (headless ctest, `console_run`) and under Emscripten,
   and verification "proves native == WASM == page path without a browser" (`plan_RETRO_CONSOLE.md:137`). Using the
   interpreter everywhere made native and web identical by construction, including budgets: "Both builds use the
   same budgets, so a cart traps at the same point on either" (`plan_RETRO_CONSOLE.md:128`).
3. **Recoverable traps with a source location.** Traps in the interpreter are C++ exceptions carrying a `Loc`
   (`src/thin_interp.hpp:84-101`); the console's only interpreter change was trap source locations
   (`plan_RETRO_CONSOLE.md:121`, section 2.17 at line 766). The runtime reads `interp_last_trap_loc()`
   (`console/core/console_runtime.cpp:560`).
4. **Native work charged to the same budget.** Drawing natives charge `(px >> 4) + extra` units
   (`console/core/console_device.cpp:105-118`), and "the interpreter traps right after the native returns"
   (RC58, `plan_RETRO_CONSOLE.md:266-274`). That rule is interpreter behaviour; the JIT backends trap at the next
   budget check (comment at `src/thin_interp.cpp:1657-1665`).
5. **Defence in depth for untrusted carts.** The interpreter checks malformed IR (vreg reads, frame bounds), checks
   every script call's word layout against the callee (K1, `src/thin_interp.cpp:701`, `1766-1794`), keeps frames on
   the heap and turns host C++ exceptions into traps (`console/core/console_runtime.cpp:552-556`). The engine's own
   threat model scopes the JIT to "untrusted-but-not-hostile" authors (`docs/spec/SAFETY_AND_SANDBOX.md:12-23`),
   while Market carts are internet-supplied.
6. **Platform reach at the time.** The console core is built only for WASM, Apple and the native Pocket
   (`CMakeLists.txt:3024-3045`); the comment there says the interpreter "is validated natively only on Apple". The
   Linux x86-64 and Linux AArch64 JIT hosts came later (PR #45).
7. **Determinism.** Frame hashes are pinned (`console/tests/golden.txt`) and are compared native vs node. Nothing in
   the code says the JIT was rejected for determinism; the interpreter "mirrors src/thin_emit_arm64.cpp's SEMANTICS
   exactly" (`src/thin_interp.hpp:5-8`), so the backends were always meant to agree. The prototype confirms they do
   on every cart.

None of these is a reason to keep the interpreter natively. Reasons 1 and 2 are why the web keeps it; 3 to 5 become
requirements on the JIT path (section 4).

## 2. The execution path today

All in `console/core/console_runtime.cpp` unless noted.

- **Compile** (`compile_inner`, 145-292): `tokenize` -> `parse` (all errors recorded; `link` rejected, 161-164) ->
  `assign_script_slots` -> `build_native_table` (console natives + `ext_math` only, 170) -> struct layouts (and
  `struct_tree_too_big`, 111-143) -> `sema` (no string key, 176-183) -> coroutine rejection (186-190) -> lifecycle
  annotations `@entry` / `@on_tick` / `@on_reload` checked with `host_signature_ok(..., HostThunk::Void)` (193-213)
  -> typed globals block (`compute_host_globals_layout`, `register_host_globals`, max 1 MiB, 216-233) -> global
  initializers (238-245) -> **`lower_function` per function** with `ctx` (248-275). No optimization pass runs. The
  `CodeGenCtx` sets `use_context_reg`, `emit_budget_checks`, `emit_depth_checks`, `use_gc_env = false`, the typed
  globals maps, the console natives, `dispatch_base = 0` and the function allowlist (`build_fn_allowlist`,
  263-265).
- **Load** (`runtime_load`, 637-668): compile; on failure the old program keeps running; on success `migrate`
  (hot swap, 431-506) copies plain globals by qualified name, type string, size and layout fingerprint, then the old
  module is destroyed (663), the music ghost rule runs (664) and `start_module` (582-623) runs `@entry` (cold) or
  `@on_reload` (swap) under the setup budget. `runtime_validate_source` (670-676) compiles without installing (Market
  download verification). `runtime_reset` (678-695) restores the initial globals image and cold-starts.
- **Tick** (`runtime_tick`, 697-713): latch input, `run_slot(@on_tick, tick_budget)`, record units, then the music
  sequencer step (none after a trap).
- **One call** (`run_slot`, 538-571): a fresh `context_t` per call with `budget_remaining = budget`,
  `max_call_depth = 256` (`kDefaultMaxDepth`, `console/core/ember_console.hpp:43`), the active-context scope that
  drawing natives charge (`device_set_active_ctx`, `console/core/console_internal.hpp:145-146`), then
  `interpret_thin_i64_safe(*m.dispatch[slot], m.dispatch, m.ctx, &ectx, nullptr, 0, &trapped)`. Units used =
  budget - remaining (557).
- **Budget (steps).** Lowering emits `BudgetCheck` ThinOps with a precomputed AST cost: one at function entry
  (`src/thin_lower.cpp:2358`) and one at every loop latch (5788, 5819, 5856, 6000, 6121); the op is built at
  1251-1256. The interpreter traps when `remaining <= 0 || remaining <= cost`, else subtracts
  (`src/thin_interp.cpp:1986-1996`); a function without an explicit block-0 check is charged its instruction count
  at entry (974-990). Defaults: 1,000,000 per tick, 10,000,000 per setup call (`ember_console.hpp:41-42`).
- **Traps** (`run_slot` 558-569, `record_trap` 573-578): status TRAPPED, a `trap<TAB>line<TAB>col<TAB>message`
  record with `<phase>: <reason>[: <detail>]` (`plan_RETRO_CONSOLE.md` 2.12), `ec_stat(11)`/`(12)` give line and
  phase; ticks stop until `ec_resume`, a load or a reset.
- **Natives.** `CallNative` resolves `meta.native_name` in `ctx.natives` and calls the C function through a typed
  dispatcher (`src/thin_interp.hpp:33-35`). Every console native takes `int64_t` (or `u8*`, `int64_t`) and returns
  `int64_t` or void (`console/core/console_device.cpp:4-9`, registered by `reg`, 980-1004).
- **Indirect calls.** Fn handles are slot numbers. Lowering emits `CallTargetGuard` (range + allowlist bit,
  `src/thin_lower.cpp:1258-1281`) because the console sets `fn_allowlist_base` / `fn_slot_count`; the interpreter
  also checks the callee's word layout (K1).
- **Globals.** One byte store per module (`gb_store`), base address baked as `ctx.globals_base = gb.base` (233, 250).

## 3. What the engine's JIT already offers

- **Pipeline.** `compile_func_checked` (`src/codegen.hpp:475`, `src/codegen.cpp`) lowers to the same ThinIR,
  optionally runs passes and regalloc, then calls `emit_x64` or `emit_arm64` (`src/codegen.cpp:7243-7245`). On
  AArch64 and Linux x86-64 the IR backend is forced on (`src/codegen.cpp:7026-7031`): the tree-walker is Win64-only.
  `compile_publish_module_checked` (`src/module_build.hpp`, `.cpp`) is the staged, all-or-nothing publication host
  boundary. `finalize` (`src/engine.hpp:111`, `src/engine.cpp:170-198`) maps the bytes.
- **W^X.** `alloc_executable` maps RW, copies, flips RX; never writable and executable at once; MAP_JIT and
  `pthread_jit_write_protect_np` on Apple Silicon (`src/jit_memory.hpp:1-12`, `src/jit_memory.cpp:83-95`).
- **Entry.** Host->JIT thunks `ember_call_void` / `_i64` install the context register (r14 on x64, x19 on ARM64)
  (`src/engine.hpp:119-149`; Linux x64 `src/linux_x64_thunks.S`, ARM64 `src/darwin_arm64_thunks.S`, selected at
  `src/engine.cpp:1405-1413`).
- **Traps.** With `CodeGenCtx::trap_stub` set, every trap site calls the stub with (ctx, reason, detail); the host
  stub records the reason and `longjmp`s to a checkpoint the host set with `EMBER_SETJMP`
  (`src/codegen.hpp:141-148`, `src/context.hpp:1-16`, `examples/ember_cli.cpp:254-268`). The x64 emitter's
  `emit_trap` is at `src/thin_emit.cpp:396-430`.
- **Trap locations.** `CodeGenCtx::debug_trap_locs` records a pc -> (line, col) table per function and calls a
  capture function before the stub on both x64 and ARM64 (`src/trap_locs.hpp`, `src/thin_emit.cpp:365-395`,
  `src/thin_emit_arm64.cpp:915`); the host reads `context_t::last_trap_loc` (`src/context.hpp:290`). Only the cold
  trap paths change; hot code is unchanged.
- **Budget and depth.** `BudgetCheck` and `DepthCheck` are emitted from the same ThinOps with the same semantics as
  the interpreter: compare before subtract, `<= 0` or `<= cost` traps (`src/thin_emit.cpp:432-458`,
  `src/thin_emit_arm64.cpp:962-1010`), depth `< max - 1` (`src/thin_emit.cpp:460-490`). The block-0 fallback
  charge is mirrored (`src/thin_emit.cpp:2716`, `src/thin_emit_arm64.cpp:2313`). Costs above `INT32_MAX` are
  saturated; console budgets are at most `INT_MAX` (`ec_set_limits` takes `int`), so both backends trap at the same
  check.
- **Bounds, division, call targets.** `BoundsCheck`, `DivOverflowCheck` and the `CallTargetGuard`
  (`src/thin_emit.cpp:519`) are emitted from the same IR.
- **Pending traps** (extension-store quotas) are delivered "at the next budget check" in JIT code
  (`src/context.hpp:139-143`); the console registers no store natives, so this path is unused.
- **Not offered:** a post-native budget check (RC58), a per-call callee layout check (K1), a stack sized for the
  depth limit (embedder requirement, `src/lifecycle.hpp:409-438`), unwinding of C++ exceptions through JIT frames
  (`SAFETY_AND_SANDBOX.md:126-142`), and ARM64 stack-passed arguments (GA-PLAT-01).

## 4. Design

### 4.1 Shape

- The JIT path lives in `console/core/console_runtime.cpp` (plus a small `console_jit.{hpp,cpp}` if it grows),
  compiled only when `EMBER_WASM_INTERP` is not defined. The web keeps the interpreter and its behaviour (goldens)
  must not change. Its **build inputs do change**: `tools/console_inputs_hash.sh` hashes every `src/*.cpp`, every
  header in `src/` and `extensions/`, all of `console/core/` and `CMakeLists.txt`, so any stage touching them must
  rebuild both web modules and re-stamp `console/web_module_inputs.txt` (section 8).
- **One lowering, two consumers.** Keep lowering exactly as today (`compile_inner` 248-275), so the interpreter
  table always exists. Then, when the JIT is enabled, emit each already-lowered `ThinFunction` (a copy) with a JIT
  `CodeGenCtx` = the module `ctx` plus `trap_stub`, `dispatch_base` = the module's JIT entry table,
  `debug_trap_locs = true`. Same IR means the same `BudgetCheck` costs, so the same units by construction. (The
  prototype re-lowered through `compile_func_checked` and still matched; emitting from the shared IR removes the
  second lowering from the measured JIT load time, and any possibility of drift.)
- Before emission run `verify_thin_function_for_codegen` (fail closed). Any per-function failure (verify, emitter
  refusal such as GA-PLAT-01, exception, finalize) makes the **whole module** fall back to the interpreter, logged
  once with the reason (4.8). Mixing backends inside one module is not supported (fn handles index one table).
- No passes and no regalloc in v1 (Decision D3). Measured: regalloc gained 8% on the device and slowed `cinder_run`
  on x64 (0.029 -> 0.042 ms); passes tripled compile time for no gain. The budget headroom is about 14x.
- Exec pages are owned by the `Module` and freed in its destructor (after `migrate`, when no JIT frame is live).
  `runtime_validate_source` never emits code.

### 4.2 Calling

`run_slot` gets a JIT branch: build the same fresh `context_t`; keep `ActiveCtxScope` and `StoreContextScope`; set
`has_checkpoint`, `EMBER_SETJMP(ectx.checkpoint)`, `ember_call_void(entry, &ectx)`; the console trap stub records
`last_trap` / `last_error` and `EMBER_LONGJMP`s back. Units and the value come out exactly as today. On a trap,
`out.loc = ectx.last_trap_loc.site` and the message is built by the same code (`trap_reason_str(effective_trap)`,
`effective_trap_detail`). Locals modified between setjmp and longjmp are `volatile`. The checkpoint, the thunk and
the trap all run on the same stack (4.6.3), so glibc's `__longjmp_chk` is satisfied.

### 4.3 Steps, budget and traps

- **Units equality is structural.** Same IR, same costs, same compare-before-subtract rule. Measured: `max_units`
  and `avg_units` equal on every cart, host and ARM64 (5.2). Per-tick units equality is a gate (section 9).
- **Does the budget trap have to fire at exactly the same step?** Yes, and it does for script work: the trap fires
  at the same `BudgetCheck` with the same `remaining`. A budget trap is a failure state for a cart (ticks stop), but
  the trap record (line, col, message) and the framebuffer at the trap are visible and pinned by the headless
  suite, so exactness matters. The one exception is native-charged exhaustion (RC58): **Stage 2** adds, after every
  `CallNative` (both emitters, gated by a new `CodeGenCtx::native_budget_recheck`): `if (budget_remaining <= 0)`
  trap `BudgetExceeded` with detail `budget exceeded (work charged by native 'NAME')`, and `if (pending_trap !=
  None)` deliver it. `emit_trap` bakes the detail as a raw host `const char*`
  (`src/thin_emit.cpp:396-430`), so the per-native string must live as long as the code: either append it to the
  function's rodata and address it through a `FunctionRodataBase` fixup (as `ConstStringRef` does; `finalize`
  patches it, `src/engine.cpp:170-190`), or intern it in a module-owned string table whose address is baked. Never a
  temporary. Measured gap today (t3, host and device): interpreter `7:9 budget exceeded (work charged by
  native 'cls')`, JIT `6:5 budget exceeded`.
- **Trap reasons and locations.** With `debug_trap_locs` the JIT matched the interpreter's reason, line and column
  for bounds, budget (loop), division by zero, signed division overflow and call depth, on x64 and on the device
  (5.3). Without it the location is 0:0 (the prototype's 5 section-10 failures). Cost of locations: 0.215 vs
  0.201 ms/tick on the device for `last_ember` (noise level); only cold trap paths change.
- **Exit-order bug found.** The debug-locs registry is a function-local static (`src/trap_locs.cpp:40`) created
  after `g_rt`; at exit it is destroyed first, then `~Module` frees pages and unregisters into it: double free,
  SIGSEGV after the output. Fix: make the registry immortal (`static auto* m = new std::map<...>`), as the
  prototype did. Hot swap itself (pages freed mid-run) is fine.

### 4.4 Integer and float semantics

Both emitters and the interpreter implement the same ThinOps, and the interpreter's header promises bit-identical
results to `emit_arm64` (`src/thin_interp.hpp:5-8`). **No shipped cart uses `f32` or `f64`** (all fixed-point), so
the 16-cart match proves integer semantics only. Floats were measured with a dedicated cart (tf, 28 values per tick,
3 ticks): `f64` and `f32` multiply-add chains over 60 iterations, `(a*1e10)*(b*1e-10)+c`, `0.1+0.2-0.3`, the f32
`sqrt`/`sin`/`cos` natives, `%` with negative operands, NaN and infinity compares, NaN/inf/huge/negative casts to
`i64`, `i64 -> f64/f32` rounding at 2^53, all traced as scaled integers. **All 84 values are identical across the
interpreter and the JIT on the host (x64), under QEMU (AArch64) and on the ANS13: six configurations.** Integers,
from every cart plus a targeted cart (t6):
NaN -> i64 cast is 0, 1e30 -> i64 saturates to `INT64_MAX`, `-7 / 2 = -3`, `-7 % 2 = -1`, `-8 >> 1 = -4`,
`1 << 63 = INT64_MIN`, `n << 70` masks the count (64), `INT64_MIN / -1` traps `DivOverflow`, division by zero traps
`DivByZero`. Neither emitter contains a fused multiply-add (no `fmadd`/`vfmadd` in `src/thin_emit*.cpp`,
`src/arm64_emitter.hpp`, `src/x64_emitter.hpp`); every `FMul`/`FAdd` is a separate rounded op. `ext_math` natives
are the same C functions under both backends. Stage 1 adds `-ffp-contract=off` to `ember_console_core` and the
interpreter TU (GCC's GNU-mode default is `fast`), and a float parity cart to the headless suite, so a future
emitter peephole cannot introduce contraction silently. The web is unaffected (it keeps the interpreter), and
native-vs-web parity is already pinned by the existing node runs.

### 4.5 Natives, globals, allowlist

Unchanged surface: the JIT calls exactly the natives in `ctx.natives` (console + `ext_math`), resolved at emit
time; scripts cannot name any other symbol. The globals base and the allowlist base are baked as today. The device
active-context pointer is set by `ActiveCtxScope` around the JIT call, so native work charging works unchanged
(proved by equal units).

### 4.6 Sandbox: no weaker than the interpreter

Shared trust base: the same lexer, parser, sema (frame budget 32 KiB per function, `src/sema.cpp:117`; fn handles
must be initialized; no raw pointers), the same lowering and the same guard ops. What differs, and what the plan
does about it:

1. **RC58 / pending traps** - Stage 2 (4.3).
2. **Callee layout check on indirect calls (K1).** The interpreter traps `BadCallTarget` when a handle's callee has
   a different parameter word layout; the JIT checks only range + allowlist. Sema currently prevents forging
   (zero-filled handle globals and locals are rejected; tested in the prototype), so this is defence in depth.
   Stage 4: give each module a per-slot signature-id table (a hash of the callee's word layout and return shape)
   and extend `CallTargetGuard` in both emitters to compare the call site's id (one load + compare). Decision D6.
3. **Native stack.** JIT frames live on the thread stack; interpreter frames live on the heap. Lowered frames go up
   to about 32 KiB plus temps (shipped carts: at most 12 KiB, `homefire` `load_sprites_items`), times depth 256 is
   about 8.2 MiB, which is the whole default main stack. Measured: a 32 KiB-frame recursion traps cleanly at depth
   256 on an 8 MiB stack, but the same cart under `ulimit -s 1024` is a SIGSEGV with the JIT and a clean trap with
   the interpreter. Stage 4: run JIT calls on a dedicated reserved stack of `host_script_stack_bytes(256)` (about
   49 MiB of address space, lazily committed, guard page; `src/lifecycle.hpp:415-424`), switching to it for the
   whole of `run_slot` (checkpoint included). Until it lands: a static check (max lowered frame x depth + 256 KiB
   reserve <= `safety::stack_headroom_bytes()`) chooses the interpreter when it does not fit. Clamping the depth is
   not acceptable (it moves the StackOverflow trap away from the web's). Decision D4.
4. **Host exceptions.** C++ exceptions cannot unwind through JIT frames (`SAFETY_AND_SANDBOX.md:126-142`). Stage 2:
   `reg` (`console/core/console_device.cpp:980`) wraps every native in a `noexcept` shim that catches, sets a pending
   trap `BudgetExceeded` with `host exception: ...` (the interpreter's current mapping,
   `console_runtime.cpp:552-556`), returns 0, and the post-native check delivers it.
5. **Malformed IR.** The interpreter's frame-bounds and vreg checks guard against lowering bugs. The JIT path runs
   `verify_thin_function_for_codegen` before emission and falls back on failure.
6. **Emitter bugs become native-code bugs.** Mitigation is evidence: both-backend parity on every console test, the
   language suite on ARM64 hardware (section 6), and Stage 4's differential fuzz (the docs-insert and frontend fuzz
   corpora run on both backends, comparing trap records, units and framebuffer).
7. **W^X, no anonymous RWX.** Kept by `alloc_executable`. BTI/PAC: the existing `test_bti_aarch64.sh` CI job must
   also run the console JIT path (Stage 6).

With 1 to 5 done the JIT enforces every check the interpreter enforces, at the same points. Market carts are still
code compiled by our frontend, never IR or machine code from the network. Whether internet-supplied Market carts
get the JIT on day one is Decision D1.

### 4.7 Hot swap, reset, saves, watchdog, Market

- **Hot swap (`--swap`).** The new module is compiled and JIT-emitted before anything changes; if compile fails the
  old program, its code and state are untouched (`runtime_load` 652-655). Migration copies globals between the two
  stores exactly as today; then the old module (and its pages) is destroyed. Measured: `--swap` at tick 300 with the
  JIT gives the same SWAP record, units, audio, saves and hash as the interpreter, with pages freed mid-run.
- **Reset** restores the globals image in place (the baked base address stays valid).
- **Saves** are device state, untouched by the backend (saves0 equal on every cart).
- **Boot watchdog** (`console/native/pocket_host.cpp:348-366`, `504-534`): a launcher override from disk writes
  `launcher.booting` before load and clears it after the first clean tick; a crash in between quarantines the
  override on the next start. Unchanged with the JIT. A JIT crash in a normal cart is not covered; Stage 5 adds the
  kill switch and an optional per-cart quarantine marker (Decision D2).
- **Market trust** (`console/core/console_market.cpp:211-226`, 407-501): signatures decide what may be installed
  and what may replace the bootloader; they do not change how code runs. The plan keeps that separation unless D1
  says otherwise.

### 4.8 Fallback, switches, logging

- `ec_set_backend(int)` (0 auto, 1 interpreter) and `ec_stat(16)` = backend of the current module (0 interpreter, 1
  JIT x64, 2 JIT ARM64); `ec_backend_reason()` returns the fallback reason. ABI version stays 1 (additive exports).
- Native frontends: JIT by default; `--interp` and `EMBER_POCKET_INTERP=1` force the interpreter. One line per load
  to stderr when not quiet: `backend: jit-arm64` or `backend: interpreter (<reason>)`.
- `console_run --backend interp|jit|auto` (default auto) and the same env var, so every existing script can run
  both ways.

### 4.9 Platforms

| Platform | Console core today | Plan |
|---|---|---|
| Linux x86-64 | native Pocket (`EMBER_BUILD_POCKET_NATIVE`) | JIT (measured) |
| Linux AArch64 (ANS13, RK3326 handhelds, QEMU CI) | native Pocket, old-glibc build | JIT after Stage 3 (measured for carts without 9+ word calls) |
| macOS ARM64 | built on APPLE | JIT (same `emit_arm64`, MAP_JIT); needs Stage 3 too; validate on a Mac |
| Windows | not built (`CMakeLists.txt:3026-3030`) | out of scope until the Pocket frontend builds there |
| Web (WASM, wasm2js) | interpreter | unchanged |

## 5. Measurements

### 5.1 Method

- Prototype worktree `/home/connor/ember-lang-consolejit-proto`, branch `proto/console-jit-ans13` (from `4918824`;
  `src/` and `console/core/` are identical to master). `EMBER_CONSOLE_JIT=1` switches `run_slot` to the JIT;
  `EMBER_CONSOLE_JIT_LOCS=1` turns on trap locations; `_RA`, `_PASSES` for the variants. `console_run` prints
  `TIMING mean_ms max_ms` around each `ec_tick`, and an optional SIGPROF PC sampler (`EMBER_PROF=file`).
- Input: `30:64,36:0,60:64,66:0,90:16,96:0,120:64,126:0`, then `t:18,t+8:2` every 40 ticks from 150 (to 1790).
  1,800 ticks. Device: ANS13 headless over ssh, EmulationStation running (about 70% of one core), governor
  `performance`, 1.296 GHz.
- Device build: old-glibc toolchain (`console/linux/toolchain-aarch64-rk3326-oldglibc.cmake`, sysroot
  debian-buster-arm64), Release.

### 5.2 Parity across all carts

Host x86-64, 1,800 ticks, interpreter vs JIT with trap locations (ms/tick means; hash, units, audio, saves0 equal on
every line):

| Cart | interp | JIT | | Cart | interp | JIT |
|---|---|---|---|---|---|---|
| blaze_maze | 0.838 | 0.063 | | last_ember | 0.262 | 0.026 |
| cinder_run | 1.970 | 0.047 | | launcher | 0.181 | 0.024 |
| ember_pinball | 1.043 | 0.054 | | mosskeep | 2.301 | 0.098 |
| ember_pong | 0.346 | 0.016 | | ridge_run | 3.408 | 0.057 |
| hello | 0.021 | 0.007 | | steamworks | 1.653 | 0.038 |
| homefire | 0.345 | 0.057 | | sunward | 0.517 | 0.066 |
| iron_crater | 0.914 | 0.031 | | tidewatch | 0.764 | 0.034 |
| updraft | 0.348 | 0.042 | | warmlings | 0.483 | 0.020 |

ARM64 (QEMU cortex-a35 and the ANS13, 600 ticks): 12 carts MATCH; `homefire`, `ridge_run`, `steamworks`, `updraft`
FALLBACK (GA-PLAT-01). ANS13 600-tick means, interpreter -> JIT: blaze_maze 10.7 -> 0.88, cinder_run 34.5 -> 1.03,
ember_pinball 14.8 -> 0.70, ember_pong 6.2 -> 0.31, hello 0.17 -> 0.05, iron_crater 13.4 -> 0.65, last_ember 3.8 ->
0.22, launcher 3.2 -> 0.31, mosskeep **45.8** -> 1.65, sunward 9.6 -> 1.03, tidewatch 16.7 -> 0.73, warmlings 10.0
-> 0.45 (Appendix B). Besides the ROADMAP's two slow carts (ridge_run, 71.2 ms at 600 ticks, and cinder_run), two
more are over budget on the device today: mosskeep (45.8 ms; 1.65 ms on the JIT) and steamworks (33.5 ms; falls
back until Stage 3), with tidewatch at the edge (16.7 ms; 0.73 ms on the JIT).

The full console headless suite (`console_headless_test`, 3,361 checks: goldens for last_ember @600/1800/3600,
hello, homefire, hot swap, migration, traps, music, sizes) run with the JIT and trap locations on the host, on the
final prototype commit `6237205` (with the page freeing and the registry fix): all pass except one, "trap message
names native 'rect'" (RC58, Stage 2), and the process exits cleanly. Without trap locations, 4 more location checks
fail. The 1,023-struct migration cart falls back to the interpreter (`IR_MAX_STRUCT_LAYOUTS`,
`src/thin_ir_ser.hpp:147`, in the pre-emit verifier) and passes.

### 5.3 Traps (host x64 and ANS13, interpreter vs JIT with locations)

| Test cart | Interpreter | JIT |
|---|---|---|
| t1 index past a `[4]` array | `8:18 @on_tick: bounds check: index out of range` | same |
| t2 infinite loop in a callee | `4:5 @on_tick: budget exceeded` | same |
| t3 `cls` in a 1,000-iteration loop | `7:9 ... (work charged by native 'cls')` | `6:5 @on_tick: budget exceeded` |
| t4 division by zero | `8:32 @on_tick: divide by zero: integer division by zero` | same |
| t5 unbounded recursion | `2:32 @on_tick: stack overflow: call depth exceeded` | same |
| t6 casts, shifts, `MIN / -1` | 7 identical `tracen` values, `18:12 division overflow` | same |
| t7b 32 KiB frames, recursion in `@entry` | `6:12 @entry: stack overflow` at units 3,068,681 | same (8 MiB stack; host and device) |
| tf floats (4.4), 84 traced values | host x64, QEMU and ANS13 interpreter | identical on all three JITs |

### 5.4 Is the JIT alone enough on the device? Yes

- Worst measured cart on the ANS13 with the JIT: `ridge_run` (variant) 1.19 ms mean, 1.86 ms max, about 7% / 11%
  of 16.7 ms. `mosskeep` 1.65 ms. With trap locations: last_ember 0.215, cinder_run 0.991, ridge_run 1.232 ms.
- Remaining gap for ridge_run as shipped is not speed but GA-PLAT-01 (Stage 3).
- **Where JIT time goes** (ANS13, ridge_run variant, SIGPROF, 673 samples at the kernel tick): 67% JIT code
  (`sin_fp` 13%, `draw_terrain_col` 8%, `stage_terrain_y` 5%, `update_vehicle` 4.5%, `draw_terrain` 4.2%,
  `solve_wheel` 4.0%), 17% console natives (`fill_screen` 9%), 12% libc (memset/memcpy). No hot native or cart hot
  spot needs work for the budget; `sin_fp` (a script-level fixed-point sine) is the first candidate if a cart ever
  needs it.
- **Where interpreter time goes** (same cart, 11,615 samples): 35% libc (allocation and copies per call), at least
  12% `unordered_map` lookups (vreg tables), 4% `Type` queries, under 1% natives. The interpreter's overhead is
  structural (allocation and hashing, which suffer most on the A35's small caches); that is why carts were about
  27x slower on the device than on the desktop while a plain C loop is only 4.9x slower.
- **Load time** (process start to first tick, `--ticks 0`, device): last_ember 355 -> 577 ms, cinder_run 727 ->
  1,207 ms, ridge_run 919 -> 1,530 ms. In-process JIT compile (with the prototype's double lowering): 214 / 458 /
  605 ms for 62 / 96 / 181 functions (not split further; emitting from the shared IR, 4.1, removes the second
  lowering). Decision D8.
- Code size: 0.29 / 0.52 / 0.75 MB of machine code (one mmap per function).

## 6. ARM64 JIT on real hardware (ANS13)

**Result: 1,718 passed, 0 failed, 0 skipped in 155 s** (`tests/run_lang_tests.sh`, the language suite that runs
every runtime and trap test through `ember_cli`, i.e. through `emit_arm64` on AArch64). QEMU cortex-a35 with the
same binaries: 1,718 / 0 / 0 in 291 s.

How to run it:

1. In a worktree at `4918824` or later (`feat/ans13-port`): configure with the old-glibc toolchain
   (`cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=console/linux/toolchain-aarch64-rk3326-oldglibc.cmake
   -DEMBER_AARCH64_SYSROOT=$HOME/sysroots/debian-buster-arm64 -DCMAKE_BUILD_TYPE=Release -DEMBER_BUILD_VST3=OFF
   -DEMBER_BUILD_LINUX_CONSOLE=ON -DEMBER_LINUX_HEADLESS_ONLY=ON -B build_ans13`).
2. The toolchain only links `console/linux/glibc_compat.c` (`__libc_single_threaded`, `arc4random`) into the Pocket
   executables, so `ember_cli`, `ember_check` and `sema_check` fail to link. Add the shim to those three targets when
   `EMBER_GLIBC_COMPAT` is on (the prototype appended a 7-line `foreach` to `CMakeLists.txt`; Stage 6 lands it).
   Build `ember_check sema_check ember_cli`.
3. Copy the three binaries to `<dir>/build`, and `tests/run_lang_tests.sh` plus `tests/lang/` to `<dir>/repo/tests`
   (only `tests/lang` is read), with `ssh ... 'cat > path' < file` and a `tar czf - | ssh 'tar xzf -'` pipe (no
   scp/sftp on the device). Use `/storage/roms/ports/emberpocket_test/` (tmpfs `/tmp` is RAM, and the device has
   about 80 MB free).
4. `cd <dir>/repo && nohup nice -n 5 bash tests/run_lang_tests.sh <dir>/build > <dir>/lang_device.log 2>&1 &`
   (bash 5.2, `timeout` and `python3` are on the image). Headless only.

Stage 6 turns this into `tools/ans13_lang_suite.sh`.

## 7. The native frontend's catch-up rule and the PERF line

**Today** (`console/native/pocket_sdl.cpp:764-777`): each frame `dt` is capped at 0.1 s and added to `accum`; at most
4 ticks run per frame; nothing clamps `accum` afterwards. So an over-budget cart runs 4 ticks per frame forever (at
60 ms/tick that is about 4 frames/s and 17 ticks/s: slow motion), and the backlog keeps growing by up to 33 ms per
frame. When the cart becomes cheap again (menu, pause, a quiet section) the backlog drains at 4 ticks per frame, a
fast-forward burst. With the JIT no shipped cart comes near this, but a Market cart can.

**Recommendation (Decision D7):** keep "at most 4 ticks per frame" and the 0.1 s cap, and clamp the backlog after
the loop: `accum = std::min(accum, tick_sec)`. A slow cart then plays in plain slow motion without bursts. Verify on
the device with the PERF line before changing anything else.

**PERF line** (Stage 5), env `EMBER_POCKET_PERF=1`, printed to stderr once per second of wall time:

```
PERF t=12 ticks=60 tick_ms=0.21/0.52 units=68106/93540 steps_frame=1.00/2 draw_ms=0.40/0.91 present_ms=3.1/8.7 frames=60 backlog_ms=4 backend=jit-arm64
```

mean/max over the second: tick ms (`ec_tick` wall time), units (`ec_stat(1)`, the steps), ticks per frame, draw ms
(the model draw plus border update), present ms (`present_gl` / `render_frame`, including the swap). Counters reset
each second. `console_run` gets the same numbers as `--timing` (the prototype's `TIMING` line).

## 8. Staged implementation plan (for Sonnet implementers)

Each stage is one branch from master, one PR. Rules for every stage:

- No recursive deletes. Run the console gate (`tools/check_console_web.sh`) only from a scratch copy, as the
  workflow describes; it must end rc 0 with no `::error` line.
- **Web modules:** every stage that touches `src/`, `extensions/`, `console/core/` or `CMakeLists.txt` (Stages 1 to
  4, and Stage 6's CMake change) changes the web build-input hash. Such a stage rebuilds both modules
  (`tools/build_console_web.sh` and `--fallback`), commits `web/console/ember_console.js`,
  `web/console/ember_console_js.js` and the re-stamped `console/web_module_inputs.txt`, and shows the node goldens
  unchanged. JIT-only code sits under `#if !defined(EMBER_WASM_INTERP)`; shared code (the `reg` noexcept shims, the
  new `ec_*` exports, which report "interpreter" on the web) is compiled into the modules on purpose. Stages 0 and 5
  touch only `console/tools/`, `console/native/`, `console/linux/` and `tools/` and need no rebuild.

### Stage 0 - measuring tools (small)

- Files: `console/tools/console_run.cpp` (`--timing`: TIMING line, mean/max `ec_tick` ms), `tools/perf/cart_cmp.sh`
  (both backends over every cart, compares hash/units/audio/saves0; takes a runner prefix for QEMU), and
  `tools/perf/prof_symbolize.py` with a SIGPROF sampler behind `--prof FILE` in `console_run`.
- Tests: `console_run --timing` prints one TIMING line (extend `console/linux/test_headless.sh`).
- Done when: the tools reproduce the 5.2 host table with `--backend` once Stage 1 lands.

### Stage 1 - console JIT core (x64 and ARM64), switchable, default off

- Files: `console/core/console_runtime.cpp` (+ `console_jit.{hpp,cpp}` if cleaner), `console/core/console_abi.cpp`
  (`ec_set_backend`, `ec_stat(16)`, `ec_backend_reason`), `console/core/ember_console.hpp`, `CMakeLists.txt`
  (`-ffp-contract=off` on `ember_console_core`; link nothing new: no `ember_ext_opt`), `src/trap_locs.cpp` (immortal
  registry), `console/tools/console_run.cpp` (`--backend`).
- Work: 4.1 and 4.2 (emit from the shared IR, verify, whole-module fallback with reason, trap stub + checkpoint +
  `debug_trap_locs`, pages owned by `Module`), the interim stack rule of 4.6.3 (max lowered frame x depth + 256 KiB
  must fit `safety::stack_headroom_bytes()`, else the interpreter with reason "stack"), `console_headless_test
  --backend jit|interp|auto`, a second ctest `console_headless_jit`.
- Tests: `console_headless` (interp) unchanged; `console_headless_jit` passes everything except the RC58 check,
  which is marked expected-fail until Stage 2; a fallback test (the 1,023-struct ladder cart reports
  `ec_stat(16) == 0` and a reason); hot swap with page freeing under ASan on the host; the t7 cart (32 KiB frames)
  under `ulimit -s 1024` falls back and traps like the interpreter instead of crashing.
- Done when: `cart_cmp.sh` shows MATCH for all 16 carts on x64 and for the 12 non-GA-PLAT-01 carts under QEMU, both
  ctests green on Linux x64, Linux AArch64 QEMU and macOS.

### Stage 2 - trap parity and native safety

- Files: `src/codegen.hpp` (`native_budget_recheck`), `src/thin_emit.cpp`, `src/thin_emit_arm64.cpp` (after every
  `CallNative`: budget `<= 0` -> trap with the native-named detail; pending trap -> deliver), `src/thin_interp.cpp`
  unchanged, `console/core/console_device.cpp` (`reg` wraps natives in noexcept shims that raise a pending trap).
  The detail string is owned by the emitted function (rodata + `FunctionRodataBase` fixup) or by the module (4.3),
  never a pointer into a temporary.
- Tests: emitter unit tests in `tests/emit_x64_sysv_test.cpp` and `tests/emit_arm64_test.cpp`; headless cases: t3
  (loop of `cls`), a `rect` budget case, a native that throws (test-only native) -> same trap record both backends.
- Done when: `console_headless_jit` is fully green (no expected-fail) on x64, QEMU and macOS; the framebuffer at an
  RC58 trap is equal between backends.

### Stage 3 - AAPCS64 stack arguments (GA-PLAT-01), the critical path

Independent of Stages 0 to 2: **start it in parallel with Stage 1.** It is the only thing between the four affected
carts and the JIT on the ANS13. Split in two:

**3a - script-to-script, 8-byte integer words** (unblocks `homefire`, `ridge_run`, `steamworks`, `updraft`; every
wide function there takes only `i64`/`bool` words).

- Files: `src/thin_emit_arm64.cpp`, `src/aapcs64_classify.cpp` (assign stack slots past x7 instead of throwing),
  `docs/spec/CODEGEN_SPEC_ARM64.md`.
- Callee: the prologue is `stp x29, x30, [sp, #-16]!; mov x29, sp` (`src/thin_emit_arm64.cpp:1279-1294`), so the
  caller's SP at entry is `x29 + 16` and incoming stack word k is at `[x29 + 16 + 8k]`; copy each into its frame home
  in the prologue, as register params are. Re-check this if anything that moves SP is ever emitted before the `stp`
  (a BTI landing pad does not).
- Caller: `CallScript`, `CallIndirect`, `CallCrossModule`: reserve a 16-byte-aligned outgoing area at the bottom of
  the frame (`plan_frame`) and store words 8.. at `[sp + 8k]` before the `blr`. The callee never pops it.
- Tests: `tests/aapcs64_classify_test.cpp`, `tests/emit_arm64_test.cpp`, new `tests/lang/runtime_many_params_*.ember`
  (9 to 20 i64 words, recursion, fn handles and lambdas with wide signatures, a wide call inside a loop with budget
  checks), run under QEMU and on the device.
- Done when: the four carts JIT on ARM64 and MATCH the interpreter (QEMU and the ANS13); the language suite is still
  1,718/0/0 on the device.

**3b - the rest of GA-PLAT-01** (no shipped cart needs it): slices and small structs straddling x7 and the stack,
float arguments past v7, natives with more than 8 words (no console native needs it: the widest take 4 `int64_t`,
`console/core/console_device.cpp:1023-1075`; `ext_math` takes 1 or 2), narrow stack arguments. Before 3b, verify how
Apple's arm64 ABI lays out narrow stack arguments (Darwin packs them at natural size, AAPCS64 uses 8-byte slots):
`src/dispatch_abi.hpp:227-236` treats Linux and Darwin AArch64 as one convention, which holds only while every
argument is in a register. Done when ROADMAP GA-PLAT-01 is ticked.

### Stage 4 - sandbox hardening

- Files: a stack-switch helper (`console/core/console_jit_stack.cpp`, using `ucontext` on Linux/macOS or a 20-line
  `.S` per arch modelled on `src/linux_x64_ctx_switch.S` / `src/darwin_arm64_ctx_switch.S`), the per-slot signature
  table in `src/thin_emit.cpp`, `src/thin_emit_arm64.cpp` and the console module, a differential fuzz driver
  (`console/tests/jit_diff_fuzz.cpp`) over `tests/fuzz` and the docs-insert corpus.
- Tests: the 32 KiB-frame recursion traps identically under `ulimit -s 1024` with both backends; a forged-handle test
  through a test-only lowering hook traps `BadCallTarget` in both backends; fuzz: N thousand programs, equal trap
  records, units and hashes.
- Done when: all of 4.6 is either implemented or explicitly waived by the user (D4, D6).

### Stage 5 - frontends

- Files: `console/native/pocket_sdl.cpp`, `console/native/pocket_host.cpp`, `console/linux/main.cpp`.
- Work: JIT default on, `--interp` / `EMBER_POCKET_INTERP=1`, the backend line per load, the PERF line, the backlog
  clamp (D7), optional per-cart JIT quarantine marker (D2).
- Tests: `console/linux/test_headless.sh` both backends; `test_live_run.sh`; PERF line format test.
- Done when: the user plays Last Ember, Ridge Run and Cinder Run on the ANS13 at full speed (PERF tick max < 4 ms).

### Stage 6 - CI and device gates

- `.github/workflows/ci.yml`: `linux-arm64-qemu` runs `console_headless_jit`; `test_bti_aarch64.sh` runs a console
  JIT cart; the Pocket job runs both backends; consider making the AArch64 jobs required (they are advisory today).
- `CMakeLists.txt`: glibc shim for `ember_cli`, `ember_check`, `sema_check` in old-glibc builds.
- `tools/ans13_jit_check.sh` (copy, run `cart_cmp.sh` and the language suite on the device, print a summary; never
  deletes directories) and `tools/ans13_lang_suite.sh`.

## 9. Parity gates

1. Every console golden (`console/tests/golden.txt`) and every headless check passes with `--backend interp` and
   with `--backend jit`, on Linux x64, Linux AArch64 (QEMU in CI) and macOS ARM64.
2. `cart_cmp.sh`: for every shipped cart, per-run framebuffer hash, max and mean units, audio record count and save
   slot 0 equal between backends (1,800 ticks, the 5.1 input and `std`), host and QEMU. Add a per-tick units trace
   compare (`--units-trace`) for one long run per cart.
3. Trap parity cases t1 to t7 (and Stage 2/4 additions) give identical trap records on both backends, and the float
   cart (tf) gives identical traces on both backends and on every architecture.
4. The web goldens (node runs of `console_headless_test`, `console_abi_test.cjs`) are unchanged: the web never runs
   JIT code.
5. On the device: `tools/ans13_jit_check.sh` all MATCH, the language suite 1,718/0/0, and PERF in real play.

## 10. Risks

| Risk | Mitigation |
|---|---|
| Emitter bug = crash or memory corruption instead of a trap | Parity gates, language suite on hardware, differential fuzz, kill switch, per-cart quarantine marker (D2) |
| ARM64 stack-argument work is larger than expected (Stage 3) | Carts without wide calls JIT already; affected carts fall back (slow but correct); a cart-side workaround (pack args) exists and keeps hashes (A.3) |
| Native stack overflow in hostile carts | Stage 4 dedicated stack; static frame x depth check until then |
| Load time on the device (+0.2 to 0.6 s per cart) | Emit from the shared IR (no second lowering); later: compile in the background while the interpreter runs the first ticks (identical results allow a swap at a tick boundary) |
| Exit-order double free (debug-locs registry) | Immortal registry (Stage 1) |
| glibc `__longjmp_chk` across stacks | Checkpoint, thunk and trap stay on one stack (4.2, Stage 4) |
| Kernels or images that forbid anonymous exec mappings | `alloc_executable` failure -> fallback with reason; measured working on EmuELEC 4.7 and Debian |
| BTI/PAC enforcement on newer AArch64 kernels | existing BTI CI job extended to the console JIT path |
| Divergence between interpreter and emitters in future IR changes | both-backend ctests on every PR (gate 1) |

## 11. Decisions for the user

| # | Decision | Options | Recommendation |
|---|---|---|---|
| D1 | Market carts on the JIT | (a) all carts; (b) embedded and officially signed carts first, community carts on the interpreter until Stage 4 lands | **(a) after Stage 4**, (b) until then. Community carts are compiled from source by our frontend like every other cart; the JIT is as safe once 4.6 is done |
| D2 | Default backend natively | JIT by default with `--interp` / `EMBER_POCKET_INTERP=1`; or opt-in | **JIT by default** (the user's decision), plus a per-cart quarantine marker after a crash |
| D3 | Passes and regalloc | none; regalloc; passes + regalloc | **none in v1** (14x headroom, fewer risks, faster load) |
| D4 | Native stack | dedicated reserved script stack; static check + fallback only | **dedicated stack** (keeps depth 256 parity for every cart) |
| D5 | RC58 | make the JIT trap after the native (Stage 2); or change the spec to "next check" | **match the interpreter** (the web and the docs already say "right after the native returns") |
| D6 | K1 signature check on JIT indirect calls | add it; rely on sema | **add it** (one load + compare per indirect call) |
| D7 | Catch-up rule | keep 4/frame + 0.1 s cap and clamp the backlog; change N | **keep and clamp**, then confirm with the PERF line |
| D8 | Load time | accept +0.2 to 0.6 s on the ANS13; background compile | **accept for v1** |

## Appendix A. Prototype

### A.1 Where

- Worktree `/home/connor/ember-lang-consolejit-proto`, branch `proto/console-jit-ans13` (from `4918824`), commit
  `6237205` (local, not pushed). Not for merge. Builds: `build_host` (x64, `EMBER_BUILD_POCKET_NATIVE=ON`, headless)
  and `build_ans13` (old-glibc AArch64). The trap test carts (t1 to t7b), the ridge_run variant, the input string,
  `cmp_carts.sh` (both backends over a cart directory, optional runner prefix such as `qemu-aarch64 -cpu cortex-a35
  -L <sysroot>`) and `symbolize.py` (SIGPROF samples -> JIT functions and host symbols) are in
  `tools/console_jit_proto/` on that branch: Stage 0 starts from them.
- Changes: `console/core/console_runtime.cpp` (JIT branch in `compile_inner` and `run_slot`, env switches),
  `console/tools/console_run.cpp` + `console/tools/proto_prof.hpp` (TIMING, SIGPROF sampler), `CMakeLists.txt` (link
  `ember_ext_opt` for the pass variant; glibc shim for the CLI tools), `src/trap_locs.cpp` (immortal registry).

### A.2 Reproduce

```
EMBER_CONSOLE_JIT=1 EMBER_CONSOLE_JIT_LOCS=1 build_host/console_run console/carts/ridge_run.ember --ticks 1800 --input "$(cat input.txt)"
EMBER_CONSOLE_JIT=1 build_host/console_headless_test --repo .
```

### A.3 The ridge_run measurement variant

ARM64 cannot compile `ridge_run` as shipped (GA-PLAT-01). The variant moves `color(c)` from `h_line` / `b_line` to
their 50 call sites and passes `draw_buggy_pose`'s `show_fx` and `fspin` through two globals, so every signature fits
8 words. Its frames are identical to the shipped cart (hashes at ticks 600, 1,200 and 1,800: `b586e7fd`,
`cc65893a`, `6d465368` on both), audio and saves equal; units +175 per tick (the extra stores). Only used to time
ridge_run on the device; the shipped cart is not changed.

### A.4 Files left on the device

`/tmp/cjit/` (binaries, carts, logs; tmpfs, gone at reboot) and `/storage/roms/ports/emberpocket_test/langsuite/`
(language-suite binaries, `tests/lang`, `lang_device.log`, about 47 MB). Nothing was deleted on the device.

## Appendix B. ANS13 600-tick comparison, all carts

Device ANS13, 600 ticks of the 5.1 input, the prototype binary (`console_run2`), interpreter vs JIT with trap
locations. "jit" for a fallback row is the interpreter again (the whole cart fell back). Hash, units, audio count and
saves0 were equal for every row.

| Cart | interp ms/tick | jit ms/tick | speed-up | status | max / avg units | fnv @600 |
|---|---|---|---|---|---|---|
| blaze_maze | 10.73 | 0.88 | 12x | MATCH | 219225 / 89214 | `74e9a500` |
| cinder_run | 34.47 | 1.03 | 33x | MATCH | 129226 / 113614 | `3e7b3b18` |
| ember_pinball | 14.77 | 0.70 | 21x | MATCH | 275425 / 229310 | `597b903c` |
| ember_pong | 6.17 | 0.31 | 20x | MATCH | 56548 / 43537 | `09ee6360` |
| hello | 0.17 | 0.05 | 3x | MATCH | 1881 / 1879 | `f7a174af` |
| homefire | 6.99 | 7.04 | - | interpreter fallback (`rebuild`, GA-PLAT-01) | 56859 / 19167 | `e34a2a30` |
| iron_crater | 13.45 | 0.65 | 21x | MATCH | 235193 / 88985 | `f737c468` |
| last_ember | 3.78 | 0.22 | 17x | MATCH | 93540 / 68106 | `44249489` |
| launcher | 3.19 | 0.31 | 10x | MATCH | 14086 / 13969 | `60c6ec6c` |
| mosskeep | 45.78 | 1.65 | 28x | MATCH | 491712 / 295597 | `6b01d563` |
| ridge_run | 71.19 | 64.37 | - | interpreter fallback (`h_line`, GA-PLAT-01) | 377199 / 338943 | `b586e7fd` |
| steamworks | 33.48 | 35.98 | - | interpreter fallback (`react_water_lava`, GA-PLAT-01) | 446000 / 79741 | `c4262427` |
| sunward | 9.61 | 1.03 | 9x | MATCH | 125530 / 51326 | `342c1b65` |
| tidewatch | 16.67 | 0.73 | 23x | MATCH | 235592 / 75664 | `ed9daf2c` |
| updraft | 7.84 | 7.97 | - | interpreter fallback (`em_ledge`, GA-PLAT-01) | 122308 / 48579 | `f7d266df` |
| warmlings | 9.96 | 0.45 | 22x | MATCH | 87987 / 31672 | `28e0d523` |
