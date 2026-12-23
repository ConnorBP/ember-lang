# plan_CONSOLE_JIT: Ember Pocket carts on the native JIT

**Status:** plan, 2026-12-20, revised the same day after review round 1 (section 12). Branch `plan/console-jit`
(from `origin/master` 4df8ecc). Line references are to that commit.

**Implementation status (2026-12-21):** Stages 0 and 1 are merged (PR #70). Stage 2, the review follow-ups and Stage 5
are done on `feat/console-jit-default` (from `origin/master` f0bb387): the native frontends and `console_run` run carts on
the JIT by default; the web stays on the interpreter. Open: the ANS13 device run (p99 under 8 ms with
`EMBER_POCKET_PERF=1`), macos-arm64 CI, D1, Stage 4 and Stage 6 (TODO.md, "Console Carts on the JIT"). Deviations
from this plan, each with the reason:

1. **Section 13's flag placement.** `_catch_pad` is saved and restored by coroutines, so a pending trap would be swapped
   on a switch, and an int32 elsewhere in the prefix moves baked offsets. `pending_trap_flag` is the padding byte at
   offset 17 of `context_t` (static-asserted).
2. **No `pending_detail` reserve.** It would allocate per hook call. The shim formats into a static buffer and
   `raise_pending_trap` assigns the detail after recording reason, flag and budget.
3. **The web is rebuilt** (Stage 5 edits `CMakeLists.txt`, a stamped input), so "Stage 5 needs no web rebuild" was wrong.
4. **The community predicate** is a per-directory Market record read in `find_scripts_dir_file`, fail-closed on an
   unreadable record; embedded and direct-file carts are decided first. The prototype keyed on `market_slug`, which is
   set for every embedded cart, and needed an initialised `MarketHost`. The Market install writes a provisional
   community record, then the cart, then the real flag. Every write is a temp file, fsync, rename, directory fsync;
   a failing provisional write aborts the install before the cart is touched; the record writer escapes its strings and
   the install refuses a version outside `[0-9A-Za-z.+-]{1,16}`; a record file that does not parse is never rebuilt
   from nothing (the install is refused and the directory stays fail-closed until the user deletes the file; after deleting it, every community Market cart already installed there has no record and runs on the JIT until it is reinstalled, so reinstall or delete those carts too).
5. **Strikes (4.7 vs 13):** a stale marker always costs one interpreter load; a strike needs a crash record written by
   the handler (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT on an alternate stack); "build id" is the sha256 of the executable's bytes
   (size and mtime failed: the launcher's RAM copy per launch is a new mtime every start, which dropped the strikes). A deterministic JIT hang leaves no record, so it alternates hang, interpreter, hang (open, TODO.md).
6. **Stage 5's "p99 under 4 ms"** is stale; section 13's 8 ms (half the budget, three runs) stands.
7. **Duplicate section numbers 31/32** were in `console_headless_test.cpp`, not this plan: renumbered 47/48. Sections 49
   (native shims) and 50 (stack rule, fallback counters) are new; the duplicate section 5 is left.
8. **Backend choice per load (4.8):** `ec_set_backend` is sticky, so the choice is made in `load_cart_into_core`, the one
   choke point of every first boot, launch, menu return, bootloader reload and trap fallback.
9. **An unwritable saves dir** (or one that cannot be created) cannot hold the marker; the JIT is still used and
   `jit guard: ... crash quarantine is off` is printed once.
10. **The test-only throwing native** (`debug_throw`, switched by `debug::set_test_natives`) lives in the core, inert
    unless a test enables it, so the node runs of the web modules can use it.
11. **Backlog clamp:** `clamp_backlog(accum, tick_sec)` after each frame's tick loop drops catch-up beyond one tick,
    which also closes the audio item (5) of the ROADMAP.
12. **Coverage of the forbidden scripts:** `console/linux/test_headless.sh`, `test_live_run.sh` and `test_qemu_aarch64.sh`
    cannot run on the dev machine; `pocket_backends_e2e` covers launch, save and frame parity on both backends, the trust
    rule, the quarantine marker and PERF. All six `console/linux/test_*.sh` scripts were read: none compares stderr
    exactly or lists the saves dir, so the new `backend:` line and the marker files need no edits. `test_live_run.sh`
    has no replacement.

**User decision, verbatim:** "They NEED TO USE JIT". Console carts must run on the native JIT, not the ThinIR
interpreter (ROADMAP, "Ember Pocket on the ANS13: Carts on the JIT and Tick-Timed Audio", PR #61).

## 0. Summary

A prototype (uncommitted to this branch; see Appendix A) ran every shipped cart through the engine's existing JIT
backends on the host (x86-64 SysV) and on the Gaminja ANS13 (RK3326, Cortex-A35, AArch64), with **no optimization
passes and no register allocator**, only the emitters that already exist.

All timings are wall-clock means over 1,800 ticks of the scripted input of 5.1, on a **loaded** ANS13 (load average
2.3 to 4.8 with EmulationStation running; see 5.1). Review round 1 re-ran the JIT five times per cart and the
interpreter twice (Appendix C); ranges are min to max over those runs and the first round's single run. The
interpreter is the noisier of the two (it allocates per call; 5.4).

| Cart | ANS13 interpreter | ANS13 JIT, mean (p99) | Speed-up | Host x64 interp -> JIT (loaded host) |
|---|---|---|---|---|
| `last_ember` | 3.8 to 4.8 ms/tick | **0.20 to 0.28 ms** (p99 0.37 to 0.48) | 17x to 23x | 0.242 -> 0.0128 ms |
| `cinder_run` | 32.1 to 42.1 ms | **0.96 to 1.25 ms** (p99 1.46 to 2.33) | 33x to 38x | 2.60 -> 0.053 ms |
| `ridge_run`, as shipped | 64.3 to 86.2 ms | **falls back** until Stage 3a | - | 4.07 -> 0.061 ms |
| `ridge_run`, measurement variant (A.3) | 66.9 ms | **1.19 to 1.55 ms** (p99 1.76 to 2.28) | about 56x | - |
| `mosskeep` (slowest on the JIT) | 45.8 ms (600 ticks) | **1.73 to 2.11 ms** (p99 2.61 to 3.45; 1.65 over 600 ticks) | about 25x | 2.70 -> 0.108 ms |

Budget is 16.7 ms. The host column is this round's re-run (medians of 3, made at load 13 to 24 on 16 threads), so
its absolute values are about 1.6x to 2x a quiet host's: the orchestrator measured the interpreter at 0.15 / 1.15 /
2.14 ms (last_ember, cinder_run, ridge_run) and the review measured last_ember at 0.146 -> 0.0077 ms. Only the
ratios are used (5.2). Single maxima are **not** reproducible on the device: five identical JIT runs of
last_ember gave a worst tick between 0.44 and 6.3 ms, and mosskeep's reached 15.8 ms, from preemption by other
processes. The 99th percentile is stable; this plan uses it (and a count of ticks over 16.7 ms) for every timing
threshold. Every JIT run produced the **same framebuffer hash, units (steps),
audio record count and save slot 0** as the interpreter, on all 16 carts on the host, and on every cart the ARM64
JIT can compile under QEMU and on the device (5.2); the device hashes equal the host hashes.

What this means:

1. **The JIT alone puts every cart far under budget on the ANS13.** The slowest cart on the JIT is `mosskeep`
   (mean at most 2.11 ms, p99 at most 3.45 ms, about 13% / 21% of 16.7 ms); `ridge_run` (variant) is at most
   1.55 ms. That is about 8x headroom on the mean of the slowest cart. The cost per unit (step) varies with the mix
   of script work and native-charged drawing: 2.7 to 3.8 ns (last_ember), 3.4 to 4.4 ns (ridge_run), 5.6 to 7.2 ns
   (mosskeep) and 8.7 to 11.3 ns (cinder_run). Even a cart that used a whole 1,000,000-unit tick budget (the budget is 2,000,000 since 2026-12-22, see the ANS13 measurements in tools/perf/calibrate_units.sh and docs/ROADMAP.md) at the
   worst of these rates would take about 11 ms on average, still under 16.7 ms (its slowest ticks could pass
   16.7 ms at cinder_run's p99-to-mean ratio of 1.5 to 1.9, but such a cart is at its step limit on every backend).
   No codegen-quality work (passes, regalloc, hot natives) is needed for the goal.
2. **One real ARM64 blocker:** the ARM64 emitter cannot pass more than 8 integer argument words (AAPCS64 stack
   arguments, GA-PLAT-01, `docs/ROADMAP.md:1162`; message at `src/thin_emit_arm64.cpp:1826-1838`; refused at `1901`
   and `2190` (slice parameters and arguments), `1922` (scalar parameters) and `2207` (scalar call arguments)).
   Listing **every** refusal with the prototype (5.6) gives 25 wide callees and 14 callers in four carts: `homefire`
   (`place_item`, whose ninth word, k = 8, is `turned: bool`), `ridge_run` (`h_line`, `b_line`, and `draw_buggy_pose`,
   whose ninth and tenth words, k = 8 and 9, are `fspin: i64` and `show_fx: bool`), `updraft` (`em_ledge`) and
   `steamworks` (20 functions: seven put a whole `u8[]` slice pair on the stack, `spread_water`'s ninth word, k = 8,
   is `nv: u8`). So the words that must go on the stack are `i64`, `bool`, `u8` and whole slices; **no** shipped cart
   has a float past v7, a struct on the stack, a slice pair straddling x7, or a native over 8 words. With whole-cart
   fallback these four carts stay on the interpreter on ARM64 (ridge_run 64 to 86 ms, steamworks about 33 ms). **Stage
   3a (script-to-script calls with any argument made of 8-byte integer-class words, including narrow ints, `bool` and
   whole slice pairs) is therefore required for the ANS13 goal**, and covers all four carts. x86-64 has no such limit.
3. **One trap-parity gap:** when a drawing native exhausts the budget, the interpreter traps right after the native
   returns (`budget exceeded (work charged by native 'cls')`, `src/thin_interp.cpp:1657-1670`); the JIT traps later
   at the next budget check with a different line and message, and keeps drawing until then. The headless suite
   caught it (section 10: "trap message names native 'rect'"). Stage 2 adds a post-native check to both emitters,
   in the interpreter's order: pending trap first, then budget `<= 0`.
4. **The ARM64 JIT passes the full language suite on the real device:** 1,718 passed, 0 failed, 0 skipped in
   155 s on the ANS13 (QEMU: the same, 291 s). See section 6.
5. **Floats:** no shipped cart uses floats, so a dedicated float cart was run: 180 traced values (84 plus lerp_f64/lerp_f32) identical for the
   interpreter and the JIT on x64, QEMU AArch64 and the ANS13 (4.4).
6. **A gate proves the carts are really on the JIT.** Fallback is whole-module and quiet apart from one log line, so
   equal hashes between "backends" prove nothing when the JIT run fell back. Gate 0 (section 9) requires every
   shipped cart to report the JIT backend (`ec_stat(16) != 0`) on x64 from Stage 1 and on AArch64 (QEMU and the
   device) from Stage 3a; the comparison tools fail on any fallback that is not on an explicit allowlist, which is
   empty after Stage 3a.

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
  at entry (974-990). Defaults: 1,000,000 per tick (2,000,000 since 2026-12-22), 10,000,000 per setup call (`ember_console.hpp`).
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
  once with the reason (4.8). Mixing backends inside one call tree is not supported (fn handles index one table);
  the only per-call switch is the stack re-check of 4.6.3, at the `run_slot` boundary.
- No passes and no regalloc in v1 (Decision D3). Measured: regalloc gives **no measurable gain**. On the device,
  five runs each: ridge_run (variant) 1.17 to 1.46 ms with regalloc against 1.28 to 1.55 ms without, cinder_run
  0.89 to 1.45 against 0.99 to 1.25 ms; the run-to-run spread is larger than the difference. On x64 it slowed
  `cinder_run` in a single run (0.029 -> 0.042 ms). Passes tripled compile time for no gain. The headroom on the
  slowest cart (mosskeep) is about 8x on the mean.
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
- **Does the budget trap have to fire at exactly the same step?** Yes, and it does for script work: the trap fires at
  the same `BudgetCheck` with the same `remaining`. A budget trap is a failure state for a cart (ticks stop), but the
  trap record (line, col, message) and the framebuffer at the trap are visible and pinned by the headless suite, so
  exactness matters. The one exception is native-charged exhaustion (RC58): **Stage 2** adds, after every `CallNative`
  (both emitters, gated by a new `CodeGenCtx::native_budget_recheck`), the interpreter's two checks **in the
  interpreter's order** (`src/thin_interp.cpp:1650-1670`): first `if (pending_trap != None)` deliver the pending trap
  (reason and detail from `pending_trap` / `pending_detail`); then `if (budget_remaining <= 0)` trap `BudgetExceeded`
  with detail `budget exceeded (work charged by native 'NAME')`. The order matters because `raise_pending_trap` also
  saturates the budget to 0 (`src/context.hpp:374-379`), so both conditions hold after a native raised a pending trap,
  and the interpreter reports the pending one, at the call site. `emit_trap` bakes the detail as a raw host
  `const char*` (`src/thin_emit.cpp:396-430`), so the per-native string must live as long as the code: either append
  it to the function's rodata and address it through a `FunctionRodataBase` fixup (as `ConstStringRef` does;
  `finalize` patches it, `src/engine.cpp:170-190`), or intern it in a module-owned string table whose address is
  baked. Never a temporary. Measured gap today (t3, host and device): interpreter
  `7:9 budget exceeded (work charged by native 'cls')`, JIT `6:5 budget exceeded`.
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

Shared trust base: the same lexer, parser, sema (declared locals at most 32 KiB per function, `src/sema.cpp:117`;
the final frame is capped at 128 KiB, 4.6.3; fn handles must be initialized; no raw pointers), the same lowering and
the same guard ops. What differs, and what the plan does about it:

1. **RC58 / pending traps** - Stage 2 (4.3).
2. **Callee layout check on indirect calls (K1).** The interpreter traps `BadCallTarget` when a handle's callee has
   a different parameter word layout; the JIT checks only range + allowlist. Sema currently prevents forging
   (zero-filled handle globals and locals are rejected; tested in the prototype), so this is defence in depth.
   Stage 4: give each module a per-slot signature-id table (a hash of the callee's word layout and return shape)
   and extend `CallTargetGuard` in both emitters to compare the call site's id (one load + compare). Decision D6.
3. **Native stack.** JIT frames live on the thread stack; interpreter frames live on the heap. The bound that is
   actually enforced is `THIN_MAX_FRAME_BYTES` = 128 KiB per function (`src/thin_ir.hpp:345-353`): lowering and
   both emitters refuse a larger **final** frame (`src/thin_emit_arm64.cpp:1578-1592`, `src/thin_emit.cpp:1389`).
   Sema's 32 KiB (`src/sema.cpp:117`) bounds the declared locals only; compiler temporaries and the emitters'
   private value homes (`plan_frame`, `src/thin_emit_arm64.cpp:1526-1590`) come on top. At depth 256 the worst case
   is therefore 256 x (128 KiB + call overhead), about 33 MiB, not the whole of an 8 MiB main stack. What one call
   really holds on the native stack is the emitted frame, plus the 16-byte x29/x30 pair (ARM64) or saved rbp and
   return address (x64), plus the largest per-call outgoing area: x64 drops RSP per call for the argument stash and
   stack arguments (`sub_rsp_stash`, `src/thin_emit.cpp:1822`, used at 2199, 2315 and 2453), ARM64 for native
   struct copies (`adjust_sp_down`, `src/thin_emit_arm64.cpp:2074`) and, after Stage 3a, for script stack
   arguments. `CompiledFn` (`src/engine.hpp:43`) exposes none of this today. Measured with the prototype (5.5):
   on shipped carts the largest per-call total is 12,544 bytes on x64 and 12,160 bytes on ARM64 (`homefire`
   `load_sprites_items`; call areas at most 160 bytes), so depth 256 needs about 3.1 MiB; the t7b cart needs
   32,160 bytes per call, about 7.9 MiB at depth 256. A t7b recursion traps cleanly at depth 256 on an 8 MiB
   stack, but under `ulimit -s 1024` it is a SIGSEGV (rc 139) with the JIT and a clean trap with the interpreter
   (re-run in review round 1 on the host and on the ANS13: interpreter exit 70 with `6:12 @entry: stack overflow`,
   JIT exit 139).
   - **Stage 4:** run JIT calls on a dedicated reserved stack of `host_script_stack_bytes(256)` (about 49 MiB of
     address space, lazily committed, guard page; sized from the 128 KiB cap, `src/lifecycle.hpp:414-424`),
     switching to it for the whole of `run_slot` (checkpoint included).
   - **Until then (Stage 1, the only stack protection before Stage 4):** both emitters report
     `CompiledFn::stack_bytes` = the final frame + the saved-register/return-address bytes above it + the largest
     outgoing call area of the function (stash, stack arguments, struct copies). At load, need = depth x (the
     module's largest `stack_bytes`) + `kHostNativeReserveBytes` (256 KiB, `src/lifecycle.hpp:417`). If need is
     larger than `safety::stack_headroom_bytes()` (`src/safety.cpp:222-229`) on the loading thread, the module runs
     on the interpreter with reason `stack: need N KiB, headroom M KiB`. **Unknown headroom fails closed:** the
     function returns `SIZE_MAX` when the thread's bounds are unknown or SP is outside them (a private stack), and
     that also chooses the interpreter (reason `stack: headroom unknown`). The bounds come from
     `pthread_getattr_np` on Linux and `pthread_get_stackaddr_np` / `pthread_get_stacksize_np` on macOS
     (`src/safety.cpp:161-186`), which cover a main thread; a Stage 1 test asserts they are known for the thread
     that runs carts on Linux x64, under QEMU AArch64 and on macOS, so this cannot silently trip gate 0. The Pocket
     frontend loads and ticks from the same main loop (`console/native/pocket_sdl.cpp:837-916`; its other threads
     only do network I/O, `console/native/market_client.hpp:928-1124`). `run_slot` repeats the check (one compare
     against the precomputed need); if it fails there (a host calling from another thread or a much deeper frame),
     that one call runs on the interpreter and the event is logged once. That is safe because both backends index
     the same slots and the same globals store, and a call tree never mixes backends. With an 8 MiB main stack
     every shipped cart fits; t7b (about 8.1 MiB with the reserve) falls back, which is the safe answer.
   - Clamping the depth is not acceptable (it moves the StackOverflow trap away from the web's). Decision D4.
4. **Host exceptions.** C++ exceptions cannot unwind through JIT frames (`SAFETY_AND_SANDBOX.md:126-142`). Stage 2
   wraps every console native in a `noexcept` shim:
   - **Mechanism.** `reg` takes the native as a runtime function pointer (`R (*fn)(A...)`,
     `console/core/console_device.cpp:980-1004`), and a captureless wrapper cannot call a runtime pointer. Make the
     native a template argument: `template <auto Fn> void reg(m, name, ret, params)` with a
     `NativeShim<Fn>::call` whose signature is deduced from `decltype(Fn)` (same `R` and `A...`, so the existing
     `static_assert`s and the word-count check are unchanged) and registers `&NativeShim<Fn>::call` as `fn_ptr`.
     The 89 call sites change mechanically from `reg(m, "cls", &n_cls, V, {I})` to `reg<&n_cls>(m, "cls", V, {I})`
     (`console_device.cpp:1017-1105`).
   - **What the shim does.** `try { return Fn(a...); } catch (const std::exception& e) { ... } catch (...) { ... }`:
     on an exception it calls `raise_pending_trap(ctx, TrapReason::BudgetExceeded, "host exception: <what>")` on
     the device's active context (the pointer `ActiveCtxScope` sets, `console/core/console_internal.hpp:145-146`)
     and returns 0 (or nothing). The catch-all path uses a static string so it does not allocate. The post-native
     check then delivers the pending trap at the call site. The reason and message are the interpreter's current
     mapping (`console/core/console_runtime.cpp:552-556`): `@on_tick: budget exceeded: host exception: <what>`.
   - **`ext_math` is exempt.** `build_native_table` also registers `ext_math::register_natives`
     (`console/core/console_device.cpp:1108-1111`), which does not go through `reg`. Those natives are `extern "C"`
     wrappers of `<cmath>` functions and integer min/max/abs (`extensions/math/ext_math.cpp:15-72`): they do not
     allocate and cannot throw. A test asserts that every console-registered `fn_ptr` is a shim and that the only
     names without one are the `ext_math` names.
   - **Web change (small, intended).** The shim is shared code, so it is in the web modules too. Today a throwing
     native on the web unwinds out of the interpreter to `run_slot`'s catch, which reports `interp_last_trap_loc()`,
     a stale location. With the shim the interpreter delivers the pending trap after the native
     (`src/thin_interp.cpp:1653-1656`), so the trap record gets the call site's line and column; the message does
     not change. `thin_interp.cpp` itself is unchanged. Pin it with a headless case (a test-only throwing native,
     registered through a test hook linked only into `console_headless_test`) that gives the same trap record on
     the interpreter, on the JIT and under node.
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
  override on the next start. Unchanged with the JIT. It does not cover a JIT crash: the embedded launcher itself
  will run on the JIT, and on the handheld the only other kill switch is an environment variable, so an emitter
  crash at boot would leave the device unusable without ssh. **Stage 5 therefore adds a required per-cart JIT
  quarantine marker:**
  - **Write** `<saves_dir>/jit.booting` (content: the cart key, `sha256(source)` plus the cart id, then a second line `<pid> <start time>` of the writing process; a marker whose process is still running is another instance's, not a crash **before JIT
    emission of a cart starts**, so a crash in the emitter itself is covered as well as a crash in the first calls;
    flush it to disk.
  - **Clear** it after 300 clean ticks (5 s), on a clean switch to another cart, or on exit, where SIGTERM and SIGINT
    count as clean: the handler only sets a flag, and the main loop
    clears the marker on its way out.
  - **At start and at every load,** if `jit.booting` exists, that cart (launcher included) loads **once** with the
    interpreter and the backend line says why: `backend: interpreter (crash with the JIT last time; retrying the
    JIT next time)`. The key is recorded in `<saves_dir>/jit_quarantine.txt` with a strike count. A clean JIT
    session resets the count. **Two consecutive strikes** make the entry persistent: the cart then stays on the
    interpreter with `backend: interpreter (quarantined after 2 crashes with the JIT; remove the line from
    jit_quarantine.txt or pass --jit-retry)`. One power-off in the first five seconds therefore costs one
    interpreter session, not the JIT for good, and a deterministic crash at boot costs one crash and then at most
    one more. A changed source has a new key, so an updated cart gets the JIT again.
  - Tests (headless, Stage 5): a stale `jit.booting` for the launcher and for a normal cart puts that cart, and only
    that cart, on the interpreter for one load with the logged reason; a second strike makes it persistent; a clean
    JIT run resets the count; SIGTERM during the first 300 ticks leaves no marker; `--jit-retry` ignores the list.
- **Market trust** (`console/core/console_market.cpp:211-226`, 407-501): signatures decide what may be installed
  and what may replace the bootloader; today they do not change how code runs. At load the native host knows where
  a cart came from: `CartSource` has `from_embedded`, `is_official_market`, `from_direct_file` and
  `from_disk_override` (`console/native/pocket_host.hpp:70-83`). `is_official_market` is **not** a signature
  re-checked at load: it is the `"official": true` flag that the install step wrote to `.market_meta.json` after
  verifying the signature (`console/native/market_client.hpp:728-738`, read at `pocket_host.cpp:337`). That is
  enough to keep network-supplied community carts off the JIT (D1(b)) provided the installer is the only writer: the
  record writer escapes catalog strings, the install validates the version, and a damaged record file fails closed
  and is never rebuilt. It is not a signature check at load, so it does not resist someone who can already write
  files on the device (who can run code there anyway); re-verifying the signature over the on-disk bytes at load is
  queued (TODO.md, "Market record integrity"). Stage 5 owns the trust-based backend choice (4.8).

### 4.8 Fallback, switches, logging

- `ec_set_backend(int)` selects the backend for the **next** load: 0 **auto** = emit with the JIT and fall back to
  the interpreter for the whole module on any refusal, logged with the reason; 1 interpreter. `ec_stat(16)` = backend
  of the current module (0 interpreter, 1 JIT x64, 2 JIT ARM64); `ec_backend_reason()` returns the fallback reason
  (empty when on the JIT). ABI version stays 1. **Defaults:** the core's own default stays interpreter (1) at every
  stage; **from Stage 5 every native frontend (Pocket SDL, `console/linux/main.cpp`, `console_run`) selects auto at
  startup**, before the first load. Keeping the switch in the frontends keeps Stage 5 out of `console/core/` (no web
  rebuild). On the web the core is built without the JIT: `ec_set_backend` is a no-op and `ec_stat(16)` is always
  0.
- **Web exports.** The web export list is pinned in `CMakeLists.txt:3195` (`EC_EXPORTS`). `ec_set_backend` and
  `ec_backend_reason` are **not** added to it (the web has nothing to select); `ec_stat` is already exported, and
  `console/tests/console_abi_test.cjs` adds one check that `ec_stat(16) === 0` under node.
- **Trust-based choice (Stage 5, D1).** The native host picks the backend per load from `CartSource`, with one named
  predicate, `is_community_market_cart(src)`: true only when the Market client installed the cart, that is, a
  `.market_meta.json` record for it exists in the install dir and says `official: false`. **Only those carts get the
  interpreter** until Stage 4 has landed and the user has chosen D1(a). Every other cart gets auto:
  - embedded carts;
  - officially signed Market carts (`official: true`);
  - local files given on the command line;
  - the bootloader override;
  - **every disk cart with no Market record**, which covers the carts `tools/package_ans13.sh` copies into
    `emberpocket/scripts/` and anything the user copies there (`resolve_cart_request` tries that folder before the
    embedded copy, `console/native/pocket_host.cpp:429-432`). These are the user's own local files, trusted like a
    file on the command line.

  A cart in the JIT quarantine list (4.7) gets the interpreter. Stage 5's tests run the packaged ANS13 layout
  through `choose_backend`. `ridge_run`, `cinder_run` and `last_ember` loaded from `scripts/` must log
  `backend: jit-*`, and a cart installed with a community `.market_meta.json` must log `backend: interpreter
  (community market cart)` (review round 2, major).
- Native frontends: `--interp` and `EMBER_POCKET_INTERP=1` force the interpreter for every cart. One line per load to
  stderr when not quiet: `backend: jit-arm64` or `backend: interpreter (<reason>)`.
- `console_run --backend interp|auto|jit` and `EMBER_CONSOLE_BACKEND`: `interp` and `auto` as above; **`jit` = auto,
  then exit with status 3 and the reason if the module fell back** (the gates use it). Default `interp` until
  Stage 5, then `auto`.

### 4.9 Platforms

| Platform | Console core today | Plan |
|---|---|---|
| Linux x86-64 | native Pocket (`EMBER_BUILD_POCKET_NATIVE`) | JIT (measured) |
| Linux AArch64 (ANS13, RK3326 handhelds, QEMU CI) | native Pocket, old-glibc build | JIT; all 16 carts after Stage 3a (12 measured today) |
| macOS ARM64 | built on APPLE | JIT (same `emit_arm64`, MAP_JIT); needs Stage 3a too (3a's convention is internal, identical on Darwin); validate on a Mac |
| Windows | not built (`CMakeLists.txt:3026-3030`) | out of scope until the Pocket frontend builds there |
| Web (WASM, wasm2js) | interpreter | unchanged |

## 5. Measurements

### 5.1 Method

- Prototype worktree `/home/connor/ember-lang-consolejit-proto`, branch `proto/console-jit-ans13` (from `4918824`;
  `src/` and `console/core/` are identical to master). `EMBER_CONSOLE_JIT=1` switches `run_slot` to the JIT;
  `EMBER_CONSOLE_JIT_LOCS=1` turns on trap locations; `_RA`, `_PASSES` for the variants; `_VERBOSE=1` prints the
  module's largest lowered frame, emitted frame and per-call stack use; `_LISTALL=1` keeps emitting after a refusal
  so every refused function is listed. `console_run` prints `TIMING mean_ms max_ms` and `TIMING2 p50 p99 p99.9
  over4 over16_7` (per-tick wall time of `ec_tick`), and has an optional SIGPROF PC sampler (`EMBER_PROF=file`).
- Input: `30:64,36:0,60:64,66:0,90:16,96:0,120:64,126:0`, then `t:18,t+8:2` every 40 ticks from 150 (to 1790).
  1,800 ticks. Device: ANS13 headless over ssh, EmulationStation running (about 70% of one core), governor
  `performance`, 1.296 GHz. **The device was loaded throughout** (load average 2.3 at the start of round 1, 2.9 to
  4.8 during the runs), so every device number is a wall-clock figure on a shared machine. The first round's figures
  are single runs; round 1 of review re-ran the JIT five times and the interpreter twice for the key carts
  (Appendix C) and quotes ranges. Interpreter means moved by up to 35% between rounds (ridge_run 64.3 -> 86.2 ms),
  JIT means by up to 25%; maxima by much more (5.4).
- Device build: old-glibc toolchain (`console/linux/toolchain-aarch64-rk3326-oldglibc.cmake`, sysroot
  debian-buster-arm64), Release.

### 5.2 Parity across all carts

Host x86-64, 1,800 ticks, interpreter vs JIT with trap locations. Round 1 re-run: three runs per cart and backend,
pinned to one core, **at load average 13 to 24 on 16 threads** (other work was running), so absolute values are
about 1.6x to 2x a quiet host's (section 0). Medians, with the range of the three runs for the JIT; hash and units
were equal across all six runs of every cart.

| Cart | interp | JIT (range) | ratio | | Cart | interp | JIT (range) | ratio |
|---|---|---|---|---|---|---|---|---|
| blaze_maze | 0.867 | 0.058 (0.057-0.067) | 15x | | last_ember | 0.242 | 0.0128 (0.0126-0.0129) | 19x |
| cinder_run | 2.600 | 0.053 (0.045-0.060) | 49x | | launcher | 0.189 | 0.025 (0.025-0.036) | 8x |
| ember_pinball | 1.063 | 0.034 (0.033-0.034) | 31x | | mosskeep | 2.696 | 0.108 (0.103-0.111) | 25x |
| ember_pong | 0.355 | 0.016 (0.016-0.016) | 22x | | ridge_run | 4.074 | 0.061 (0.060-0.062) | 66x |
| hello | 0.010 | 0.004 (0.004-0.004) | 3x | | steamworks | 1.878 | 0.039 (0.039-0.040) | 49x |
| homefire | 0.405 | 0.029 (0.029-0.033) | 14x | | sunward | 0.555 | 0.066 (0.066-0.073) | 8x |
| iron_crater | 0.944 | 0.037 (0.032-0.041) | 26x | | tidewatch | 1.138 | 0.035 (0.034-0.035) | 33x |
| updraft | 0.495 | 0.080 (0.080-0.080) | 6x | | warmlings | 0.566 | 0.031 (0.031-0.032) | 18x |

The first round's host table (single runs, also on a busy host) had the same ordering with absolute values within
about 2x of these (for example homefire's JIT 0.057 against 0.029 here); the conclusions do not depend on the host
numbers.

ARM64 (QEMU cortex-a35 and the ANS13, 600 ticks): 12 carts MATCH; `homefire`, `ridge_run`, `steamworks`, `updraft`
FALLBACK (GA-PLAT-01). ANS13 600-tick means, interpreter -> JIT: blaze_maze 10.7 -> 0.88, cinder_run 34.5 -> 1.03,
ember_pinball 14.8 -> 0.70, ember_pong 6.2 -> 0.31, hello 0.17 -> 0.05, iron_crater 13.4 -> 0.65, last_ember 3.8 ->
0.22, launcher 3.2 -> 0.31, mosskeep **45.8** -> 1.65, sunward 9.6 -> 1.03, tidewatch 16.7 -> 0.73, warmlings 10.0
-> 0.45 (Appendix B, single runs). Besides the ROADMAP's two slow carts (ridge_run, 71.2 ms at 600 ticks, and
cinder_run), two more are over budget on the device today: mosskeep (45.8 ms; 1.65 to 2.11 ms on the JIT, 600 and
1,800 ticks) and
steamworks (33.5 ms; falls back until Stage 3a), with tidewatch at the edge (16.7 ms; 0.73 ms on the JIT).

The full console headless suite (`console_headless_test`, 3,361 checks: goldens for last_ember @600/1800/3600,
hello, homefire, hot swap, migration, traps, music, sizes) run with the JIT and trap locations on the host, on the
prototype commit `6237205` (with the page freeing and the registry fix; the later prototype commits add only
measuring output and were not re-run through the suite): all pass except one, "trap message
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
| t7b 32 KiB frames, recursion in `@entry` (lowered frame 32,128 bytes; 32,160 per call on x64, 32,144 on ARM64) | `6:12 @entry: stack overflow` at units 3,068,681 | same on an 8 MiB stack (host and device); **SIGSEGV (rc 139) under `ulimit -s 1024`**, where the interpreter traps |
| tf floats (4.4), 84 traced values | host x64, QEMU and ANS13 interpreter | identical on all three JITs |

### 5.4 Is the JIT alone enough on the device? Yes

- **Slowest cart on the JIT: `mosskeep`**, 1.73 to 2.11 ms mean and 2.61 to 3.45 ms p99 over five 1,800-tick runs
  (1.65 ms in the first round's 600-tick run), about 13% /
  21% of 16.7 ms. Then `ridge_run` (variant) 1.19 to 1.55 ms mean (p99 1.76 to 2.28), `cinder_run` 0.96 to 1.25 ms
  (p99 1.46 to 2.33), `last_ember` 0.20 to 0.28 ms (p99 0.37 to 0.48). All with trap locations except the first
  round's single runs.
- **Maxima are noise, the p99 is not.** In 20 JIT runs (36,000 ticks) of these four carts no tick exceeded
  16.7 ms, but the single worst tick of a run ranged from 0.44 to 15.8 ms (last_ember 0.44 to 6.3 ms on five runs
  of identical work), and the review saw 2.0 to 15.1 ms. Two of the ten regalloc runs had two ticks each over
  16.7 ms. These are preemptions by other processes on a loaded 4-core device, not cart work. Thresholds in this
  plan therefore use the p99 and a count of ticks over 16.7 ms, never the maximum (Stage 5).
- Remaining gap for ridge_run as shipped is not speed but GA-PLAT-01 (Stage 3a).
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

### 5.5 Native stack per call (emitted), for the interim stack rule

Measured with the prototype's `EMBER_CONSOLE_JIT_VERBOSE=1` (commits `cba9bc0` and `33aaa3b`): "frame" is the
lowered `frame_size`; "emitted" is the emitter's final frame (x64 `frame_size_eff()`, ARM64 `frame_total`);
"per call" adds 16 bytes (saved rbp and return address, or x29/x30) and the largest per-call area of the function
(x64 argument stash and stack arguments, at most 160 bytes in any cart; 0 on ARM64 for these carts). ARM64 figures
are from QEMU with `EMBER_CONSOLE_JIT_LISTALL=1`; for the four carts that fall back on ARM64 they exclude the
refused functions, so the table uses `ridge_run_a64` for ridge_run and the x64 column is the reference for the
others (homefire's largest function, `load_sprites_items`, is not refused and is measured on both).

| Cart (largest function) | frame | emitted x64 | per call x64 | per call ARM64 | depth 256 x per call |
|---|---|---|---|---|---|
| `homefire` (`load_sprites_items`) | 12,144 | 12,496 | 12,544 | 12,160 | 3.06 MiB |
| `ridge_run` (`update_vehicle`) | 6,896 | 6,912 | 6,976 | 6,928 (variant) | 1.70 MiB |
| `mosskeep` (`load_extra_sprites`) | 6,176 | 6,448 | 6,496 | 6,192 | 1.59 MiB |
| `warmlings` (`tip_text`) | 4,656 | 5,280 | 5,312 | 4,672 | 1.30 MiB |
| `launcher` (`draw_market_banner`) | 3,104 | 3,520 | 3,568 | 3,120 | 0.87 MiB |
| t7b (`deep`) | 32,128 | 32,128 | 32,160 | 32,144 | 7.85 MiB |
| cap: `THIN_MAX_FRAME_BYTES` + 4 KiB | 131,072 | - | 135,168 | 135,168 | 33.0 MiB |

Emitter homes add up to 13% over the lowered frame in these carts (warmlings, launcher); a function with many slice
temporaries can add more, which is why the rule must use the emitted size. Every shipped cart fits an 8 MiB main
stack with the 256 KiB native reserve; t7b does not (7.85 + 0.25 MiB against a main stack that already holds the
host's own frames) and falls back under the interim rule.

### 5.6 Every ARM64 refusal in the shipped carts

`EMBER_CONSOLE_JIT_LISTALL=1` under QEMU lists 39 refusals, all "more than 8 integer/pointer words" or "a slice/
lambda does not fit in x0-x7" (no float, struct or straddle message):

- **Wide callees (25):** `homefire` `place_item`; `ridge_run` `h_line`, `b_line`, `draw_buggy_pose`; `updraft`
  `em_ledge`; `steamworks` `react_water_lava`, `do_water_react`, `spread_water`, `step_water`, `do_lava_react`,
  `step_lava`, `step_oil`, `step_fire`, `dispatch_liq`, `dispatch_gas`, `sim_row_liq`, `sim_row_gas`,
  `run_liq_row`, `run_gas_row`, `spouts_update`, `apply_gate_cells`, `try_merge_span`, `scan_static_span`,
  `tighten_fx_row`, `draw_fluid_row`.
- **Callers refused at the call (14):** `homefire` `rebuild`; `ridge_run` `draw_driver_hat`, `draw_body_kit_back`,
  `draw_body_kit_front`, `draw_garage`, `draw_vehicle`; `steamworks` `sim_step`, `toggle_gate_group`, `lv_gate`,
  `rebuild_terrain_spans`, `render_world`; `updraft` `gen_begin`, `try_extra`, `gen_next`. (The emitter stops at a
  function's first refusal, so callers that are themselves wide callees are listed once.)
- **What lands on the stack** (from the signatures of the 25 callees): `i64` words in all four carts; `bool` in
  `homefire` `place_item` (k = 8, `turned`) and `ridge_run` `draw_buggy_pose` (k = 9, `show_fx`); `u8` in `steamworks`
  `spread_water` (k = 8, `nv`); whole `u8[]` slice pairs in seven `steamworks` functions (`run_liq_row`,
  `run_gas_row`, `spouts_update`, `apply_gate_cells`, `try_merge_span` (two), `scan_static_span` (three),
  `draw_fluid_row`), each starting at k = 8 or later, so none straddles x7 (word numbers k count from 0, as in Stage
  3a's rule). The widest call is `scan_static_span`, 20 words (12 on the stack).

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
PERF t=12 ticks=60 tick_ms=0.21/0.52 slow=0 units=68106/93540 steps_frame=1.00/2 draw_ms=0.40/0.91 present_ms=3.1/8.7 frames=60 backlog_ms=4 backend=jit-arm64
```

mean/max over the second: tick ms (`ec_tick` wall time), `slow` = ticks in that second over 16.7 ms, units
(`ec_stat(1)`, the steps), ticks per frame, draw ms (the model draw plus border update), present ms (`present_gl` /
`render_frame`, including the swap). Counters reset each second. A p99 over one second (60 ticks) would be the
maximum, so the percentiles go in a summary line, printed every 60 s and at exit, over all ticks since the last
summary:

```
PERF_SUMMARY t=60 ticks=3600 tick_ms_p50=0.20 tick_ms_p99=0.45 tick_ms_p999=1.1 tick_ms_max=6.3 slow=0 backend=jit-arm64
```

`console_run --timing` prints the same statistics for a headless run (the prototype's `TIMING` and `TIMING2`
lines). Stage 5's format test covers both lines.

## 8. Staged implementation plan (for Sonnet implementers)

Each stage is one branch from master, one PR. Rules for every stage:

- No recursive deletes. Run the console gate (`tools/check_console_web.sh`) only from a scratch copy, as the
  workflow describes; it must end rc 0 with no `::error` line.
- **Web modules:** every stage that touches `src/`, `extensions/`, `console/core/` or `CMakeLists.txt` (Stages 1 to
  4, and Stage 6's CMake change) changes the web build-input hash. Such a stage rebuilds both modules
  (`tools/build_console_web.sh` and `--fallback`), commits `web/console/ember_console.js`,
  `web/console/ember_console_js.js` and the re-stamped `console/web_module_inputs.txt`, and shows the node goldens
  unchanged. JIT-only code sits under `#if !defined(EMBER_WASM_INTERP)`; shared code (the `reg` noexcept shims, the
  new `ec_*` functions, which report "interpreter" on the web) is compiled into the modules on purpose. Stages 0 and
  5 touch only `console/tools/`, `console/native/`, `console/linux/` and `tools/` and need no rebuild.

**Dependencies and defaults.**

| Stage | Needs | Default backend after it |
|---|---|---|
| 0 measuring tools | - | interpreter |
| 1 JIT core | 0 (for `cart_cmp.sh`) | interpreter (JIT selectable) |
| 2 trap parity, noexcept natives | 1 | interpreter |
| 3a ARM64 stack arguments, script calls | nothing (start in parallel with 1) | interpreter |
| 3b rest of GA-PLAT-01 | 3a | - (no cart needs it) |
| 4 sandbox hardening | 1, 2 | - |
| 5 frontends, JIT on by default | **1, 2 and 3a** | **auto** in every native frontend (JIT with logged fallback); community Market carts stay on the interpreter until 4; the core's own default and the web stay interpreter |
| 6 CI and device gates | 1; the AArch64 parts after 3a | - |

Community Market carts on the JIT need Stage 4 and the user's D1 choice. Everything else the user asked for ("They
NEED TO USE JIT") is reached with Stages 1, 2, 3a and 5.

### Stage 0 - measuring tools (small)

- Files: `console/tools/console_run.cpp` (`--timing`: mean, p50, p99, p99.9 and max `ec_tick` ms and the counts
  over 4 ms and 16.7 ms, as the prototype's `TIMING`/`TIMING2`; `--backend` once Stage 1 lands),
  `tools/perf/cart_cmp.sh` and `tools/perf/prof_symbolize.py` with a SIGPROF sampler behind `--prof FILE` in
  `console_run`.
- `cart_cmp.sh`: both backends over every cart, compares hash/units/audio/saves0, takes a runner prefix for QEMU, and
  runs the JIT side with `--backend jit` (exit 3 on fallback, 4.8). **It exits non-zero on any DIFF and on any
  FALLBACK whose cart and architecture are not in `tools/perf/jit_fallback_allowlist.txt`.** That file starts as
  `aarch64 homefire`, `aarch64 ridge_run`, `aarch64 steamworks`, `aarch64 updraft` (the GA-PLAT-01 carts) and is
  **emptied by Stage 3a**; x86-64 has no entry at any stage.
- Tests: `console_run --timing` prints both lines (extend `console/linux/test_headless.sh`); `cart_cmp.sh` on a
  fake runner that reports a fallback exits non-zero unless the cart is allowlisted.
- Done when: the tools reproduce the 5.2 host table with `--backend` once Stage 1 lands.

### Stage 1 - console JIT core (x64 and ARM64), switchable, default off

- Files: `console/core/console_runtime.cpp` (+ `console_jit.{hpp,cpp}` if cleaner), `console/core/console_abi.cpp`
  (`ec_set_backend`, `ec_stat(16)`, `ec_backend_reason`), `console/core/ember_console.hpp`, `CMakeLists.txt`
  (`-ffp-contract=off` on `ember_console_core`; link nothing new: no `ember_ext_opt`; `EC_EXPORTS` at 3195 is **not**
  changed, 4.8), `src/engine.hpp` (`CompiledFn::stack_bytes`), `src/thin_emit.cpp` and `src/thin_emit_arm64.cpp`
  (fill it: final frame + saved bytes + largest per-call area), `src/trap_locs.cpp` (immortal registry),
  `console/tools/console_run.cpp` (`--backend interp|auto|jit`), `console/tests/console_abi_test.cjs` (node:
  `ec_stat(16) === 0`).
- Work: 4.1 and 4.2 (emit from the shared IR, verify, whole-module fallback with reason, trap stub + checkpoint +
  `debug_trap_locs`, pages owned by `Module`), the interim stack rule of 4.6.3 (depth x max `stack_bytes` + 256 KiB
  must fit `safety::stack_headroom_bytes()`, else the interpreter with reason `stack: need N KiB, headroom M KiB`),
  `console_headless_test --backend jit|interp|auto`, a second ctest `console_headless_jit`.
- Tests:
  - `console_headless` (interp) unchanged; `console_headless_jit` passes everything except the RC58 check, which is
    marked expected-fail until Stage 2.
  - **Backend assertion per case:** `console_headless_jit` checks `ec_stat(16)` after every load. Every case expects
    the JIT except an explicit list: the 1,023-struct ladder cart (`IR_MAX_STRUCT_LAYOUTS`) and the stack-rule
    cases, which must report `ec_stat(16) == 0` and their reason. On AArch64 the four GA-PLAT-01 carts are on the
    list until Stage 3a. A case that falls back without being listed fails.
  - `stack_bytes`: emitter unit tests (`tests/emit_x64_sysv_test.cpp`, `tests/emit_arm64_test.cpp`) check it equals
    the prologue's frame + 16 + the largest call area, including a function with many slice temporaries whose
    emitter homes are larger than its lowered frame, and a function with a wide call (x64 stash).
  - Hot swap with page freeing under ASan on the host.
  - The **t7b** cart (32 KiB frames, recursion in `@entry`): on an 8 MiB stack it falls back with reason `stack`
    (4.6.3, 5.5) and traps like the interpreter; under `ulimit -s 1024` likewise, never a crash.
- Done when: `cart_cmp.sh` exits 0 for all 16 carts on x64 with **every cart on the JIT** (gate 0) and for the 12
  non-GA-PLAT-01 carts under QEMU (the other four allowlisted); both ctests green on Linux x64, Linux AArch64 QEMU
  and macOS.

### Stage 2 - trap parity and native safety

- Files: `src/codegen.hpp` (`native_budget_recheck`), `src/thin_emit.cpp`, `src/thin_emit_arm64.cpp` (after every
  `CallNative`, in this order: pending trap -> deliver it; then budget `<= 0` -> trap with the native-named detail;
  4.3), `src/thin_interp.cpp` unchanged, `console/core/console_device.cpp` (`template <auto Fn> reg` and
  `NativeShim<Fn>`, the 89 call sites, a test-only registration hook; 4.6.4). The detail string is owned by the
  emitted function (rodata + `FunctionRodataBase` fixup) or by the module (4.3), never a pointer into a temporary.
- Tests: emitter unit tests in `tests/emit_x64_sysv_test.cpp` and `tests/emit_arm64_test.cpp` (both checks emitted,
  pending checked first); headless cases: t3 (loop of `cls`), a `rect` budget case, a native that raises a pending
  trap and also exhausts the budget (the pending trap is reported), a native that throws (test-only native) -> the
  same trap record (reason, message, **call-site line and column**) on the interpreter, the JIT and node; a test
  that every console native is registered through a shim and only `ext_math` names are not.
- Web: the shim changes one web behaviour on purpose (4.6.4): a host exception now traps at the call site instead of
  a stale location. Rebuild the modules; the node goldens are otherwise unchanged.
- Done when: `console_headless_jit` is fully green (no expected-fail) on x64, QEMU and macOS; the framebuffer at an
  RC58 trap is equal between backends.

### Stage 3 - AAPCS64 stack arguments (GA-PLAT-01), the critical path

Independent of Stages 0 to 2: **start it in parallel with Stage 1.** It is the only thing between the four affected
carts and the JIT on the ANS13. Split in two:

**3a - script-to-script calls whose arguments are all 8-byte integer-class words** (unblocks `homefire`,
`ridge_run`, `steamworks` and `updraft`: 5.6 lists what they put on the stack, `i64`, `bool`, `u8` and whole `u8[]`
slices).

- **Scope.** `CallScript` and `CallIndirect` (and `CallCrossModule`, whose callee is also `emit_arm64` code) where
  every argument is an integer-class word: `i64`/`u64`; narrow ints (`i8` to `u32`) and `bool`, each in a full
  8-byte slot holding the same normalised 64-bit value the emitter would put in a register; a slice `{ptr, len}` or
  lambda `{fn, env}` pair. Float arguments keep their own v0-v7 stream as today.
- **The rule (exact).** Number the GP words of the call k = 0, 1, 2, ... in declaration order (a pair takes two
  consecutive numbers). Word k < 8 goes in x_k; word k >= 8 goes in stack slot k - 8, at `[caller SP + 8 * (k - 8)]`
  at the `blr`. A pair on words 7 and 8 (straddling x7) is **refused** in 3a. This is the emitter's **own internal
  convention** for calls from JIT code to JIT code, identical on Linux and Darwin (both sides are emitted by
  `emit_arm64`); it matches AAPCS64 for every call it accepts. The Darwin difference (Apple packs narrow stack
  arguments at their natural size) only matters for calls across the C ABI, which stay in 3b: natives, and
  host -> script entries (console lifecycle hooks take no arguments, `host_signature_ok(..., HostThunk::Void)`).
- **Callee.** The prologue is `stp x29, x30, [sp, #-16]!; mov x29, sp` (`src/thin_emit_arm64.cpp:1279-1294`), so
  the caller's SP at entry is `x29 + 16` and incoming stack slot j is at `[x29 + 16 + 8j]`. In
  `emit_param_spills` (`src/thin_emit_arm64.cpp:1874-1939`), a word past x7 is loaded into x9 and spilled to its
  home exactly as a register parameter is (`spill_gp_reg`), so narrow values are treated the same in both places;
  a pair past x7 is two such words to `p.off` and `p.off + 8`. Re-check the offset if anything that moves SP is ever
  emitted before the `stp` (a BTI landing pad does not).
- **Caller.** In `marshal_call_args` (`src/thin_emit_arm64.cpp:2098-2213`), store words 8.. at `[sp + 8j]`
  before loading x0-x7. Where the area lives (Decision D9): **(a, recommended)** reserve one 16-byte-aligned
  outgoing area at the bottom of the frame in `plan_frame`, sized by the function's widest call; it is then part
  of `frame_total`, so `THIN_MAX_FRAME_BYTES` and `CompiledFn::stack_bytes` cover it with no extra code; or (b) drop
  SP around each wide call with `adjust_sp_down` / `adjust_sp_up` (`src/thin_emit_arm64.cpp:2074-2093`), as native
  struct copies already do, and add the largest such area to `stack_bytes`. The callee never pops the area.
- **Still refused in 3a, each with an emitter unit test** (`tests/emit_arm64_test.cpp`) that checks the error
  names the function and the limit: a slice or lambda pair on k = 7 and 8 (straddling x7); a float argument past
  v7; a struct passed by value that would go on the stack (including a >16-byte struct's pointer past x7,
  `src/thin_emit_arm64.cpp:1957`, `2231`); **a call with stack words that also passes a struct by value needing a
  caller-owned copy** (`marshal_call_args` already drops SP for those copies, `adjust_sp_down(out_sp_bytes)` at
  `src/thin_emit_arm64.cpp:2165`, which would move `[sp + 8j]` off the reserved area of option (a)); a native call
  with more than 8 GP words. Remove the matching `fail_stack_args` sites for what 3a accepts (`1901`, `1922`,
  `2190`, `2207`) and update the classifier (`src/aapcs64_classify.cpp`) only if it is reached for those words.
- Files: `src/thin_emit_arm64.cpp`, `src/aapcs64_classify.cpp` (if needed), `docs/spec/CODEGEN_SPEC_ARM64.md` (the
  rule above), `tools/perf/jit_fallback_allowlist.txt` (emptied).
- Tests: `tests/emit_arm64_test.cpp` (the refusals above, the callee offset, the area size), new
  `tests/lang/runtime_many_params_*.ember`, run on every backend by the language suite (word numbers k as in the
  rule, so k = 8 is the first stack slot): 9 to 20 `i64` words; a `bool` at k = 8 and at k = 9 (true and false); a
  `u8` at k = 8 with 0, 1, 127, 128 and 255; negative `i8` and `i32` at k = 8 and k = 10 (sign extension); a whole
  `u8[]` slice at k = 8-9 and two slices at k = 8-11, with `len` and an out-of-range index that must trap
  `BoundsCheck` inside the callee; recursion through a wide function (the area is reused per frame); a fn handle
  and a lambda with a wide signature (`CallIndirect`); a wide call inside a loop with budget checks (units equal
  across backends). All of it under QEMU and on the device.
- Done when: the four carts JIT on ARM64 (`ec_stat(16) == 2`) and MATCH the interpreter under QEMU and on the
  ANS13; `jit_fallback_allowlist.txt` is empty and `cart_cmp.sh` exits 0 on AArch64; the language suite is still
  1,718/0/0 (plus the new tests) on the device.

**3b - the rest of GA-PLAT-01** (no shipped cart needs it): a pair straddling x7 (AAPCS64 C.13: the whole pair on
the stack, x7 unused, NGRN = 8), small structs on the stack, float arguments past v7, natives with more than 8 words
(no console native needs it: the widest take 4 `int64_t`, `console/core/console_device.cpp:1017-1105`; `ext_math`
takes 1 to 3), and host -> script entries with stack arguments. Before 3b, verify how Apple's arm64 ABI lays out
narrow stack arguments (Darwin packs them at natural size, AAPCS64 uses 8-byte slots): `src/dispatch_abi.hpp:227-236`
treats Linux and Darwin AArch64 as one convention, which holds for C-ABI calls only while every argument is in a
register. Done when ROADMAP GA-PLAT-01 is ticked.

### Stage 4 - sandbox hardening

- Files: a stack-switch helper (`console/core/console_jit_stack.cpp`, using `ucontext` on Linux/macOS or a 20-line
  `.S` per arch modelled on `src/linux_x64_ctx_switch.S` / `src/darwin_arm64_ctx_switch.S`), the per-slot signature
  table in `src/thin_emit.cpp`, `src/thin_emit_arm64.cpp` and the console module, a differential fuzz driver
  (`console/tests/jit_diff_fuzz.cpp`) over `tests/fuzz` and the docs-insert corpus.
- Tests: the t7b cart (32 KiB-frame recursion) **runs on the JIT** (no `stack` fallback any more) and traps
  identically to the interpreter on the default stack and under `ulimit -s 1024`; a cart whose functions sit near
  the 128 KiB cap recurses to depth 256 on the reserved stack; a forged-handle test through a test-only lowering
  hook traps `BadCallTarget` in both backends; fuzz: N thousand programs, equal trap records, units and hashes.
  The interim stack rule of Stage 1 is removed (the reserved stack is sized from `THIN_MAX_FRAME_BYTES`, so every
  module fits).
- Done when: all of 4.6 is either implemented or explicitly waived by the user (D4, D6).

### Stage 5 - frontends

- Needs Stages 1, 2 and 3a (section 8 table).
- Files: `console/native/pocket_sdl.cpp`, `console/native/pocket_host.cpp`, `console/native/pocket_host.hpp`,
  `console/linux/main.cpp` (each selects auto at startup, 4.8), `console/tools/console_run.cpp` (default
  `--backend auto`). Nothing in `console/core/`, so no web rebuild (see deviations 3 and 4).
- Work:
  - Select auto in every native frontend (4.8); `--interp` / `EMBER_POCKET_INTERP=1`; the backend line per load.
  - **Trust-based backend choice (D1):** a function `choose_backend(const CartSource&)` in `pocket_host.cpp` (see deviations 3 and 4):
    embedded, officially signed Market (`is_official_market`), direct-file and bootloader-override carts get auto;
    community Market carts get the interpreter (until Stage 4 and D1(a)); quarantined carts get the interpreter.
  - **The JIT quarantine marker is required** (4.7): `jit.booting` written before JIT emission, cleared after 300
    clean ticks, a clean switch or exit (SIGTERM/SIGINT included); a found marker gives one interpreter load, and a strike
    in `jit_quarantine.txt` only when a crash record names the same key (deviation 5); two consecutive strikes make it persistent; `--jit-retry`.
  - The PERF and PERF_SUMMARY lines (section 7), the backlog clamp (D7).
- Tests: `console/linux/test_headless.sh` on both backends; `test_live_run.sh`; PERF and PERF_SUMMARY format test;
  `choose_backend` for each `CartSource` kind (a community cart gets the interpreter, an official one the JIT); the
  quarantine cases of 4.7 (launcher and a normal cart; only the crashed cart is affected; one strike is one
  interpreter load, two are persistent; a clean run resets; SIGTERM leaves no marker; `--jit-retry`).
- Done when:
  - **Headless on the ANS13** (`console_run --backend jit --timing`, 1,800 ticks of the 5.1 input, three runs per
    cart): for last_ember, cinder_run, ridge_run and mosskeep the median of the three p99 values is under 8 ms
    (deviation 6; the plan first said 4 ms; measured today: 0.37 to 3.45 ms), and no run has more than 2 ticks over 16.7 ms (measured: 0 in 20 runs).
  - **In play**, the user plays Last Ember, Ridge Run and Cinder Run on the ANS13 for a few minutes each with
    `EMBER_POCKET_PERF=1`: `backend=jit-arm64` on every line, every PERF_SUMMARY has `tick_ms_p99` under 8 ms and
    `slow` at most 0.1% of its ticks, and the user confirms full speed. The maximum is reported, not judged.

### Stage 6 - CI and device gates

- `.github/workflows/ci.yml`: `linux-arm64-qemu` runs `console_headless_jit`; `test_bti_aarch64.sh` runs a console
  JIT cart; the Pocket job runs both backends; consider making the AArch64 jobs required (they are advisory today).
- `CMakeLists.txt`: glibc shim for `ember_cli`, `ember_check`, `sema_check` in old-glibc builds.
- `tools/ans13_jit_check.sh` (copy, run `cart_cmp.sh` and the language suite on the device, print a summary; never
  deletes directories) and `tools/ans13_lang_suite.sh`. **`ans13_jit_check.sh` fails on any fallback** (it ignores
  the allowlist: after Stage 3a there is no allowed fallback on the device) and on any DIFF.
- CI: `cart_cmp.sh` runs on `linux-x64` (every cart on the JIT, gate 0) and on `linux-arm64-qemu` (allowlist in force
  until 3a, empty after).

## 9. Parity gates

0. **Carts are on the JIT.** Every shipped cart reports `ec_stat(16) != 0` (1 on x86-64, 2 on AArch64) when loaded
   with auto: on Linux x64 from Stage 1; on AArch64 under QEMU and on the ANS13 from Stage 3a. Enforced three ways:
   `console_headless_jit` asserts the backend after every load (only listed cases may fall back, Stage 1);
   `cart_cmp.sh` runs the JIT side with `--backend jit` and exits non-zero on any fallback not in
   `tools/perf/jit_fallback_allowlist.txt` (empty after Stage 3a; never an x86-64 entry); `ans13_jit_check.sh`
   fails on any fallback. Gates 1 and 2 are meaningless without this one: a fallen-back "JIT" run matches the
   interpreter trivially.
1. Every console golden (`console/tests/golden.txt`) and every headless check passes with `--backend interp` and
   with `--backend jit`, on Linux x64, Linux AArch64 (QEMU in CI) and macOS ARM64.
2. `cart_cmp.sh`: for every shipped cart, per-run framebuffer hash, max and mean units, audio record count and save
   slot 0 equal between backends (1,800 ticks, the 5.1 input and `std`), host and QEMU, **with the JIT side
   confirmed on the JIT (gate 0)**. Add a per-tick units trace compare (`--units-trace`) for one long run per cart.
3. Trap parity cases t1 to t7b (and Stage 2/4 additions) give identical trap records on both backends, and the float
   cart (tf) gives identical traces on both backends and on every architecture.
4. The web goldens (node runs of `console_headless_test`, `console_abi_test.cjs`) are unchanged: the web never runs
   JIT code. The one intended web change is Stage 2's host-exception trap location (4.6.4), pinned by its own test.
5. On the device: `tools/ans13_jit_check.sh` all MATCH with no fallback, the language suite 1,718/0/0, and PERF in
   real play (Stage 5's thresholds: p99, never the maximum).

## 10. Risks

| Risk | Mitigation |
|---|---|
| Emitter bug = crash or memory corruption instead of a trap | Parity gates, language suite on hardware, differential fuzz, kill switch, per-cart quarantine marker (D2) |
| ARM64 stack-argument work is larger than expected (Stage 3a) | Carts without wide calls JIT already; affected carts fall back (slow but correct); a cart-side workaround (pack args) exists and keeps hashes (A.3) |
| Native stack overflow in hostile carts | Stage 4 dedicated stack; until then the emitted `stack_bytes` x depth rule (4.6.3), proven on t7b |
| Load time on the device (+0.2 to 0.6 s per cart) | Emit from the shared IR (no second lowering); later: compile in the background while the interpreter runs the first ticks (identical results allow a swap at a tick boundary) |
| Exit-order double free (debug-locs registry) | Immortal registry (Stage 1) |
| glibc `__longjmp_chk` across stacks | Checkpoint, thunk and trap stay on one stack (4.2, Stage 4) |
| Kernels or images that forbid anonymous exec mappings | `alloc_executable` failure -> fallback with reason; measured working on EmuELEC 4.7 and Debian |
| BTI/PAC enforcement on newer AArch64 kernels | existing BTI CI job extended to the console JIT path |
| Divergence between interpreter and emitters in future IR changes | both-backend ctests on every PR (gate 1) |
| **Silent fallback** puts a cart back on the interpreter (30 to 86 ms on the device) with CI green: a new wide signature before 3b, more than 256 struct layouts, the stack rule, an emitter refusal | gate 0 in three places (headless suite, `cart_cmp.sh`, device check); the backend on every PERF line; the fallback reason in the backend line and `ec_backend_reason()` |
| Timing thresholds flaky on a shared device | p99 and over-budget counts, three runs, never a single maximum (5.4, Stage 5) |
| JIT crash at boot leaves the handheld unusable | required per-cart quarantine marker covering the launcher and the emitter itself (4.7, Stage 5) |

## 11. Decisions for the user

| # | Decision | Options | Recommendation |
|---|---|---|---|
| D1 | Market carts on the JIT | (a) all carts; (b) embedded and officially signed carts first, community carts on the interpreter until Stage 4 lands | **(a) after Stage 4**, (b) until then (Stage 5 implements (b) from `CartSource`; "official" is the install-time flag in `.market_meta.json`, 4.7). Community carts are compiled from source by our frontend like every other cart; the JIT is as safe once 4.6 is done |
| D2 | Default backend natively | JIT by default with `--interp` / `EMBER_POCKET_INTERP=1`; or opt-in | **JIT by default** (the user's decision), with the **required** per-cart quarantine marker (4.7: one interpreter load after a crash, persistent after two in a row) |
| D3 | Passes and regalloc | none; regalloc; passes + regalloc | **none in v1** (about 8x headroom on the slowest cart's mean; regalloc showed no measurable gain; fewer risks, faster load) |
| D4 | Native stack | dedicated reserved script stack; static check + fallback only | **dedicated stack** (keeps depth 256 parity for every cart) |
| D5 | RC58 | make the JIT trap after the native (Stage 2); or change the spec to "next check" | **match the interpreter** (the web and the docs already say "right after the native returns") |
| D6 | K1 signature check on JIT indirect calls | add it; rely on sema | **add it** (one load + compare per indirect call) |
| D7 | Catch-up rule | keep 4/frame + 0.1 s cap and clamp the backlog; change N | **keep and clamp**, then confirm with the PERF line |
| D8 | Load time | accept +0.2 to 0.6 s on the ANS13; background compile | **accept for v1** |
| D9 | Where 3a's outgoing stack-argument area lives | (a) one area reserved in `plan_frame`; (b) SP dropped per wide call | **(a)**: covered by the frame cap and `stack_bytes` with no extra code. An implementer's choice, listed so the reviewer checks `stack_bytes` if (b) is taken |

## 12. Review round 1

The review approved with changes (three major findings, four minor, one nit). Each finding and what changed:

| # | Finding | Resolution |
|---|---|---|
| M1 | Stage 3a's scope rested on a false claim: `steamworks` passes `u8[]` slices and a `u8` past x7, `homefire` and `ridge_run` a `bool`; 3a as scoped could not move all four carts | **Confirmed and fixed.** Re-derived from the emitter, not from source text: the prototype's new `EMBER_CONSOLE_JIT_LISTALL=1` lists all 39 ARM64 refusals (25 wide callees, 14 callers; 5.6). On the stack: `i64`, `bool` (`place_item`, `draw_buggy_pose`), `u8` (`spread_water`) and whole `u8[]` pairs (seven `steamworks` functions, none straddling x7); no float, struct or straddle refusal. 3a is redefined as script-to-script calls with 8-byte integer-class words (narrow ints and `bool` normalised as in registers, pairs wholly in registers or wholly on the stack), with the exact rule (word k < 8 in x_k, k >= 8 in slot k - 8, a 7/8 pair refused), stated as the emitter's internal convention identical on Linux and Darwin; the Darwin packing question stays in 3b (natives and host entries only). Refusals kept with a unit test each, plus one found while revising: a wide call that also passes a struct by value needing a caller-owned copy (that path already moves SP). New language tests put `bool`, `u8`, negative narrow ints and whole slices at k = 8 and later. Sections 0, 4.9 and 8 corrected |
| M2 | The interim stack rule undercounts (emitter homes, saved pair, outgoing area) and cites 32 KiB / 8.2 MiB instead of the enforced 128 KiB cap | **Fixed.** 4.6.3 now cites `THIN_MAX_FRAME_BYTES` (128 KiB, about 33 MiB at depth 256) and defines `CompiledFn::stack_bytes` = final frame + saved bytes + largest per-call area, filled by both emitters in Stage 1. The x64 emitter already drops RSP per call for its argument stash (`sub_rsp_stash`), so this matters on x64 from Stage 1, not only after 3a. Measured with the prototype (5.5): shipped carts at most 12,544 bytes per call (x64) / 12,160 (ARM64), 3.1 MiB at depth 256; t7b 32,160 bytes, so t7b falls back under the rule on an 8 MiB stack. Unknown headroom (`SIZE_MAX`) fails closed, `run_slot` re-checks per call, and the Pocket frontend's single loading/ticking thread is cited. Stage 1 adds unit tests for `stack_bytes`, including a function whose emitter homes dominate |
| M3 | No gate asserts that carts really run on the JIT; a silent fallback passes the parity gates | **Fixed.** Gate 0 (section 9): `ec_stat(16) != 0` for every shipped cart, x64 from Stage 1, AArch64 (QEMU and device) from 3a; `console_headless_jit` asserts the backend per case with an explicit list of expected fallbacks; `cart_cmp.sh` runs `--backend jit` (exit 3 on fallback) and fails on any fallback outside `tools/perf/jit_fallback_allowlist.txt` (four AArch64 entries until 3a, then empty, never x64); `ans13_jit_check.sh` fails on any fallback; CI runs it on linux-x64 and linux-arm64-qemu. Risk row added |
| m1 | The per-cart JIT quarantine marker was optional; an emitter crash at boot would brick the handheld without ssh | **Fixed.** Required in Stage 5 and specified in 4.7: written before JIT emission (covers the emitter itself), cleared after 300 clean ticks, a clean switch or exit (SIGTERM/SIGINT count as clean); a found marker puts that cart, launcher included, on the interpreter for one load and records a strike; two consecutive strikes make it persistent (so one power-off does not disable the JIT for good), keyed by source hash; `--jit-retry`; headless tests |
| m2 | Stage 2 underspecified: check order, shim mechanism, `ext_math`, web behaviour change | **Fixed.** Order is pending trap, then budget `<= 0`, as `src/thin_interp.cpp:1650-1670` (it matters because `raise_pending_trap` saturates the budget to 0). Shim: `template <auto Fn> reg` with `NativeShim<Fn>` (89 mechanical call-site changes). `ext_math` exempt (C-linkage `<cmath>` wrappers that cannot throw or allocate), checked by a test. The web change (call-site location instead of a stale one for host exceptions) is stated and pinned on the interpreter, the JIT and node |
| m3 | Timing caveats: device maxima not reproducible, host table measured under load, "regalloc gained 8%" inside the noise, Stage 5's "max < 4 ms" flaky | **Re-measured and fixed.** Device: five JIT runs and two interpreter runs per key cart with p50/p99/p99.9 and over-budget counts (Appendix C). Maxima ranged 0.44 to 15.8 ms for identical work; p99 is stable. Host: three runs per cart (at load 13 to 24, stated; ratios only). Section 0 and 5 give ranges; regalloc reworded to "no measurable gain" with the data; the PERF line gets `slow` and a `PERF_SUMMARY` with percentiles; Stage 5's done-when uses the median p99 (< 4 ms) and a count of ticks over 16.7 ms, and reports the maximum without judging it. Two figures in the review were corrected on the way: the slowest JIT cart is `mosskeep` (mean up to 2.11 ms), not `ridge_run`, so the headroom is about 8x, not 14x; and the cost per unit ranges from 2.7 to 11.3 ns (cinder_run highest), so a full 1,000,000-unit tick would take up to about 11 ms on average, not 3.5 to 6 ms (still under budget on the mean) |
| m4 | Stage dependencies and defaults implicit; nobody owns D1(b); "auto" undefined; web exports | **Fixed.** Dependency table in section 8 (5 needs 1, 2, 3a; community carts on the JIT need 4). "auto" = JIT with logged whole-module fallback; the core's own default stays interpreter at every stage, and Stage 5 makes every native frontend select auto at startup (so Stage 5 stays out of `console/core/` and needs no web rebuild). Stage 5 owns `choose_backend(CartSource)` with tests; 4.7 notes that "official" is the install-time flag in `.market_meta.json`, not a signature re-checked at load. `EC_EXPORTS` (`CMakeLists.txt:3195`) is not changed; `console_abi_test.cjs` checks `ec_stat(16) === 0` under node (Stage 1 files) |
| n1 | Small inaccuracies: tf commit, t7 vs t7b, refusal sites, per-call SP alternative, TODO/ROADMAP | **Fixed.** A.1 names all four prototype commits; Stage 1 and 4 tests name t7b; the refusal sites are cited (`src/thin_emit_arm64.cpp:1901`, `1922`, `2190`, `2207`, struct pointers `1957`, `2231`); the per-call `adjust_sp_down` alternative is Decision D9; `TODO.md` has the work item with one sub-item per stage. The ROADMAP section belongs to PR #61 (`docs/ans13-audio-perf`) and is left to that branch |

Run in this round: the host timing table (3 runs per cart and backend), the device JIT (5 runs) and interpreter
(2 runs) for the key carts with per-tick percentiles, the emitted frame and per-call stack report on x64 and under
QEMU, the full ARM64 refusal listing under QEMU, and t7b under a 1 MiB stack on the host and the ANS13. Not re-run:
the QEMU parity runs, the language suite on the device, the headless suite, hot swap and load times. The web gate
was not run: this branch changes documentation and `TODO.md` only.

## 13. Review round 2

Fable, round 2: approve with changes, with one major and seven minor findings.

- **Major, the trust rule.** It did not cover the shipped carts as the ANS13 loads them, from `scripts/`. Resolved in
  4.8: a named `is_community_market_cart` predicate decides, disk carts without a Market record default to the JIT,
  and Stage 5 tests the packaged layout.
- **Post-native check, Stage 2.** Emitted code cannot read `pending_trap` or `pending_detail`, which sit after a
  `std::string` outside the POD prefix of `src/context.hpp`.
  - Stage 2 adds a POD `int32_t pending_trap_flag` inside the prefix. The emitters test it after every `CallNative`,
    together with `budget <= 0`; the detail text stays host-side.
  - `raise_pending_trap` records the units spent before it zeroes the budget, so a host-exception trap reports the
    same units on both backends and on the web.
- **`NativeShim` and `bad_alloc`.** The catch path must not allocate. The context reserves `pending_detail`'s
  capacity once, at creation, and the shim copies at most that many bytes of a static message. A `bad_alloc` inside
  the handler can then no longer reach `std::terminate`.
- **Stage ordering.**
  - Stage 0 and Stage 1 are one branch and one PR, because Stage 0's done-when uses Stage 1's `--backend`.
  - Stage 3a landed as PR #63 (`feat/arm64-stack-args`). It covers script, indirect, cross-module and native calls,
    including slices and floats past `v7`, so 3b shrinks to the follow-ups in TODO.md (the GA-PLAT-01 follow-ups
    item).
  - **Web modules:** after every merge that touches a stamped input, the orchestrator rebuilds the modules and
    re-stamps them on master or on the next branch. Implementers rebuild only on their own branch.
- **Stage 5 PERF threshold.** "p99 under 4 ms" sits on top of device noise. It becomes: the p99 tick time of each
  goal cart is under 8 ms (half the 16.7 ms budget) with EmulationStation running, over three runs.
- **Watchdog and JIT quarantine.**
  - Order: on a crash while an override launcher boots, the JIT marker is handled first. The cart is retried on the
    interpreter before `resolve_bootloader_cart` may rename a good override to `.bad`.
  - What counts as a strike: only a fault the crash handler records (SIGSEGV, SIGBUS, SIGILL, SIGFPE, written with
    async-signal-safe `open`/`write`). A SIGKILL or a power cut is not a strike.
  - Expiry: the quarantine list is cleared when the binary's build id changes, so an update retries every cart on
    the JIT.
- **Float parity with the web.** The reviewer ran `tf.ember` (84 values) under node on both shipped modules, and it
  equals the host interpreter and JIT. Stage 1 pins it: `tf.ember` becomes a console test with its outputs in the
  goldens, run on both backends and in `console_abi_test.cjs`.
- **Nit.** The ARM64 emitter has no separate straddle message: one message covers both a slice pair at k = 7/8 and
  one at k >= 8. With PR #63 merged, neither is refused any more.

**Decisions taken (2026-12-21).**
- D2: the user's decision ("They NEED TO USE JIT").
- D3 to D9: the technical recommendations in section 11 are adopted for v1; the user can still override them.
- **D1 stays with the user.** Until they answer, Stage 5 implements D1(b): community Market carts stay on the
  interpreter until Stage 4.

## Appendix A. Prototype

### A.1 Where

- Worktree `/home/connor/ember-lang-consolejit-proto`, branch `proto/console-jit-ans13` (from `4918824`; local, not
  pushed; not for merge). Commits: `6237205` (JIT branch, timing, SIGPROF sampler, comparison tools, trap carts),
  `8d401e9` (the float parity cart `tf.ember`), `cba9bc0` (review round 1: the "max emitted frame" line and the
  `TIMING2` line with p50/p99/p99.9 and the counts over 4 ms and 16.7 ms), `33aaa3b` (review round 1: the "max stack
  per call" line, frame + 16 + largest call area, and `EMBER_CONSOLE_JIT_LISTALL=1`, which lists every emitter
  refusal instead of stopping at the first). Builds: `build_host` (x64, `EMBER_BUILD_POCKET_NATIVE=ON`, headless)
  and `build_ans13` (old-glibc AArch64). The trap test carts (t1 to t7b), the ridge_run variant, the input string,
  `cmp_carts.sh` (both backends over a cart directory, optional runner prefix such as `qemu-aarch64 -cpu cortex-a35
  -L <sysroot>`) and `symbolize.py` (SIGPROF samples -> JIT functions and host symbols) are in
  `tools/console_jit_proto/` on that branch: Stage 0 starts from them.
- Changes: `console/core/console_runtime.cpp` (JIT branch in `compile_inner` and `run_slot`, env switches, the
  frame and refusal reports), `console/tools/console_run.cpp` + `console/tools/proto_prof.hpp` (TIMING, TIMING2,
  SIGPROF sampler), `CMakeLists.txt` (link `ember_ext_opt` for the pass variant; glibc shim for the CLI tools),
  `src/trap_locs.cpp` (immortal registry), `src/thin_emit.cpp` and `src/thin_emit_arm64.cpp` (two thread-local
  counters for the frame and call-area report; measuring only).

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

`/tmp/cjit/` (binaries, carts, logs; tmpfs, gone at reboot), `/storage/roms/ports/emberpocket_test/langsuite/`
(language-suite binaries, `tests/lang`, `lang_device.log`, about 47 MB) and, from review round 1,
`/storage/roms/ports/emberpocket_test/cjit_r1/` (`console_run3` built from `cba9bc0`, `ridge_run_a64.ember`,
`dev_runs.sh`, `dev_runs.log`; about 7 MB). Nothing was deleted on the device.

## Appendix B. ANS13 600-tick comparison, all carts

Device ANS13, 600 ticks of the 5.1 input, the prototype binary (`console_run2`), interpreter vs JIT with trap
locations. Single runs on the loaded device (5.1); Appendix C has repeated runs of the key carts. "jit" for a fallback
row is the interpreter again (the whole cart fell back). Hash, units, audio count and saves0 were equal for every row.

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

## Appendix C. ANS13 repeated runs (review round 1)

`/storage/roms/ports/emberpocket_test/cjit_r1/dev_runs.sh`, binary from prototype commit `cba9bc0`, 1,800 ticks of
the 5.1 input, JIT with trap locations. Runs interleaved (five rounds of the JIT and JIT + regalloc runs, then two
rounds of the interpreter). "load" is the 1-minute load average just before the run (EmulationStation running).
Hash, units, audio count and saves0 were equal for every run of a cart, and equal to the host's (the ridge_run
variant has 175 more units per tick than the shipped cart, A.3, and the same hash).

| Backend | Cart | run | load | mean ms | p99 ms | max ms | ticks > 16.7 ms | avg units | fnv @1800 |
|---|---|---|---|---|---|---|---|---|---|
| JIT | last_ember | 1 | 3.56 | 0.24 | 0.48 | 6.28 | 0 | 72852 | `1e7641c9` |
| JIT | cinder_run | 1 | 3.56 | 1.11 | 1.69 | 9.94 | 0 | 110667 | `ea4b64c4` |
| JIT | ridge_run_a64 | 1 | 3.52 | 1.37 | 1.86 | 2.15 | 0 | 349324 | `6d465368` |
| JIT | mosskeep | 1 | 3.40 | 1.85 | 2.77 | 5.36 | 0 | 295023 | `7e417042` |
| JIT + regalloc | ridge_run_a64 | 1 | 3.53 | 1.46 | 2.89 | 21.94 | 2 | 349324 | `6d465368` |
| JIT + regalloc | cinder_run | 1 | 3.72 | 1.45 | 9.25 | 27.51 | 2 | 110667 | `ea4b64c4` |
| JIT | last_ember | 2 | 3.75 | 0.21 | 0.37 | 0.51 | 0 | 72852 | `1e7641c9` |
| JIT | cinder_run | 2 | 3.75 | 0.99 | 1.55 | 1.73 | 0 | 110667 | `ea4b64c4` |
| JIT | ridge_run_a64 | 2 | 3.75 | 1.28 | 1.76 | 2.05 | 0 | 349324 | `6d465368` |
| JIT | mosskeep | 2 | 3.69 | 1.73 | 2.61 | 2.93 | 0 | 295023 | `7e417042` |
| JIT + regalloc | ridge_run_a64 | 2 | 3.63 | 1.19 | 1.70 | 2.00 | 0 | 349324 | `6d465368` |
| JIT + regalloc | cinder_run | 2 | 3.42 | 0.89 | 1.39 | 1.89 | 0 | 110667 | `ea4b64c4` |
| JIT | last_ember | 3 | 3.31 | 0.22 | 0.37 | 0.44 | 0 | 72852 | `1e7641c9` |
| JIT | cinder_run | 3 | 3.31 | 1.00 | 1.46 | 1.67 | 0 | 110667 | `ea4b64c4` |
| JIT | ridge_run_a64 | 3 | 3.31 | 1.30 | 1.98 | 2.98 | 0 | 349324 | `6d465368` |
| JIT | mosskeep | 3 | 3.20 | 1.74 | 3.39 | 3.58 | 0 | 295023 | `7e417042` |
| JIT + regalloc | ridge_run_a64 | 3 | 3.10 | 1.17 | 1.58 | 1.99 | 0 | 349324 | `6d465368` |
| JIT + regalloc | cinder_run | 3 | 2.94 | 1.02 | 1.61 | 8.16 | 0 | 110667 | `ea4b64c4` |
| JIT | last_ember | 4 | 2.86 | 0.27 | 0.45 | 0.78 | 0 | 72852 | `1e7641c9` |
| JIT | cinder_run | 4 | 2.86 | 1.20 | 1.82 | 2.36 | 0 | 110667 | `ea4b64c4` |
| JIT | ridge_run_a64 | 4 | 2.87 | 1.49 | 1.97 | 2.59 | 0 | 349324 | `6d465368` |
| JIT | mosskeep | 4 | 3.12 | 2.05 | 3.12 | 14.89 | 0 | 295023 | `7e417042` |
| JIT + regalloc | ridge_run_a64 | 4 | 3.27 | 1.46 | 2.86 | 10.76 | 0 | 349324 | `6d465368` |
| JIT + regalloc | cinder_run | 4 | 3.41 | 1.11 | 1.63 | 3.32 | 0 | 110667 | `ea4b64c4` |
| JIT | last_ember | 5 | 3.41 | 0.28 | 0.45 | 1.52 | 0 | 72852 | `1e7641c9` |
| JIT | cinder_run | 5 | 3.54 | 1.25 | 2.33 | 9.94 | 0 | 110667 | `ea4b64c4` |
| JIT | ridge_run_a64 | 5 | 3.54 | 1.55 | 2.28 | 12.83 | 0 | 349324 | `6d465368` |
| JIT | mosskeep | 5 | 3.50 | 2.11 | 3.45 | 15.80 | 0 | 295023 | `7e417042` |
| JIT + regalloc | ridge_run_a64 | 5 | 3.66 | 1.44 | 1.96 | 11.44 | 0 | 349324 | `6d465368` |
| JIT + regalloc | cinder_run | 5 | 3.69 | 1.05 | 1.56 | 1.77 | 0 | 110667 | `ea4b64c4` |
| interpreter | last_ember | 1 | 3.69 | 4.80 | 7.03 | 23.15 | 3 | 72852 | `1e7641c9` |
| interpreter | cinder_run | 1 | 3.51 | 41.34 | 61.88 | 88.90 | 1735 | 110667 | `ea4b64c4` |
| interpreter | ridge_run | 1 | 4.33 | 86.22 | 120.40 | 159.93 | 1798 | 349149 | `6d465368` |
| interpreter | last_ember | 2 | 4.53 | 4.82 | 7.00 | 16.64 | 0 | 72852 | `1e7641c9` |
| interpreter | cinder_run | 2 | 4.29 | 42.07 | 62.56 | 76.36 | 1731 | 110667 | `ea4b64c4` |
| interpreter | ridge_run | 2 | 4.42 | 80.22 | 108.80 | 123.58 | 1798 | 349149 | `6d465368` |
