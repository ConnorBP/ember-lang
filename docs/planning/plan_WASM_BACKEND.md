# plan_WASM_BACKEND: Ember to WebAssembly, and the Ember filters in the audio path on every platform

**Status:** plan, 2026-12-22. Branch `feat/wasm-backend` (from `feat/filter-lab` 5171658), worktree
a work folder outside the repository. Line references are to that commit. Nothing here is built. The measurements were made
with throwaway probes (Appendix A).

**The user's decision, 2026-12-22, verbatim, final:** "for the filter usage, I want you to use the filters directly in
ember form. On platforms with JIT, that will be perfectly fine, and for Wassam. you were gonna need to extend our
compiler tooling to allow us to pre compile straight to WASM assembly or finish Wasmjit".

This chooses option (a) of `plan_FILTER_LAB.md` section 6. The C++/JavaScript generator (b) and the hand port (c) are
declined. When a measurement below shows a problem, the answer is to make the Ember path faster and report the number.

**Tracking:** ROADMAP section "Ember to WebAssembly and the Filters in Ember Form (user decision 2026-12-22)" and the
TODO item of the same name.

## 0. Summary

1. **One emitter, two routes.** `src/thin_emit_wasm.{hpp,cpp}` turns the lowered ThinIR of a whole script into the
   bytes of one WebAssembly module.
   - **Ahead of time (first):** `ember_cli emit-wasm script.ember out.wasm`. The filters ship this way.
   - **At load time in the browser (later):** the same emitter, linked into our web module, hands its bytes to
     `WebAssembly.compile`. This is the "wasm JIT", and the console's carts use it.
2. **The filters on the web** run as those modules inside an `AudioWorklet`, one instance per lane.
3. **The filters on native** run on the JIT, called from the audio thread. **Today they are far too slow for the
   ANS13, and by more than the filter plan projected** (1.2). Existing passes recover only 9 to 12% (1.3). The JIT
   needs an audio tier (section 5), and the scripts need three changes, each checked by the filter lab (5.6). **Even
   then, three lanes at Quality 1 probably do not fit; at Quality 0 they should** (5.1).
4. **The target:** three filtered lanes under 25% of one Cortex-A35 core, measured on the device. At 1.3 GHz and
   48 kHz that is **2,257 cycles per sample per lane**.
5. **Bit for bit:** the same script gives the same bits on the x64 JIT, the ARM64 JIT and wasm. `tan`, `exp` and `log`
   are the only filter operations that break this, and they become Ember code (4.4).
6. **A conformance suite comes first** (section 8), with emitter mutants that must fail it.
7. **Order:** W0 conformance, W1 emitter, W2 filters compiled, S1 script changes, W3 worklet; N0 to N5 in parallel;
   then the music integration (M), then the carts (J). Section 9 has the "done when" of each.

**Decisions taken here:**

| # | Decision | Why |
|---|---|---|
| D1 | Ahead of time first, load time second, one emitter | The filters are fixed files, so they need no browser-side compiler. The load-time route reuses every byte of the emitter |
| D2 | Emit whole modules, not single functions | Wasm calls name function indices, and direct calls are what engines inline. The native emitters stay per function |
| D3 | 32-bit memory; IR addresses stay i64 and are wrapped at the access | Not every browser has 64-bit memory. The interpreter in our web module already works this way |
| D4 | Traps record a site id and execute `unreachable` | No cost on the hot path. JavaScript catches it; wasm cannot |
| D5 | Refuse, never approximate | A script with an unsupported operation gets no module and a full list of reasons |
| D6 | Math natives that are one instruction everywhere become intrinsics, marked on `NativeSig` by the extension that registers them | A host may bind its own function to the same name, so the name alone is not proof |
| D7 | `tan`, `exp` and `log` for the filters are written in Ember | One source for every backend. Libraries differ by 1 ulp even between two x64 machines (1.4) |
| D8 | One filter instance per lane (a bus), each with its own globals | A mono synth works this way, and it needs at most three instances |
| D9 | The envelope and the idle rule live in the Ember script | Otherwise they would be written once in C++ and once in JavaScript, which is what the user declined |
| D10 | The compiled filters ship as a generated, committed JavaScript file of base64 | The site's cache stamping covers scripts, not `.wasm` files (4.1) |

## 1. Ground truth

### 1.1 Earlier Ember-to-wasm work

**No Ember-to-wasm code generator exists, on any branch.** What exists:

| Work | State |
|---|---|
| `src/thin_interp.cpp`, the ThinIR interpreter (`plan_WASM.md`, `WASM_PROGRESS.md` W0 to W2) | Shipped. The web runs every script on it, compiled to wasm by Emscripten |
| `EMBER_WASM_INTERP` build, `ember_wasm` CLI, `ember_console_web`, the wasm2js fallback | Shipped |
| "JIT-in-WASM via runtime module generation" | Named and put out of scope (`plan_WASM.md` section 8): "the interpreter makes it unnecessary" |
| "Ember-to-wasm backend (a+)" | One sentence in `plan_FILTER_LAB.md` 6.2 |

So the user's "finish Wasmjit" has nothing half-built to finish. It starts here. All history was searched for "wasm"
in commit messages, and the tree for a wasm emitter.

**What helps:** ThinIR already feeds two emitters and the interpreter, and `num_convert.hpp`, `checked_arith.hpp` and
the interpreter define the semantics in portable C++.

**A gap found:** the interpreter **cannot run any filter script today**. `audio_store_sample` has the shape
`(i64, i64, i64, f32) -> void`, which its native dispatcher does not support, and it traps with "unsupported native
signature". W0 fixes that, because the conformance suite needs the interpreter.

### 1.2 What the shipped filters cost

Mono, 48 kHz, 512-frame blocks, Resonance 0.7, other parameters at their defaults. "JIT" is today's path (no passes).
"C++" is a mechanical translation of the same script at `-O2 -ffp-contract=off`; its output hash equals the JIT's in
all 16 configurations compared (four filters, two qualities, bypass on and off), so it is a fair floor.

| Filter | Quality | JIT, aarch64 instructions per sample | C++ floor | Ratio | ThinIR ops per sample | Divides per sample |
|---|---|---|---|---|---|---|
| Howl | 0 | 5,896 | 581 | 10x | 998 | 16 |
| Howl | 1 | 17,996 | 1,367 | 13x | 3,652 | 30 |
| Cascade | 0 | 8,081 | 684 | 12x | 1,475 | 40 |
| Cascade | 1 | 22,334 | 1,646 | 14x | 4,605 | 78 |
| Prism | 0 | 6,915 | 584 | 12x | 1,276 | 22 |
| Prism | 1 | 18,836 | 1,357 | 14x | 3,910 | 28 |
| Squelch | 0 | 10,512 | 929 | 11x | 2,079 | 55 |
| Squelch | 1 | 27,147 | 2,134 | 13x | 5,803 | 107 |

What this means:

1. **`plan_FILTER_LAB.md` 6.2 was too low.** It projected 3,600 to 5,200 instructions a sample from a one-saturator
   probe. The shipped filters at Quality 1 take 18,000 to 27,000. At 1.3 GHz and 0.5 to 1.0 instructions per cycle
   (assumed), **one lane of Squelch would take 100 to 200% of an A35 core**, and one lane of Howl 66 to 133%.
2. **Even C++ would miss the target at Quality 1 with today's scripts:** three Squelch lanes at the floor are
   307 M instructions a second, 24 to 47% of a core. So the JIT work alone cannot reach it; the scripts must also
   do less work (5.6).
3. **Divides need their own budget.** Double-precision divides are slow and not pipelined on small in-order cores.
   Squelch does 107 a sample. At an assumed 20 to 30 cycles each they alone would use the whole 2,257-cycle budget.
   N0 measures the real figure.
4. **On the interpreter** (with the missing shape added in a scratch copy, and with counting code in it) Howl took
   about 100 us a sample and Squelch about 340 us on this host. A sample lasts 20.8 us. The interpreter is not an
   option for audio.

**Where Quality 1 spends it** (Squelch, per sample): 58 script calls, 44 native calls, 102 depth checks, 136 budget
checks, 195 bounds checks, 2,336 `LoadFrame` and `StoreFrame` operations (array reads included), 763 constants, and 912
floating-point operations.

### 1.3 What the existing optimiser recovers

aarch64 instructions per sample at Quality 1; every output hash was unchanged on both architectures.

| Configuration | Howl | Squelch |
|---|---|---|
| Today | 17,996 | 27,147 |
| Register allocation only | 17,345 | 26,382 |
| The standard passes and register allocation | 16,591 | 24,391 |
| Those plus `inline`, `ssa`, `lsr`, `bounds-elim`, static module | 16,454 (-9%) | 23,958 (-12%) |

The reasons are in the code:
- `run_regalloc` never allocates floats: `is_reg_candidate` returns false for them (`src/regalloc.cpp`).
- The ARM64 emitter computes everything through x9 and v0, and every float has a frame home.
- `inline` accepts only leaf functions with integer parameters and no float operations (`opt_inline.cpp`).
- `ssa` does promote float slots, but the emitter then stores them to frame homes again.

### 1.4 `tan`, `exp` and `log` differ between platforms

One million inputs per function over the filters' ranges, compared bit for bit with glibc 2.36 on this x64 host (which
uses its FMA code paths). Every difference is exactly 1 ulp.

| Compared with x64 glibc (FMA) | `tan` differs | `exp` differs | `log` differs |
|---|---|---|---|
| The same glibc with FMA turned off | 12 | 667 | 5 |
| glibc on aarch64 | 0 | 0 | 0 |
| Emscripten's libm (musl) | 39,938 | 667 | 5 |
| V8 `Math.*` (node 22) | 39,938 | 96,830 | 9,668 |

So the libraries do not even agree between two x64 machines. Everything else in the filters does agree: the C++
translation compiled for x64, aarch64 and wasm gave equal output hashes for all four filters at both qualities over
204,800 samples. Those runs held every parameter still, so they made only a handful of distinct library calls. They
are evidence for the arithmetic, not for a moving cutoff.

**A related defect.** On aarch64, `lerp_f64` and `lerp_f32` compile to a fused `fmadd`, because `ember_ext_math` is
built without `-ffp-contract=off` (`ember_console_core` has it). On x64 they do not. The same script can therefore
differ in the last bit. W0 fixes the flag.

### 1.5 Browser facts, measured

Headless Chromium 135 and Firefox 128. Safari was not available and is untested.

| Question | Chromium 135 | Firefox 128 |
|---|---|---|
| Sign-extension, saturating conversion, bulk memory, tail calls | yes | yes |
| Exceptions: legacy form / new `exnref` form | yes / no | yes / no |
| Compile a module synchronously inside a worklet | yes | yes |
| Pass a compiled `WebAssembly.Module` in `processorOptions` | yes | yes |
| Post one through the worklet's port | **no** (`messageerror`) | yes |
| Synchronous compile on the main thread | up to 8 MB | 9 MB worked |
| **Subnormals inside a worklet** | **flushed to zero** | **flushed to zero** |
| Subnormals on the main thread | kept | kept |
| `addModule` from `file://`: file / blob URL / `data:` URL | no / no / yes | no / yes / yes |
| `fetch`, `TextDecoder`, `performance` inside a worklet | absent | absent |

**This corrects `plan_FILTER_LAB.md` 1.1**, which says JavaScript never flushes subnormals. Inside a worklet both
browsers treat them as zero, for JavaScript and wasm alike, in the constructor as well as in `process`.

### 1.6 The IR's shape

`lower_function` was wrapped and its output analysed for every script in `tests/lang/valid_*` and `runtime_*` (606 files)
and all 16 carts, before passes.

| | Language suite | Carts |
|---|---|---|
| Functions | 3,543 | 2,297 |
| Blocks / instructions | 38,216 / 344,710 | 38,856 / 231,245 |
| Functions with loops | 252 | 625 |
| **Irreducible control flow** | **0** | **0** |
| VRegs defined with two value classes (int, f32, f64) | 0 | 0 |
| Largest function, in blocks | 1,804 | 268 |

The detector reports a hand-made irreducible graph correctly. The carts use no float operations, indirect calls,
try/catch, lambdas or GC operations at all.

## 2. The emitter

### 2.1 Files and interface

- `src/wasm_writer.hpp`: LEB128, sections, type interning, code buffers. No ThinIR knowledge.
- `src/thin_emit_wasm.{hpp,cpp}`: ThinIR to a module.
- `src/wasm_build.{hpp,cpp}`: script source to a module (lex, parse, sema, globals, lowering, passes, emit, metadata).
  The CLI, the tests and the browser route all call it.

```cpp
struct WasmEmitOptions {
    enum class Memory { Own, Imported } memory;    // Own: ahead of time. Imported: load time, shares the host's memory
    enum class Profile { Script, Audio } profile;  // Audio: @realtime entry points only, no imports allowed (2.8)
    uint32_t globals_base, stack_bytes;            // Own: chosen by the tool. Imported: given by the host
};
struct WasmTrapSite { uint8_t reason; std::string detail, fn; uint32_t line, col; };
struct WasmEmitResult {
    std::vector<uint8_t> bytes;                    // empty on refusal
    std::vector<std::string> refusals;             // every reason, not just the first
    std::vector<WasmTrapSite> sites;
    std::vector<std::string> imports;
};
WasmEmitResult emit_wasm_module(const std::vector<const ThinFunction*>&, const CodeGenCtx&, const WasmEmitOptions&);
```

The output must be **deterministic**: the same script gives the same bytes from an x64 host, an aarch64 host and the
emitter running inside wasm. So no iteration over unordered containers reaches the output. A test compares all three.

### 2.2 Control flow

- **Method:** structure the graph from its dominator tree (Ramsey, "Beyond Relooper", ICFP 2022). A loop header opens
  a `loop`; a block with two or more forward predecessors ends a `block`; branches become `br` and `br_if`.
- **Irreducible graphs are refused** with the function's name. None was found (1.6), but a pass could make one, so
  the check runs after passes.
- **No recursion in the emitter** over blocks: one language test has 1,804.
- The entry block may itself be a loop header.
- `Trap` terminators call the trap helper (2.7) and end in `unreachable`.

### 2.3 Values and the frame

- **Each VReg becomes one wasm local** of its class (i64, f32 or f64). A slice pair becomes two i64 locals. A VReg
  defined with two classes is refused.
- **Frame slots that only scalars touch become locals too.** `find_promotable_slots` in `opt_ssa.cpp` already decides
  this. It moves to a shared `src/frame_slots.{hpp,cpp}`, so the SSA pass, the native tier and this emitter use one rule.
- **Everything else** (arrays, structs, address-taken slots, string buffers, GC roots) lives in a shadow stack in
  linear memory, addressed from a mutable `$sp` global. Functions without such slots never touch it. No filter
  function needs it.
- **Spill homes:** a producer with `meta.frame_off != 0` also writes its slot. The write is dropped only when nothing
  loads that slot.
- **Address values** stay i64 in the IR. When every use of an `IndexAddr` or `FieldAddr` result is a memory access, the
  emitter keeps the i32 index and puts the constant part in the access's `offset`. The offset is added without
  wrapping, so an access can fault but never wrap round.

### 2.4 Memory layout

**Ahead of time** (own memory, exported, fixed size, no growth):

| Region | Content |
|---|---|
| 0 to 1,023 | Reserved: a null address reads zeros or faults, and never hits data. The trap record is at 16 |
| Read-only data | String literals (later) |
| Globals | The typed layout of `compute_host_globals_layout`, initial values as a data segment |
| Host block | Audio profile: the `AudioContext`, parameters, parameter changes, events, sample buffers, state scratch |
| Shadow stack | Grows down. Its size is the worst path of the call graph, or a fixed 1 MiB when the script recurses; since the review fix, at least `max_call_depth` times the largest frame (cap 256 MiB) |

The four filters have about 9 KB of globals each, so a module needs two or three 64 KiB pages.

**Load time:** the module imports the web module's memory and function table. `ctx.globals_base` and the `context_t`
are already addresses in that memory, so nothing is copied.

### 2.5 Calls and natives

- `CallScript` is a direct `call`. Hot reload replaces the whole module.
- Each script function is exported by name only if it is an entry point.
- **Natives, in order:**
  1. **An intrinsic** (`NativeSig::intrinsic`, 5.2) becomes instructions.
  2. **Otherwise an import** `ember.<name>` with the signature's types.
  3. In the Audio profile an import is a refusal: `native 'tan_f64' has no wasm form in the audio profile (line 41)`.
- At load time, `NativeSig::fn_ptr` is an index into the web module's function table. The page passes
  `table.get(index)` as the import, so a wrong signature fails when the module is instantiated.
- **A pitfall in native signatures:** a slice's pointer is `uint8_t*` in C++, which is i32 in wasm, not i64.
  The interpreter already handles this (`NArgK::P`), and the import signature uses the same rule.

### 2.6 Semantics that must match the native backends

| Operation | Rule | Wasm |
|---|---|---|
| Integer arithmetic | 64-bit operation, then normalise to the type's width | `i64.*`, then `extend8/16/32_s` or a mask. `bool` masks to 8 bits |
| `<<`, `>>` | The count is taken mod 64 at every width, then normalise | `i64.shl`, `shr_s`, `shr_u` do this |
| `/`, `%` | Zero traps `DivByZero`; MIN with -1 traps `DivOverflow` at the operand width, for `%` too | Explicit checks first. Wasm's own traps carry no reason, and its `rem_s` returns 0 for MIN % -1 |
| Float to integer | Truncate, saturate at the target width, NaN is 0 | `i64.trunc_sat_*`, then clamp for narrow targets |
| Integer to float | One rounding to nearest even | `f64/f32.convert_i64_s/u` |
| f32 arithmetic | Rounded to f32 at each step | `f32.*` |
| Float compare | False with NaN, except `!=`; an f32 constant is rounded to f32 first; mixed widths widen | `f64.lt` and so on |
| Float `%` | C `fmod` | Exact by definition, so a helper function in the module gives the same bits. Not needed by the filters |
| Fused multiply-add | Never | Core wasm has none. Relaxed SIMD is not used |
| NaN results | The sign and payload are **not** part of the contract: x64 and ARM64 already produce different default NaNs. No program sees them: `f64_bits`, `f32_bits`, text and the bytes a global starts with have one pattern (TYPE_SYSTEM.md, "NaN has one bit pattern") | Conformance compares any NaN as equal to any NaN |
| Subnormals | Native keeps them, worklets flush them (1.5) | The scripts flush their own state (`fl_flush`). The native audio thread sets flush-to-zero to match (5.7) |

**Look-alike instructions that are wrong:**
- `min_f64` is `a < b ? a : b`. Wasm's `f64.min` differs for NaN and for -0. It becomes a compare and `select`.
- `round_f64` rounds halves away from zero. Wasm's `f64.nearest` rounds them to even. It becomes a short sequence.
- `abs`, `sqrt`, `floor`, `ceil` and `trunc` are exact matches.

### 2.7 Checks, traps and budgets

- **Bounds:** one unsigned compare, as native. The wasm engine's own memory check is a second fence, not a substitute:
  it would let an index reach a neighbouring array.
- **Traps:** a failing check calls `$trap(site, a, b)`. That writes the site id and operands to the trap record and
  executes `unreachable`. The site table gives reason, detail, function, line and column, equal to the native
  `debug_trap_locs` report. JavaScript catches the error and reads the record.
- **At load time** the C++ core calls the script through a small JavaScript trampoline with `try/catch`, because C++
  cannot catch a wasm trap. The trampoline restores the C++ stack pointer. No console native calls back into a
  script, so no C++ frame lies between the trampoline and the trap.
- **Budget:** the same costs at the same `BudgetCheck` operations. Ahead of time the counter is a wasm global. At load
  time it is `context_t::budget_remaining`, because drawing natives charge it.
- **Depth:** `DepthCheck` as native. When the call graph has no cycles and its depth fits the limit, no check can fire
  and all of them are dropped. `@realtime` graphs never have cycles; sema enforces that.
- **The audio budget** is per block: 200,000 units a frame, about four times the 50,000 the
  heaviest filter (Cascade) uses. A runaway edit
  then ends in a trap, not a hung audio thread.

### 2.8 Unsupported at first

**W1 supports the 23 operations that all 78 functions of the four filters lower to:** `ConstInt ConstFloat LoadFrame
StoreFrame LoadGlobal StoreGlobal Add Sub Mul Not FAdd FSub FMul FDiv Cmp Cast CallNative CallScript IndexAddr
BoundsCheck DepthCheck BudgetCheck StoreAddr`. Plus `Move` and `ConstBool`, which passes create.

Refused until a later stage: the other integer operations (cheap; they come in W1b with the conformance matrix),
slices, strings, structs by value, `FMod`, indirect and cross-module calls, try/catch, GC and lambdas. Refused with no
plan: coroutines, threads, `call_raw`, keyed dispatch.

**A refusal is loud.** The tool prints every reason with its line and exits 3 with no output file. At load time the
whole module falls back to the interpreter and `ec_backend_reason()` says why, as the console JIT does.

### 2.9 Validation

- `verify_thin_function_for_codegen` runs before emission, as for native.
- Tests validate every module with two independent engines: node, and Binaryen's `wasm-opt` from the emsdk.
- The tool does not run an optimiser. The browser's own compiler does that work.
- A `ember.meta` custom section carries the profile, the ABI version, the source hash, the parameter table and the
  trap sites.

### 2.10 Browser support

The baseline is WebAssembly with sign-extension, saturating conversion and mutable globals. No SIMD, threads, 64-bit
memory, tail calls or exceptions. Try/catch, when it comes, uses the legacy exception form, which both tested browsers
have and the console module already relies on. Without WebAssembly the page uses the wasm2js fallback, which keeps the
interpreter and plays lanes unfiltered.

## 3. The tool

```
ember_cli emit-wasm <script.ember> <out.wasm> [--profile script|audio] [--passes default|none|LIST] [--print-sites]
```

- It sits beside the existing `emit-em`.
- `--profile audio` requires `@realtime process_f32(ctx, frames)`, registers only the `audio_*` and math natives (as
  `EmberModule::compileSource` does), and adds the exports of 4.2.
- Exit codes: 0 written, 2 usage, 3 compile error or refusal.

## 4. The filters on the web

### 4.1 Packaging

- `tools/build_filter_modules.sh` compiles `examples/filters/*_vst.ember` and writes
  `web/console/filter_modules.js`: base64 modules plus their metadata, ASCII only.
- It is committed. A CTest regenerates it and fails on any difference.
- **A script rather than `.wasm` files,** because the staging step stamps script URLs with the content hash and the
  service worker follows them. The page loads it only when a tune has a filter line.

### 4.2 The module's interface

| Export | Meaning |
|---|---|
| `memory` | The module's memory |
| `ember_block(frames: i32) -> i32` | Fills the `AudioContext`, runs `process_f32`, returns 0. Takes i32 so the audio thread allocates no BigInt |
| `ember_in`, `ember_out`, `ember_params`, `ember_changes`, `ember_events` | i32 globals: addresses of the host block |
| `ember_max_frames` | 512 |
| `ember_save`, `ember_load` | The script's `save_state` and `load_state` |

The scripts still see the VST `AudioContext`: parameters, sample-accurate parameter changes and events. The same file
runs in the VST wrapper, on the console and in the browser.

### 4.3 The worklet

- **One `AudioWorkletNode` per filtered lane:** one mono input and one mono output. Lane voices connect to it instead
  of the master gain, and it connects to the master.
- The node receives the module's **bytes** in `processorOptions` and compiles them in its constructor. Posting a
  compiled module through the port fails in Chromium (1.5).
- Nodes are created when a tune loads, not when a note plays.
- **Control:** an a-rate `trig` parameter steps up by one at each onset, scheduled with `setValueAtTime`. It shares the
  timeline of the gain ramps, so it is sample-accurate and needs no messages. `note`, `cut`, `res`, `env`, `dec`,
  `drive` and `key` are k-rate. The processor turns changes into the `AudioContext`'s change and event lists.
- **A trap** is caught in `process`. The lane then passes its input through, and the page logs the reason and line once.
- **Cost:** the C++ translation took 170 to 620 ns a sample in wasm under node on this loaded host, or 1 to 3% of a
  desktop core per lane. W3 measures the compiled Ember filters, on a phone as well if one is available.

**Fallbacks.** Each logs one line and plays the lane unfiltered:

| Case | Why |
|---|---|
| No `audioWorklet` (old browser, or not https or localhost) | The platform forbids it |
| `addModule` fails | From `file://`, a `data:` URL is tried first; it worked in both browsers |
| The module does not compile | Reported with the engine's message |
| The wasm2js page | No WebAssembly |

### 4.4 Bit-exactness

- **`tan`, `exp` and `log` move into Ember**, in the filters' shared block: `fl_tan`, `fl_exp` and `fl_log`, in f64
  arithmetic only. Accuracy target: relative error at most 1e-12 over the ranges used. They run at control rate (5.6),
  so their cost is small. The compiled filters then import nothing.
- **What is compared:** the f32 output and every bit of `save_state`, for the same input and parameter automation.
- **Before that lands (W2)** the node harness replays a table of the library results recorded from the x64 run. So
  every other operation is checked bit for bit from the first day, and the library question stays separate.
- **What will not be bit-exact:** the whole mix. The web's oscillators are the browser's and native's are ours, so
  the console's A/B test keeps its tolerances. Given the same lane input, the filter's output is exact.

## 5. The filters on native

### 5.1 Target and method

- **Target:** three filtered lanes under **25% of one A35 core**, at the device's audio rate. The figure is the
  increase in the audio thread's CPU time with filters on, over the same tune with filters off.
- **2,257 cycles per sample per lane** at 1.3 GHz and 48 kHz. The clock is assumed; N0 reads the real one.
- **Instruction counts guide the work, cycles decide it.** Divides make the two disagree (1.2).
- The main session runs the device benchmarks. `filter_bench` prints one table: filter, quality, lanes, cycles per
  sample, and the output hash.

The steps, with instruction counts for Howl / Squelch at Quality 1:

| Step | Effect |
|---|---|
| Today | 17,996 / 27,147 |
| The scripts do less (5.6): the C++ floor falls | from 1,367 / 2,134 to about 700 / 1,300 |
| The JIT gets within 1.6x of its floor (5.2 to 5.5) | **1,120 / 2,080** |

**What to expect, as an estimate** (1.6x the reduced floor, 0.7 instructions per cycle, 25 cycles per divide, all
three assumed; divide counts after 5.6):

| Filter | Quality | Cycles per sample | Against 2,257 |
|---|---|---|---|
| Howl | 0 | about 900 | fits |
| Howl | 1 | about 2,300 | at the limit |
| Squelch | 0 | about 1,600 | fits |
| Squelch | 1 | about 3,700 | **misses** |

So the target looks reachable for three lanes at Quality 0, and **not for three lanes at Quality 1**. A mix may fit:
the target is a total, and one Quality 1 lane beside two at Quality 0 is possible. N0 replaces the assumptions with
measurements before the large N3 work starts. If a tune's lanes do not fit, the answers in order are: fewer divides,
Quality 0 for a lane, then a user decision with the numbers. Never C++.

### 5.2 Intrinsics

- `NativeSig` gains `NativeIntrinsic intrinsic = None`. `ext_math` and `ext_audio` set it when they register.
- **Pure:** `abs`, `sqrt`, `floor`, `ceil`, `trunc`, `min`, `max`, `clamp`, `lerp` (unfused), f32 and f64.
- **Audio:** `audio_load_sample`, `audio_store_sample` (f32 and f64), `audio_get_sample_rate`, `_block_size`,
  `_num_*_channels`, `_get_parameter`, the change and event getters, and `load_*`/`store_*`.
- **The audio ones expand in the IR**, into ordinary loads, compares and branches with the C++ versions' exact checks
  (null, precision, channel, index). One expansion then serves x64, ARM64 and wasm.
- `thin_effects`, the inliner and the register allocator treat an intrinsic as what it is, not as a call.
- **Effect:** 44 native calls a sample (Squelch) become 5, the `exp` and `tan` calls, which S1 then removes.

### 5.3 Inlining

- Extend `inline` to float parameters, results and operations, and to callees that themselves call.
- For `@realtime` entry points, inline the whole call graph, callees first. It has no cycles, and a script module
  reloads as a whole, so `inline_assume_static_module` is sound.
- Keep each callee's `BudgetCheck`. Drop the depth checks by the proof in 2.7. Keep each instruction's source line, so
  trap reports still name the right place.
- A size cap applies (final function at most 4,000 instructions), with a logged reason when it stops.
- **Effect:** removes 58 calls and 102 depth checks a sample. It also makes the hot loop a leaf, which frees the
  caller-saved registers.

### 5.4 The ARM64 audio tier

A second emission path, `emit_arm64` with `CodeGenCtx::enable_opt_tier`, for functions without try/catch or GC roots:

- **Registers for floats:** v8 to v15 across calls, plus v16 to v31 in leaf code. Integers as today, plus the
  caller-saved registers in leaf code.
- **Operands in place:** `fadd d3, d8, d9`, not three moves through v0 and v1.
- **Compare and branch as one pair;** immediates in the instruction; `[base, index, lsl #3]` addressing.
- **Constants** in registers when a loop uses them, otherwise from the literal pool. Today each one is built from up
  to four moves.
- **Bounds checks** as `cmp` and `b.hs` to a cold block. Trap code moves out of the hot path.
- **The budget** stays in a register through a leaf loop, and is written back at exits and traps.

The existing path stays the default for everything else. The tier must pass the whole language suite before any audio
uses it, and a refusal falls back to the existing path with a logged reason.

**x64** gets 5.2, 5.3 and 5.5 through the IR. It keeps its emitter: desktops have the headroom.

### 5.5 Loops

- **Unroll** constant loops up to 40 iterations when the body is small. The half-band is 18 after 5.6.
- **Merge bounds checks:** checks of `base + constant` against one length keep only the smallest and largest.
- **Batch the budget** (audio profile only): a loop with a constant count charges its total once, before it starts.
  Units stay equal. A trap would fire at the loop's start, not inside it, so carts do not get this.

### 5.6 Changes to the scripts (S1)

These help every backend. **They wait for the Prism fix on `feat/filter-lab` to merge**, and each is re-checked by the
filter lab. The floors below come from the C++ translation with the same change.

| Change | Howl Q1 | Squelch Q1 | Can it be heard? |
|---|---|---|---|
| Today's scripts | 1,367 | 2,134 | |
| Control rate: parameters, `exp`, `tan` and coefficients every 16 samples | 1,044 | 1,877 | The coefficients ramp linearly between points. `zipper`, `glide` and `nlref` decide |
| Half-band with a mirrored ring and folded taps | 1,031 | 1,796 | No: the same filter, rounded in a different order |
| Both | 698 | 1,525 | |
| Squelch: factor once for its two solves | | 1,305 | No: the same algebra |

(The control-rate figures were measured without the ramp, which adds a few instructions.)

- **The 16-sample grid counts samples in the filter's state, never from the start of a block.** Otherwise `blocks`
  fails, and the web (128-frame blocks) would differ from native (512).
- **Fewer divides in Squelch,** counted from the source: 107 a sample today.
  - The shared factorisation removes 40.
  - Dividing by the constant `SQ_S` is another 20. They become multiplications.
  - The 20 saturator divides come five at a time, and each group can share one divide (invert the product, then
    multiply back). That saves 16.
  - About 30 remain. Every filter's `.flab` spec must still pass.
- **An idle rule in Ember:** after 100 ms of silent input and output below 1e-6, the script writes zeros until the
  input or a note returns. It is counted in samples, so it is the same everywhere.

### 5.7 The audio thread

- **Compile on the main thread** when a tune with filters loads, one copy per lane, because globals are baked as
  absolute addresses. (Compiling a filter takes about 3 ms on this host.) Pages are sealed before the audio thread
  sees the pointer, and freed only after it has let go.
- Each lane has its own `context_t`, checkpoint and globals.
- `ScopedDenormalDisabler` (`examples/vst3_wrapper/denormal_guard.hpp`) wraps the filter calls, to match the
  worklets (1.5).
- **A trap** marks the lane dead. It plays unfiltered, and the main thread logs the reason and line once.
- **No JIT** (an unsupported host): the lane plays unfiltered and says so.

## 6. The console's carts on the wasm backend (plan only)

**J0 is done and the detailed plan is section 12, which replaces this outline (2026-12-22).**

**What it gains.** On the host, carts run 19 to 67 times slower on the interpreter than on the JIT
(`plan_CONSOLE_JIT.md`), before any wasm overhead. The web pays that today. The filters' C++ translation ran in wasm
at 0.9 to 2 times its x64 time (loaded host), so most of the gap should close. J0 measures it on three carts first.

**What it needs:**

1. **Operations.** Carts use 33 of the 54 ThinIR operations and none of the hard ones (1.6). Beyond W1 that is the
   rest of the integer set, `CopyBytes`, `MakeSlice` and `StringDecrypt`, and slices as arguments.
2. **Tier-up.** `ec_load` is synchronous. The cart starts on the interpreter at once, `WebAssembly.compile` runs in the
   background, and the console switches at a tick boundary. Both backends share the globals, the slots and the budget,
   and a call tree never mixes them.
3. **Exact parity:** the same units, trap records, frame hashes and saves as the interpreter, on every cart.
   `cart_cmp.sh` gains a wasm backend.
4. **Budget after natives:** a drawing native that exhausts the budget must trap right after it returns, as in the
   interpreter (RC58).
5. **Hot swap** builds a new module. The old one is dropped with its table entries.
6. **Safety.** A cart's module shares the console's memory. An emitter bug could therefore corrupt the console, though
   not the page. Community carts stay on the interpreter until the differential fuzzer has run clean, the same rule as
   the native JIT.
7. **The wasm2js page** keeps the interpreter for good.

## 7. The music integration (after `feat/music-slide-lead` merges)

The surface is `plan_FILTER_LAB.md` 6.1, with these points settled:

- **Tune text:** `filter <lane> <type> cut .. res .. env .. dec .. drive .. key ..`. Sections inherit it and may
  override it. Drums take no filter.
- **Game API:** `music_filter(lane, cut, res)`; `(lane, 0, 0)` turns it off.
- **Records:** bits 22 and 23 of field 0 carry lane + 1, only on a lane that has a filter. Every existing stream stays
  byte-identical. `plan_MUSIC_SLIDE.md` 5.1 says those bits are always 0, and its ABI test asserts it, so that mask
  and that test change here.
- **Settings** travel per tick in a new export, `ec_audio_filters()`: one fixed row per lane.
- **Envelope, key tracking and idle** are Ember code in the shared glue (D9), driven by note events. They need new
  parameter ids after the ones in use.
- **Native lanes:** `mix()` sums each filtered lane into its own buffer, runs the filter over the segment, and adds
  the result before the master gain and the compressor. Unfiltered voices take today's path exactly.
- **The Music panel** gets a filter row per lane.
- **First use: Cinder Run's bass,** which the user has invited ("feel free to use some filters too if you want for some
  baselines or something"). Squelch and Howl versions are rendered beside the current bass, and the user's ear picks.
- The filter's quality on the console (`plan_FILTER_LAB.md` D4) is set from the measured table.

This stage gets its own plan, `plan_MUSIC_FILTERS.md`, when the slide lead has merged.

## 8. Tests and controls

### 8.1 The conformance suite (`tests/backend_conf/`)

**It runs the same script on four backends and compares bits:** the interpreter, the x64 JIT, the ARM64 JIT under
`qemu-aarch64`, and wasm under node.

- **Each run prints:** the result's raw bits, or the trap's reason, detail, line, column and operands; the units used;
  and a hash of the globals block. NaNs are made equal first.
- **Corpus:**
  - `tests/lang/valid_*` and `runtime_*`, 606 files;
  - a semantics matrix: every operation at every width with edge values (MIN, -1, 0, shift counts from 0 to 127, NaN,
    both zeros, subnormals, infinities, 2^53 +/- 1, 2^63), each trap in a call, a loop and an inlined function;
  - the four filters (8.2);
  - later, the carts.
- **Skips are explicit.** `allowlist.txt` names each unsupported script and its refusal reason. A refusal that is not
  listed fails, a listed script that starts working fails, and the number of scripts compared has a floor.
- **The emitter's bytes** must be equal from the x64 build, the aarch64 build and the emitter inside wasm.
- **Known gaps to expect in W0:** the interpreter's missing native shape (1.1), the fused `lerp` (1.4), and possibly a
  float compare against an f32 immediate, which ARM64 rounds and the interpreter does not (read from the code, not
  reproduced).

### 8.2 The filters

- All four, both qualities, at 44.1, 48 and 96 kHz. Input: noise, a saw bass and silence. Parameters: still, a cutoff
  sweep, resonance steps, and torture jumps. Output and `save_state` are compared bit for bit on x64, ARM64 and wasm.
- Blocks of 1, 128, 333 and 512 must give the same bits.
- **In the real worklet:** `OfflineAudioContext` in Chromium renders a lane from a fixed input buffer. It must equal
  the native output with flush-to-zero on. node cannot flush, so it is compared with native flush-to-zero off.
- The filter lab stays the judge of whether a filter is *right*. This suite only proves that the backends agree.

### 8.3 Emitter mutants

A test-only build of the emitter with one deliberate fault at a time. **Each must fail the suite, in the named place:**

| Mutant | Must be caught by |
|---|---|
| `%` without the MIN / -1 check | matrix: MIN % -1 must trap |
| `shr_u` for a signed shift | matrix: negative shift |
| no normalise after a 32-bit add | matrix: i32 wrap |
| `i64.trunc_f64_s` (trapping) for the saturating form | matrix: NaN and 1e30 casts |
| `f64.min` for `min_f64` | matrix: NaN and -0 |
| `f64.nearest` for `round_f64` | matrix: 0.5, 2.5 |
| `gt_u` for `ge_u` in the bounds check | matrix: index equal to length |
| a `br` one level too shallow | language corpus: nested `break` |
| a budget cost one too small | units comparison |
| the trap site of the previous instruction | trap line comparison |
| a dropped spill-home write | language corpus, after passes |
| f64 arithmetic kept unrounded for f32 | matrix: f32 chains |

The suite's own controls: a script with a deliberate per-backend difference must be reported, and an empty corpus must
fail.

### 8.4 Speed

Time is printed and never gates CTest, as elsewhere in the repo. Instruction counts under QEMU are exact, so they do
gate: each filter has a ceiling, lowered as the N stages land.

## 9. Stages

Each stage is one or more commits and is reviewed before the next. W and N can run side by side after W0.

| Stage | Work | Done when |
|---|---|---|
| **W0** | Conformance runner and corpus for the interpreter, x64 and ARM64. Fix the interpreter's native shape and the fused `lerp` | The three backends agree on every script not on the allowlist. The runner's controls fail as they should |
| **W1** | `wasm_writer`, `thin_emit_wasm` for 2.8's set, `emit-wasm`, node in the suite, the mutants | Every supported script agrees. Every mutant fails in its place. Bytes are equal from x64 and aarch64 |
| **W1b** | The remaining integer operations | The whole integer matrix runs on wasm |
| **W2** | The filters compiled, library calls replayed (4.4) | 8.2 passes under node |
| **N0** | `filter_bench`; the device's clock, divide cost and a baseline | The first measured table is in section 10 |
| **N1** | Intrinsics, for all backends | At most 5 native calls a sample. Hashes unchanged |
| **N2** | Inlining for `@realtime` | No script calls in the hot loop. Trap lines unchanged. Hashes unchanged |
| **S1** | The script changes of 5.6 and `fl_tan`, `fl_exp`, `fl_log`, after the Prism fix merges | All `.flab` specs pass. The compiled filters import nothing. New renders go to the user if a check moved |
| **N3** | The ARM64 audio tier | The language suite passes on it under QEMU and on the device. Within 1.6x of the C++ floor |
| **N4** | Loop work (5.5) | As N3, with lower ceilings |
| **N5** | Device measurement | **Three lanes under 25% of one A35 core**, or the shortfall and the next step reported |
| **W3** | Packaging, worklet, fallbacks, a dev page | 8.2's worklet test passes in Chromium and Firefox. Each fallback is tested |
| **M** | Music integration (section 7), after the slide lead merges and N5 | Its own plan. Old streams byte-identical |
| **J0** | Three carts through the load-time route, by hand | Done 2026-12-22 (12.1): 19 to 65 times faster at p50; go |
| **J1** | Carts on wasm, in the stages J1a to J1f of 12.13 | All carts equal to the interpreter; tier-up; fuzzer clean |

- **First:** W0. Then W1 and W2, which answer the user's "pre compile straight to WASM".
- **Any stage that changes `src/`, `extensions/` headers or `CMakeLists.txt`** rebuilds both web modules and re-stamps
  `console/web_module_inputs.txt` once, at its end.

## 10. Results

### 10.1 N0 and the first native speed-up (2026-12-22)

**The tool.** `tools/filter_bench/main.cpp` (target `filter_bench`, built with `EMBER_FILTER_LAB`). It compiles a filter script the way the VST wrapper does (`EmberVst3::ProcessPlan`), runs it over 512-frame blocks and prints ns a sample, percent of one core at 48 kHz, median and p99 per block, the output hash, the level per lane and a C++ biquad baseline. Options: `--scene 0|1` (scene 1 automates the knobs and flips Quality for a tenth of the run), `--quality`, `--lanes`, `--f64`, `--opts`, `--frames N` (fixed length, for counting), `--dir`, `--script`, `--seconds`, `--dump DIR`, `--ir DIR`. It prints the cpufreq governor and clocks, because a figure without a clock is not a figure. `tools/filter_bench/count_insns.sh` counts aarch64 instructions a sample under QEMU (the difference of two runs of different length). `tools/filter_bench/ref_hashes.sh` prints the bench hashes and the `filter_lab render` WAV hashes that every change here is compared against.

**The deliverable.** a work folder outside the repository holds an aarch64 binary built with the old-glibc recipe (needs GLIBC 2.27 or older), an x64 binary, the four scripts and `RUN.txt`. The command on the device is `taskset -c N ./filter_bench --dir scripts --seconds 5`; the `after` binary uses the new audio path by default and `--opts none` gives the old code.

**What changed.** All of it is switched by `CodeGenCtx::audio` (set only by the wrapper's compile, `audio_pipeline.cpp`), so carts and every other compile are unchanged. The words of `--opts` (and the environment variable `EMBER_AUDIO_JIT`; `default` is all of them):

| Word | What it does |
|---|---|
| `passes` | the IR passes: inline, ssa, constprop, forward, copyprop, instcombine, cse, gvn, licm, lsr, bounds-elim, boolbranch, dce, dse, simplifycfg, spill_elim, peephole. No pass reorders or fuses a float operation |
| `regalloc` | the existing integer register allocator |
| `inline` | whole-module inlining (no effect without `passes`) |
| `samples` | `audio_load_sample` and `audio_store_sample` (f32 and f64) emitted inline, with the native's own guards (null context, precision, channel and index range, null buffer or channel pointer give 0 or no store). Marked by `NativeSig::intrinsic`, set by `ember_ext_audio`; the offsets are in `src/audio_abi.hpp` with static asserts against `AudioContext` |
| `forward` | a value just produced in x9 or v0 is not reloaded (ARM64) |
| `operands` | no operand shuffles; immediate forms for add, sub, compare (ARM64) |
| `cmpbr` | a single-use compare feeding its block's branch becomes compare and conditional branch (ARM64 and x64) |
| `index` | a global fixed array element becomes one scaled indexed load or store (ARM64) |
| `layout` | no jump to the next block; `cbz` and `cbnz` fall through (ARM64 and x64) |
| `framesp` | frame slots beyond the 9-bit offset reach use one SP-relative instruction, not two (ARM64) |

The `boolbranch` pass is new (`extensions/opt`): `while (c)` and `if (c)` on a comparison lowered to a compare, a compare of that with false, and a branch; the pass turns it into one branch with the targets swapped.

**Bit for bit.** Every configuration in the tables gives one hash per filter and quality (all 8 filter and quality pairs, each hash seen in every configuration). `ref_hashes.sh` (4 filters, Quality 0 and 1, scenes 0 and 1, three lanes, f64, and the `filter_lab render` WAV hashes at two settings) is identical before and after, on x64 and on aarch64 under QEMU. With the options off, the emitted code of `hello.ember` and `self_hosted/parse.ember` has the same size in every function as a build of the commit before this work and differs only in the embedded absolute addresses (two different binaries).

**aarch64 instructions a sample under QEMU (cortex-a35), one lane, each option alone against `none`.**

| Option | Howl q0 | Howl q1 | Cascade q0 | Cascade q1 | Prism q0 | Prism q1 | Squelch q0 | Squelch q1 |
|---|---|---|---|---|---|---|---|---|
| none (before) | 6,436 | 18,711 | 8,416 | 22,654 | 7,252 | 19,158 | 10,847 | 27,467 |
| passes | 4,914 | 14,371 | 6,545 | 17,635 | 5,410 | 14,543 | 8,374 | 21,240 |
| regalloc | 6,257 | 18,059 | 8,217 | 21,959 | 7,090 | 18,543 | 10,611 | 26,702 |
| passes, regalloc, inline | 4,849 | 13,266 | 6,473 | 16,500 | 5,378 | 13,495 | 8,305 | 20,106 |
| samples | 6,394 | 18,669 | 8,377 | 22,615 | 7,212 | 19,117 | 10,804 | 27,425 |
| forward | 6,093 | 17,325 | 7,934 | 20,989 | 6,890 | 17,793 | 10,175 | 25,420 |
| operands | 6,218 | 17,425 | 8,146 | 21,272 | 7,002 | 17,857 | 10,590 | 26,105 |
| cmpbr | 5,955 | 16,930 | 7,858 | 20,713 | 6,698 | 17,339 | 10,307 | 25,566 |
| index | 6,157 | 17,774 | 8,068 | 21,565 | 6,975 | 18,216 | 10,343 | 26,087 |
| layout | 6,420 | 18,614 | 8,403 | 22,558 | 7,211 | 19,034 | 10,830 | 27,369 |
| framesp | 5,660 | 16,928 | 7,410 | 20,403 | 6,534 | 17,523 | 9,320 | 24,181 |
| **default (all)** | **3,649** | **9,073** | **4,844** | **11,428** | **4,135** | **9,363** | **6,117** | **13,914** |

The options help each other (a value forwarded in x9 only helps once the operand shuffles are gone), so the alone figures do not add up: all together is 1.7 to 2.1 times fewer instructions at Quality 1 (Howl 2.06x, Cascade 1.98x, Prism 2.05x, Squelch 1.97x) and 1.7 to 1.8x at Quality 0. The C++ floor is 1,357 to 2,134 a sample at Quality 1, so at Quality 1 the Ember path is now 6.5 to 6.9 times the floor, down from 13 to 14 times; the target of 1.6 is not reached (section 10.3).

**x64, ns a sample, one lane, pinned to one core, the host busy (load average 12 to 25 during the runs, so the last digit is noise; best of two).**

| Option | Howl q0 | Howl q1 | Cascade q0 | Cascade q1 | Prism q0 | Prism q1 | Squelch q0 | Squelch q1 |
|---|---|---|---|---|---|---|---|---|
| none (before) | 833 | 2,010 | 1,193 | 2,673 | 995 | 2,100 | 1,782 | 3,747 |
| passes | 665 | 1,621 | 914 | 2,111 | 839 | 1,748 | 1,285 | 2,759 |
| regalloc | 759 | 1,808 | 1,054 | 2,422 | 950 | 1,916 | 1,684 | 3,465 |
| passes, regalloc, inline | 666 | 1,570 | 935 | 2,101 | 704 | 1,616 | 1,252 | 2,872 |
| samples | 757 | 1,922 | 1,096 | 2,600 | 938 | 2,051 | 1,684 | 3,738 |
| cmpbr | 731 | 1,785 | 1,058 | 2,441 | 906 | 1,903 | 1,656 | 3,593 |
| layout | 762 | 1,908 | 1,098 | 2,570 | 932 | 2,040 | 1,706 | 3,747 |
| **default (all)** | **630** | **1,436** | **878** | **1,942** | **792** | **1,566** | **1,301** | **2,782** |

Percent of one core at 48 kHz is ns a sample times 0.048 (Howl Quality 1: 9.6% before, 6.9% after, one lane). The C++ biquad baseline is 2.5 ns. x64 gains less (1.3 to 1.4x at Quality 1) because the x64 emitter keeps the same frame-home design and only rax and xmm0 forward; the floats never get registers.

**Device.** Not measured; the main session runs it (`RUN.txt`). The instruction counts above are a bound on the work, not cycles: the A35 is in-order and a store followed by a load of the same slot stalls, so the frame-home style costs more cycles than instructions on the device.

### 10.2 Controls

- `ctest -R 'vst|filter|emit|thin|jit'`: 25 of 25 pass before and after (`filter_lab_howl`, `cascade`, `prism`, `squelch` included).
- The hand-run `filter_lab` specs under QEMU used the ARM64 build with `EMBER_AUDIO_JIT=default` for the reference renders (the same WAV hashes as before).
- Each ARM64 and x64 option is gated by a flag the wrapper alone sets; carts compile as before.

### 10.3 Left on the table

- **Float registers.** ARM64 and x64 allocate no floats. Every float is stored to its frame home and reloaded (about a third of the remaining instructions). This is the largest item and the one that closes most of the distance to 1.6 times the floor. On x64 there is no callee-saved xmm, so values live across a call must stay in memory; leaf inlined loops can use them.
- **Budget and depth checks** (about 9 and 14 instructions) at every entry and back-edge, not yet removable inside the audio ABI without changing trap behaviour.
- **The half-band loops** (`hb_downsample`, `hb_upsample`: about half of Howl's Quality 1 count) are still 60 or more instructions a tap; loop work (5.5) and the folded half-band (S1) go after them.
- **The libm natives** (`tanh`, `exp`, `log`, `tan`): about 5% of the count, and a bit-for-bit risk, left to S1's own versions in Ember.
- **x64 operands.** The VReg form of an x64 binary operation still pushes and pops.
- **Device cycles**, and a check with the clock locked.

### 10.4 W0, W1, W1b and W2: the emitter, the suite and the filters as wasm (2026-12-22, branch `feat/wasm-backend`)

**What is built.** `src/wasm_writer.hpp` (LEB128, opcodes, sections), `src/thin_emit_wasm.{hpp,cpp}` (the emitter: ThinIR functions to one module), `src/wasm_build.{hpp,cpp}` (source to module: lex, parse, sema, globals, lowering, the audio pass recipe with the inliner, the emitter, the `ember.meta` metadata), `ember_cli emit-wasm`, and `tests/backend_conf/` (the conformance suite, the filter comparison, the AudioWorklet page).

**The tool.** `ember_cli emit-wasm <script.ember> <out.wasm> [--profile script|audio] [--passes default|none|LIST] [--export NAME]... [--print-sites] [--print-imports] [--no-depth-elision] [--max-call-depth N]`. Exit 0 written, 2 usage, 3 a compile error or a refusal (every reason is printed, with the line; no file is written). `audio` is the filter profile: the host block, `ember_block(frames)`, `ember_save`, `ember_load` and the exported addresses of 4.2. `script` exports every function and the budget, depth and stack globals. The default pass list is the wrapper's audio recipe. The module carries a custom section `ember.meta` (profile, the trap record address, the trap sites with reason, function, line, column and whether operands are recorded, the imports, the globals base and size, the `@param` list, a hash of the source).

**What the emitter refuses (IR coverage).** It never approximates: a construct without a wasm form is a refusal naming the op and the line. Supported: every scalar integer and float operation and cast (the saturating float to int forms included), compare, branch and loop (structured control flow from the CFG; an irreducible graph is refused), script calls, the depth and budget checks, bounds checks with their trap sites, global and frame scalars, global arrays, `StoreAddr`, the math and audio natives as inline code or module helpers with the C++ guards copied, and `tan`, `exp` and `log` as imports. Refused, from the 609 scripts of `tests/lang` valid and runtime plus the matrix (default passes; the count is scripts that hit it): by-value aggregates in slots, parameters, arguments and returns (`aggregate_slot` 97, `aggregate_param` 69, `struct_arg` 32, `struct_return` 25, `aggregate_return` 9), try/catch/throw (`TryCatch` 56, `CatchCleanup` 50, `Throw` 25), `CopyBytes` 30, slices (`MakeSlice` 7), strings (`ConstStringRef` 9, `StringDecrypt` 6, and every `string_*` native), `CallIndirect` and `CallTargetGuard` 10, `FMod` 2, the heap natives (`array_*`, `map_*`, `fmt*`), the libm natives other than tan, exp and log (`pow`, `atan`, `asin`, `acos`, `atan2`, `hypot`, `fmod`, `log2`, `log10`, one script each), and scripts that use the tracing GC heap (27, not run at all). 58 scripts are rejected by the runner's front end (they use the coroutine, thread, sync, io and gc natives, or vector overloads, that the runner does not register). Every listed script is in `tests/backend_conf/allowlist_{none,default}.txt` with its reasons; an unlisted refusal fails the suite.

**W0 (the existing backends).** Fixed in `src/thin_interp.cpp`: the missing native shapes (`audio_store_sample`, `audio_store_sample_f64`, `store_f64`, six-integer `audio_add_event`). Fixed in `CMakeLists.txt`: `ext_math.cpp` and `thin_interp.cpp` are built with `-ffp-contract=off`, so `lerp` is not fused on aarch64. The interpreter now runs the four filters (Quality 0 and 1, 4,096 frames, block 512, moving cutoff) with the same output bits as the x64 JIT: 0 of 4,096 samples differ in all 8 cases.

**The conformance suite** (`ctest -R backend_conf`; `tests/backend_conf/run_backend_conf.sh corpus|controls|mutants|filters`). `backend_conf_runner` runs a script's entry points on the ThinIR interpreter and the host JIT and writes the wasm module of the same IR; `run_wasm.cjs` runs the module's cases under node and prints the same line (result bits, or trap reason, line, column and operands, plus the budget units used and a hash of the globals); `run_conf.cjs` compares all of them. The corpus is every `valid_*` and `runtime_*` script of `tests/lang` (606), the semantics matrix (`matrix/float_edges.ember`: min, max, round on NaN, signed zero and ties, f32 division and chains; `matrix/int_edges.ember`: every width of add, sub, mul, neg, shifts, signed and unsigned divide and modulo, casts, saturating float to int, and the traps divide by zero, MIN / -1 at 32 and 64 bits for both `/` and `%`, and bounds) and `synthetic/home_alias.ember` (hand-built IR where a vreg's frame home is also a variable slot).

| Run | Scripts | Compared on every backend | Refused (listed) | Front end (listed) | GC heap (not run) | Mismatches |
|---|---|---|---|---|---|---|
| x64 interpreter + JIT + wasm, passes none | 609 | 266 | 258 | 58 | 27 | 0 |
| x64 interpreter + JIT + wasm, passes default | 609 | 266 | 258 | 58 | 27 | 0 |
| the same plus the aarch64 interpreter and JIT under QEMU (cortex-a35), passes default | 609 | 266 | 258 | 58 | 27 | 0 |
| the same, aarch64 with passes none | 609 | 266 | 258 | 58 | 27 | 0 |

The driver counts cases per backend and fails when a backend that should have run printed no line for a case (a JIT compile failure, a crash, a timeout, an a64 runner that exits non-zero are all failures; the only skip is the one the runner prints itself, `SKIP jit synthetic-ir`). Cases compared, per backend: x64 interpreter 660, x64 JIT 659 (1 skipped by the runner: the hand-built IR case, which the JIT cannot compile), wasm 660, aarch64 interpreter 660, aarch64 JIT 659 (same skip).

Every compared script gives the same lines on the x64 interpreter, the x64 JIT, the ARM64 interpreter, the ARM64 JIT and the wasm module under node. On the scripts the emitter refuses, the interpreter and the JIT disagree in 8 (the memory-quota traps raise `out of memory` on the interpreter and `budget exceeded` on the JIT, one 3 against 6, `valid_fmt` is an interpreter native shape, and one hashes a pointer in a global); they are not wasm matters (they predate this work; they are listed in TODO.md as open W0 items; the driver prints them as notes).

**Controls.** An empty corpus fails. A deliberate one-bit difference put into the JIT's lines, and then into the interpreter's, is reported. A mutant run is expected to fail.

**The 12 mutants** (a second build of the emitter with `-DEMBER_WASM_MUTANTS`, `backend_conf_runner_mut`; each must fail the suite, passes default). Killed by the lang corpus alone at first: 1, 2, 3, 4, 7, 8, 9, 10. Survivors of the corpus, which is why the matrix and the hand-built case exist: 5, 6, 11, 12 (and 2 and 3 had one script each). After adding them every mutant fails:

| # | Fault | Scripts that fail |
|---|---|---|
| 1 | `%` without the MIN / -1 check | 7 |
| 2 | arithmetic shift emitted as logical | 2 |
| 3 | no normalisation after a 32-bit add | 2 |
| 4 | trapping float to int instead of saturating | 8 |
| 5 | `f64.min` for `min_f64` | 1 (`float_edges`) |
| 6 | `f64.nearest` for `round_f64` | 1 (`float_edges`) |
| 7 | `gt_u` for `ge_u` in `BoundsCheck` | 25 |
| 8 | a branch one level too shallow | 24 |
| 9 | budget cost one too small | 265 |
| 10 | trap site takes the previous instruction's line | 36 |
| 11 | a dropped frame-home write-through | 1 (`home_alias`) |
| 12 | f32 division as a multiplication by the reciprocal | 1 (`float_edges`) |

(Mutant 12 was first an f32 operation done in f64 and demoted at the end, which is exactly the f32 result for + - * /; it was an equivalent mutant, so it was replaced by the reciprocal division.)

**W2: the filters as wasm, bit for bit.** `filter_ref` (`tests/backend_conf/filter_ref.cpp`) runs a filter on the native JIT through the wrapper's compile path over a moving-cutoff scene (scene 1: the cutoff changes every block; resonance, drive, mode, character and output move too; Quality flips for a tenth of the run), 96,000 frames, blocks of 128 (what Chromium renders), and records the input, the parameters per block, the output and every call of `tan`, `exp` and `log` (by interposing the three symbols). `filter_wasm.cjs` feeds the same input and parameters to the module under node. First the library calls are replayed from the native record, with a check that every argument is the same bits (proves that everything but the three functions is exact); then `Math.*` is used; then one import at a time.

| Filter, Quality | replayed libm | `Math.*` | only `tan` from `Math` | only `exp` | only `log` | replay divergences |
|---|---|---|---|---|---|---|
| Howl 0 and 1 | 0 of 96,000 differ | 0 | 0 | 0 | 0 | 0 |
| Cascade 0 and 1 | 0 | 0 | 0 | 0 | 0 | 0 |
| Prism 0 and 1 | 0 | 0 | 0 | 0 | 0 | 0 |
| Squelch 0 and 1 | 0 | 0 | 0 | 0 | 0 | 0 |

The largest sample difference against the x64 JIT is 0 for every filter (also with flush-to-zero on and off in the native run, and with the three functions taken from `Math`). No function causes a difference in the output. The libm functions themselves do differ on the arguments the filters use: out of 192,000 `tan` calls `Math.tan` differs from glibc on 407 to 463 (at most 1 ulp), out of 288,750 `exp` calls on 26,025 to 27,209 (at most 1 ulp), out of 750 `log` calls on 0. With `exp` from `Math` the arguments of later `tan` calls differ (6,555 of them), and the f32 output is still identical on this scene: the 1 ulp differences are far below the f32 rounding. They are not a guarantee, so S1 still replaces the three with Ember code. A control (a different filter's output as the reference) differs in every sample.

**State and f64.** `filter_ref --cont 12800` saves the state of the native plan with `save_state` after the 96,000 frames, loads those bytes into a fresh native plan with `load_state` and records that plan's next 12,800 frames. `filter_wasm.cjs --state` runs `ember_save` after the replayed run, compares the 8,240 bytes with the native bytes, loads the native bytes into a fresh instance with `ember_load` and compares the continuation: 0 of 8,240 bytes and 0 of 12,800 samples differ for all four filters (Quality 1; the Quality 0 run is in the suite too). A control that skips `ember_load` makes 3,616 of 12,800 samples differ. `--f64` runs `process_f64` natively and `ember_block64` in the module over 48,000 frames: 0 of 48,000 samples differ for all four. This test found a real defect: the first host block gave `save_state` an 8,192-byte scratch and the filters save 8,240, so `audio_state_buffer` returned 0 and the state was silently dropped; the scratch is now 64 KiB (the native wrapper gives 1 MiB). The exported `ember_scratch` and `ember_scratch_cap` give the address and size.

**The AudioWorklet test.** `tests/backend_conf/worklet/` (`ember_worklet.js`, the processor; `worklet_test.html`, the page; `worklet_render.cjs`, the driver): headless Chromium 135 renders the module in an `OfflineAudioContext` through an `AudioWorkletNode` (the module compiled inside the worklet, `Math` for the three imports, one 128-frame quantum a call) and the driver compares the f32 output with the native reference. All four filters, Quality 0 and 1, native flush on and off: 96,000 of 96,000 samples identical, 16 of 16. After the merge with the final Prism the worklet run is not bit for bit any more for Prism: 110 of 96,000 samples (Quality 1) differ, by at most 1.9e-9 in absolute value (1 to 5 f32 steps at amplitudes under 0.05), because the worklet's `Math.tan`, `exp` and `log` differ from glibc's in the last bit of a double on some arguments (the risk named in the libm paragraph above). `filter_wasm.cjs --check` with `Math` under node reproduces exactly the same 110 samples and names `tan` (99) and `exp` (104) as the sources, so the cause is the libm and not the worklet. The worklet comparison therefore accepts a difference of up to 6e-8 for Prism only (half a step at full scale, `--max-abs`; Howl, Cascade and Squelch stay bit for bit); the bit-for-bit comparison of the module itself is `filter_wasm.cjs`, which replays the native libm results, and passes for all four filters. S1 (own tan, exp and log in Ember) removes the difference. Chromium here is not Firefox: Firefox is untested.

**Speed (ns a sample, one lane, scene 1, blocks of 512, pinned to one core of a host with load average 20 to 25, best of three; Quality 0 / Quality 1).**

| Filter | wasm under node 22 (V8) | x64 JIT, default options | ThinIR interpreter |
|---|---|---|---|
| Howl | 218 / 527 | 784 / 1,606 | 95,800 / 110,500 |
| Cascade | 263 / 644 | 900 / 1,952 | 75,900 / 151,400 |
| Prism | 251 / 551 | 789 / 1,542 | 62,800 / 114,200 |
| Squelch | 311 / 731 | 1,315 / 2,646 | 108,800 / 150,000 |

The interpreter column is the mean over 3,584 frames after the first block. The wasm is 2.8 to 4.2 times faster than the x64 JIT (V8 keeps the floats in registers, which the ThinIR emitters do not), and the interpreter is 57 to 122 times slower than the JIT, which is why filters on the interpreter are not an option. In a worklet at 48 kHz a lane costs about 2.5 to 3.5 percent of one core at Quality 1 on this host, against the 25 percent target on the device; the device is the A35 and is still not measured here.

**Measured on the ANS13 (Cortex-A35, 1.296 GHz, performance governor, 2026-12-22; a work folder outside the repository).** Percent of one core at 48 kHz, `filter_bench --dir scripts`, before the audio-path speed-ups and after. The audio path is 1.8 times faster at Quality 0 and 2.0 to 2.2 times at Quality 1. The C++ biquad baseline is 0.11 percent. The target of three lanes under 25 percent of a core is not reached: three lanes at Quality 1 are still 165 to 270 percent (before the speed-ups the figures were 3 to 5 times above the plan's 40 to 115 percent estimate for three lanes).

| Filter | Q0 1 lane before / after | Q0 3 lanes before / after | Q1 1 lane before / after | Q1 3 lanes before / after |
|---|---|---|---|---|
| Howl | 43 / 23 | 132 / 71 | 120 / 54 | 360 / 165 |
| Prism (after column: the version before the baf7f18e rewrite) | 46 / 25 | 141 / 78 | 116 / 55 | 357 / 166 |
| Cascade | 56 / 32 | 171 / 97 | 146 / 70 | 439 / 216 |
| Squelch | 75 / 42 | 226 / 128 | 184 / 90 | 550 / 270 |

**What the numbers do not cover (plain list).** The conformance run is on one host and one node (22.16); the aarch64 side runs under QEMU, not on the device. The 27 GC-heap and the 58 front-end scripts are never executed on any backend here. The a64 run covers both pass settings, the mutants the default one. The mutants 5, 6, 11 and 12 each die to one purpose-written case (11 without the JIT, since the case is hand-built IR); mutant 12 was redefined (above). The interpreter column of the speed table is one run per filter over 7 blocks of a compressed scene, on a host at load 20 or more; read it as about 60 to 150 times slower than the JIT, not as a ratio to quote. The audio profile imports `tan`, `exp` and `log`; the plan's final form (4.4) refuses them once S1 gives the filters their own versions. A host-wide `pkill -f qemu-aarch64` was run once while a run of my own was cancelled; it may have killed another session's QEMU job.

**Still open from this stage.** Load-time emission in the web module (D1's second route; J0 and J1). The wasm scripts in the suite do not yet cover the aggregates, slices, strings and try/catch (listed above), and the module has no `memory.grow` or bulk growth. The worklet is a test page, not the packaged console worklet (W3). Firefox is untested. The emitter is recursive in the structured-control-flow builder (1,804 blocks is the deepest case in the suite); a 5,000-block function should be checked before carts use it.

## 11. Risks

| Risk | Answer |
|---|---|
| Three lanes at Quality 1 miss the target | Expected (5.1). Quality is chosen per lane from the measured table |
| The ARM64 tier has a register bug that sounds almost right | Bit-exact comparison against three other backends, and the whole language suite on the tier |
| Control-rate smoothing is audible | The lab's `zipper` and `glide` gate it. The grid drops from 16 to 8 samples if needed |
| Safari behaves differently | Untested here. A check on a real Safari is part of W3's "done when" if one is available; otherwise it is reported as untested |
| The 8 MB synchronous compile limit | Filters are far below it. Carts compile asynchronously |
| Another branch changes the filters while this one compiles them | The generated-file test fails until it is regenerated |
| Audio and video share the ANS13's cores | N5 measures with a cart running, not in isolation |

## 12. W-RUN-1: the carts compiled in the browser (detailed plan, 2026-12-22, branch `feat/carts-wasm`)

This section replaces the outline in section 6. The user, 2026-12-22: "What can we do to optimize our web runtime?", and
to the plan whose first step this is: "Hell yes." J0 is done (12.1). Nothing else here is built.

**In short.** A cart starts on the interpreter, as today. The console then turns the ThinIR it already has into one
WebAssembly module that shares the console's memory, and switches to it between two ticks. A throwaway version of this
ran 27 carts with the same frames and units as the interpreter. The four that were timed with care ran 9 to 65 times faster.

### 12.1 J0: measured

The emitter was extended in a scratch copy and linked into the real console module (Appendix B). Node 22, 1,800 ticks
after a 300-tick warm-up, four cores, load average 29, best of three runs, ms per tick:

| Cart | Interpreter p50 / p99 | WebAssembly p50 / p99 | Faster (p50) | Native x64 JIT p50 / p99 |
|---|---|---|---|---|
| Ridge Run | 4.04 / 12.2 | 0.062 / 0.26 | 65x | 0.057 / 0.074 |
| Mosskeep | 2.76 / 9.9 | 0.146 / 1.26 | 19x | 0.083 / 0.102 |
| Steamworks | 2.15 / 4.4 | 0.048 / 0.10 | 45x | 0.037 / 0.042 |
| Cairnlight (`spec/block-game-full`, one run, 900 ticks) | 6.16 / 27.8 | 0.717 / 1.11 | 9x | not measured |

- **The p99 of a busy host is mostly the host.** At load 50 the WebAssembly p50 stayed at 0.05 to 0.16 ms, while its
  p99 rose to between 0.5 and 12 ms, most likely because the process lost its core. `web_perf.cjs` on a quiet machine decides.
- **Cairnlight gains least,** most likely because its time is already C++ (the `vox_*` drawing). W-RUN-2 is its next step.
- **In real browsers,** median of 50-tick batches, ms per tick, interpreter then WebAssembly:

| Cart | Chromium 135 | Firefox 128 |
|---|---|---|
| Ridge Run | 5.92, 0.106 | 5.88, 0.080 |
| Mosskeep | 3.73, 0.164 | 2.90, 0.200 |
| Steamworks | 2.83, 0.050 | 2.26, 0.060 |

**The results are equal, not close:**

| Check | Runs | Differences |
|---|---|---|
| Frame hash, units, setup units, trap line, audio count: 27 carts, 900 ticks | 27 | 0 |
| Also light plane, display block, audio records, saves, log and trap text: 25 carts, 400 ticks, budgets 2,000,000 / 60,000 / 20,000 / 7,001 / 1,500 and depth limits 256 / 6 / 3 | 175 pairs, 85,570 trapped ticks over both back ends | 0 with depth checks kept; see 12.6 |
| The back end changed at tick 300, and chosen at random every tick: 6 carts, 700 ticks | 12 | 0 |
| Final frame and units against the native JIT, tick 1,800: 3 carts | 3 | 0 |

**What a native call costs** (a loop of 100,000 calls of `color`, loop cost removed):

| Route | ns per call | Ridge Run p50 |
|---|---|---|
| Import of the console's own function, `wasmTable.get(i)` | 2.9 | 0.062 ms |
| `call_indirect` through the shared table | 3.5 | 0.073 ms |
| Import of a JavaScript closure around it | 24.4 | 0.099 ms |

**What it costs to make a module:** 2 KB to 440 KB of code. The browser's compile call takes 1 to 21 ms. The emitter takes
3 to 20 ms, but 50 to 100 ms for the first cart after a start on this loaded host, probably because V8 is then compiling
the emitter itself. Loading most carts already takes 100 to 500 ms here, all of it front end. The console module grows by at most 9%
(118 KB gzipped, scratch code included).

**The one bad surprise: the first compiled tick took 2 to 48 ms** (six carts, two runs). V8 compiles each function when it
is first called. With the warm-up of 12.8 that tick took 0.1 to 0.24 ms in five of the six. Mosskeep's took 12 ms, at load
60 where gaps of that size are common, so the cause is not proven; J1c checks it on a quiet machine.

**Decision: go.** J1 follows, in the stages of 12.13.

### 12.2 Decisions

| # | Decision | Why |
|---|---|---|
| C1 | Natives are function imports taken from the console's table (`wasmTable.get(fn_ptr)`). The cart module does **not** import the table | As fast as `call_indirect`. The signature is checked when the module is linked. A faulty cart module can then call only the natives the cart names |
| C2 | One static `context_t` for compiled calls. Its address is a constant in the module, and the budget stays in it | Natives charge it there. A copy in a wasm global was no faster and has to be synchronised around every native |
| C3 | Frame slots become locals one by one. Only aggregates go to memory | Today one aggregate moves the whole frame there (12.4) |
| C4 | A string literal is used where it lies, unless the function may write through a byte slice | No copy for nearly every literal; the rule is in 12.4 |
| C5 | No optimiser passes on carts | The browser's compiler does that work, and units are defined on the lowered IR |
| C6 | The whole cart is compiled, or none of it | A call tree never mixes back ends |
| C7 | Emit, compile and warm up in slices between frames; switch at a tick boundary | 12.8 |
| C8 | The emitter's own-memory mode does not change by one byte | The filters and the conformance suite depend on it |

### 12.3 What the emitter refuses today, and what each becomes

**The census.** ThinIR of 28 carts: the 16 bundled, the 3 market carts, 6 drafts (Ember Pinball, Glasskey Hall, Lantern
Wall, Ridge Run, Romi's Castle, Spire Flight), Cairnlight (two versions) and `voxel.ember` of `feat/gpu-shaders`. The
table counts out of 28. **Every cart is refused today.** None has an indirect call, a lambda, try/catch or a GC
operation. None of the 27 that were run has a recursive call (`voxel.ember` was only counted).

| Refused today | Carts | Becomes |
|---|---|---|
| A slice in a frame slot (`LoadFrame`, `StoreFrame`) | all | Two i64 locals, pointer and length |
| A slice parameter or argument | 22 | Two i64 parameters |
| `MakeSlice` of a global | 12 | Two constants |
| `MakeSlice` of a local array | 21 | The array's address in the shadow frame, and the length |
| `StringDecrypt` | all | The literal's address and length (12.4) |
| `StoreFrame` into a local aggregate, `IndexAddr` on a local array | 22, 21 | Exact-width store, or address arithmetic, in the shadow frame |
| Struct result through a hidden pointer | Mosskeep, voxel | The hidden pointer is the first parameter, i64 |
| Struct passed by value | voxel | The caller passes the address of its bytes; the callee copies them into its own frame at entry, as the interpreter does |
| `CopyBytes`, all directions between frame, global and pointer | Mosskeep, voxel | `memory.copy`, which allows overlap as `memmove` does |
| Console natives | all | Function imports (12.5) |

- **Floats.** Only `voxel.ember` uses them. The operations are in the emitter and the suite; floats inside local
  structs are new.
- **Also added, though no cart uses them,** because the language corpus does and carts may tomorrow: `ConstStringRef`,
  `FieldAddr`, `StructLitInit`, `ArrayLitInit`, slices inside aggregates and behind pointers, slice globals (the stored
  pointer is relative to the globals block), slice results (two results), `FMod` (an import of the C `fmod`, so the bits
  are the interpreter's).
- **Still refused, by name and line:** `CallCrossModule`, lambdas, try/catch, GC (and `CallIndirect`/`CallTargetGuard` in the self-contained module; the imported-memory module takes calls through `&f` handles, see 12.x below)
  operations, `IntOverflowCheck`, encrypted literals. Such a cart stays on the interpreter and says why.

### 12.4 Frames, strings and globals

**Frames.**
- `ThinFramePlan` gains `agg_exts`: offset and size of every aggregate local. `alloc_local` in `src/thin_lower.cpp`
  fills it, since only the lowering knows the sizes. It is not serialised.
- A slot inside one of those ranges is memory. Any other slot is a local. Overlapping slots outside them are a refusal.
- Only ranges that are used get space, 16-byte aligned, with 8 spare bytes because the interpreter reads and writes 8
  bytes at a slot. Functions with none have no shadow frame. Cart frames reach 12,144 bytes today, nearly all of it
  scalars.
- The shadow frame is zeroed at entry, as the interpreter's is. Leaving that out made no clear difference in time.
- A pass that grows the frame clears `agg_exts`. The emitter then uses the whole-frame rule it has now.

**The shadow stack** is a block the console allocates per module and frees with it. With no recursion its size is the
worst path of the call graph. A module that keeps its depth checks needs the largest frame times the depth limit, and the console
retries at 4 MiB and refuses above (the emitter checks this since 2026-12-22). The console also refuses any cart whose call graph
recurses (`refuse_recursion`): it stays on the interpreter. The prologue check stays.

**Strings.**
- The console compiles with string key 0, so the bytes already lie in `ThinFunction::rodata`, which lives as long as the
  module. The slice points there.
- Ember lets a script write through a `u8[]`. So a function **may write** when it stores through a byte pointer that
  came from a slice, or passes a byte slice to a function that may write. In those functions the literal is copied into
  the frame each time, as the JIT does. That is 5 to 45 functions in the carts that have any.
- **Natives count too:** `vox_pack` and `vox_unpack` take a `u8[]` buffer. `NativeSig` gains `slice_readonly`, false
  unless the registration says so, so a new native is safe by default. Passing a byte slice to a native without the mark
  counts as a write. The probe did not have this rule.

**Globals** are at `ctx.globals_base`, already an address in the shared memory, so each access is a constant address.
`ec_reset`, hot-swap migration and the interpreter keep working on the same bytes.

**Memory growth** needs nothing: the module imports the `WebAssembly.Memory` object, and a grown memory stays the same
object.

### 12.5 Natives

- `NativeSig::fn_ptr` is the function's index in the console's table. The loader passes `wasmTable.get(index)`. No
  JavaScript runs in a call, and no BigInt is made.
- **Shapes in use** (I is i64, P is an i32 pointer, F is f32, V is nothing):

| Shape | Examples |
|---|---|
| `() -> I`, `() -> V` | `frame`, `palreset` |
| `I -> I`, `I -> V` | `btn`, `color` |
| `II -> I`, `II -> V` | `pget`, `cursor` |
| `III -> I`, `III -> V` | `lb_draw_name`, `pset` |
| `IIII -> I`, `IIII -> V` | `vox_set` (Cairnlight), `rect` |
| `PI -> I`, `PI -> V` | `text`, `trace` |
| `PII -> I` | `sprite` |
| `() -> F`, `F -> F`, `FF -> F`, `FFF -> F` | `sin` and the shader helpers (`voxel.ember`) |

- **The rule, not the list, is what is implemented:** the type is built from the `NativeSig`, with a slice as P and I. A
  new native needs no emitter change. A wrong signature fails at link time and the cart stays on the interpreter.
- The integer and float helpers (`abs_i64`, `min_i64`, `clamp_i64`, `sqrt` and so on) stay inline code.
- Library functions (`sin`, `pow`) are imported from the console, not from `Math`. They are the functions the
  interpreter calls, so the bits agree.

### 12.6 Budget, depth and traps

- **Budget:** the same `BudgetCheck` costs, against `context_t::budget_remaining`.
- **After every console native:** if the budget is 0 or less, trap with the interpreter's text, `budget exceeded (work
  charged by native 'rect')`. A pending trap also sets the budget to 0, so this one check delivers both. C++ then
  prefers the pending reason, as `effective_trap` does now.
- **Depth:** the interpreter reads the limit at run time, and `ec_set_limits` can change it after a load. The emitter
  has a constant, which is wrong here. So:
  - Without recursion the checks are dropped, and the module records the smallest limit at which none could fire. If
    the current limit is below it, that call runs on the interpreter. The probe lacked this and did differ at limits 6
    and 3; with the checks kept it was equal at every limit.
  - With recursion the checks stay and read `max_call_depth` from the context.
- **A trap** writes the site number and two operands to a fixed record and executes `unreachable`. The site table stays
  in C++.
- **Entry:** C++ calls one JavaScript function, which calls the module's `run<slot>` inside `try/catch` and returns 0 or 1.
  `run<slot>` takes and returns nothing; an `@entry` result goes to the record.
- **The C++ stack** needs no repair: natives have returned before a cart can trap, and none calls back into a script. The
  trampoline still saves and restores the pointer, for an engine-level error inside a native.
- **The engine's own stack:** a `RangeError`, or a trap with no site, is reported as a stack overflow. No cart recurses.
  The console does not compile a recursive cart at all (found 2026-12-22: frame slots are wasm locals, so a recursive function of 64 locals overran the engine stack at about 250 frames, and the limit moves with the engine's tiering); a measured rule is the way back in.

### 12.7 The interfaces

| Where | What |
|---|---|
| `WasmEmitOptions` | `Memory::Imported`, with the addresses of the context, the trap record and the shadow stack, and the entry slots |
| `console/core/console_wasm.{hpp,cpp}` | The web counterpart of `console_jit.*`: `wasm_build`, `wasm_call`, the state machine, the JavaScript glue as `EM_JS` |
| `Module` in `console_runtime.cpp` | Owns the compiled module, as it owns `jit` |
| `run_slot` | A third back end beside the JIT and the interpreter |
| `ec_set_backend`, `ec_backend_reason` | Exported on the web as well. The core's default stays the interpreter |
| `ec_wasm_step(max_ms) -> int` | One slice of work. Returns the state: 0 none, 1 working, 2 ready, 3 refused |
| `ec_stat(16)` | 3 for WebAssembly |

The page tests for each new export before it calls it, as it does for `_ec_tick_ex`, because a cached older module may
be loaded.

### 12.8 Compiling in the background

1. **Load.** `ec_load` does what it does today, and the cart runs on the interpreter at once.
2. **Wait** until the source has been unchanged for 30 ticks, so typing in the IDE does not compile every edit.
3. **Emit,** a few functions per slice, after a frame has been shown. The emitter already works function by function; its
   state is kept between slices. One slice for all would be a visible hitch on the first cart (12.1).
4. **Compile** with `WebAssembly.compile`, off the main thread where the browser does that. Then instantiate.
5. **Warm up,** a few functions per frame, at most 2 ms. The module exports `warm(k)`, which calls function k with the
   budget at 0. The browser compiles the function, and the function traps at its entry check before it does anything.
   - All 1,203 functions of the six carts tried did exactly that, and the run after it stayed equal.
   - The emitter proves it for each function: no call and no store to a global or a pointer before the first check. A
     function that fails the test is left out of the warm-up.
   - Cost: 8 ms in all for Steamworks' 153 functions.
6. **Switch.** The step runs between ticks, so the next tick is on the new module.

**A result that arrives late is dropped:** each build belongs to one `Module`, and a load or hot swap in between makes it
stale. A reset does not, because the module and its addresses stay the same (so `build_id`, which a reset raises, is not the
mark to use).

**A tick that was going to trap** traps at the same place on either side of the switch. A trapped cart is not switched
until it is resumed.

### 12.9 Hot swap, reset and unloading

- **Hot swap** makes a new `Module` with new addresses, so its code is emitted again. The new source runs on the
  interpreter until then. Migration copies globals as it does now.
- **`ec_reset`** restores the globals in place and keeps the compiled module.
- **Unloading** drops the JavaScript reference and frees the shadow stack in `~Module`. The browser frees the code. A
  test loads 300 carts in a row and checks that the live count returns to one.
- **The IDE's checker** is a second console instance (`loadChecker` in `app.js`). It never sets the back end, so it never
  compiles.

### 12.10 Browsers, fallbacks and the content security policy

| Case | What happens |
|---|---|
| The page runs the main console module | Cart modules use only sign extension, saturating conversion and bulk memory, which by the published feature tables are older than the exception support that module already needs. No other check is made |
| Compile or link fails for any reason | The cart stays on the interpreter. `ec_backend_reason()` holds the browser's message, and the log shows it once |
| The wasm2js page | Keeps the interpreter for good. The glue is compiled out |
| Safari | **Not tested.** If it fails, the row above applies |

**Policy.** The site sends no content security policy today (`_headers` in `tools/build_pages_site.sh` has none). Tested
in Chromium 135 and Firefox 128: with a `script-src` that lacks `'wasm-unsafe-eval'`, the console itself does not start; with
it, carts compile too. So this step asks for no new permission. J1d says so in the README, for sites that embed the console.

### 12.11 Safety

- **What a cart module can reach:** the console's linear memory, and the natives its source names. It cannot reach other
  console functions (C1), the page or the network. An emitter bug could corrupt the console, the cart's saves included.
- **Which carts are compiled:**

| Origin | Back end |
|---|---|
| Bundled carts, official Market carts (signed) | WebAssembly |
| The user's own carts in the IDE | WebAssembly |
| Community Market carts, share links, imported files, remixes of either | Interpreter until J1f |

- The rule matches the native one (`console/native/pocket_backend.cpp`), and an origin that cannot be read counts as
  community. The page passes it by `ec_set_backend` before each load. "Save as my cart" keeps the origin mark, so saving a
  shared cart does not lift the rule.
- **A kill switch:** `?backend=interp`, and a preference in the settings.

### 12.12 Tests and controls

- **`tests/backend_conf`** runs its corpus in both memory modes. The imported mode uses a small host in `run_wasm.cjs` with
  its own memory, context and natives. The allowlist shrinks, and the floor of compared scripts rises with it.
- **`console/tests/cart_wasm_test.cjs`** (new, in the web gate) is the probe's deep comparison: every bundled cart, the
  budgets and depth limits of 12.1, a switch at a fixed tick and at random ticks. It compares frame, light plane, display
  block, audio records, saves, log, trap text and units.
- **`tools/perf/cart_cmp.sh -w`** drives a node runner that prints `console_run`'s summary line, so the interpreter, the
  JIT and WebAssembly are compared in one table. `console_run` counts ticks from 1, so an input entry at 0 is ignored.
- **Fixtures** for what no cart does: each trap in a call, a loop and after a native; recursion to the limit; a write into
  a literal; overlapping `CopyBytes`; a struct changed by its callee; two local arrays side by side; a native that raises
  a pending trap; memory growth in the middle of a tick.
- **The fallback** is tested by making the compile, the link and the emitter fail in turn.
- **Browsers:** the same test in headless Chromium and Firefox, skipped where they are not installed.

**Mutants.** Each must fail the suite, in the named place:

| # | Fault | Caught by |
|---|---|---|
| 13 | No budget check after a native | low-budget carts |
| 14 | A fixed depth limit | depth limits 6 and 3 |
| 15 | A literal used in place in a function that writes | the literal fixture |
| 16 | `slice_readonly` ignored | a native that writes its buffer |
| 17 | Two aggregates overlap by 8 bytes | the array fixture |
| 18 | The shadow stack not restored on return | a call in a loop |
| 19 | The frame not zeroed | **nothing, and it cannot be**: the lowering initialises every local, so no script reads a frame before it writes it, and the native JIT, which does not zero its stack, agrees with the interpreter. The fill stays as a defence; the suite lists 19 as not observable (12.15) |
| 20 | A by-value struct not copied | the struct fixture |
| 21 | A slice's length taken from its neighbour | slice fixtures |
| 22 | Two natives of one shape swapped | cart frames |

**Controls:** a cart whose hash is changed by one bit must be reported, and a run in which no cart was compiled must fail.
That second one matters most: every check passes if everything quietly falls back to the interpreter.

### 12.13 Stages

| Stage | Work | Done when |
|---|---|---|
| **J0** | Measure three carts | Done, 12.1 |
| **J1a** | `agg_exts`, slots one by one, slices, strings, struct values in the emitter; `slice_readonly` | The corpus passes in both memory modes. The modules of the four filters are unchanged byte for byte. Mutants 15 to 21 fail. **Done 2026-12-22, 12.15** |
| **J1b** | Imported memory, native imports, run-time depth limit, `console_wasm.*`, `run_slot`, a synchronous build for tests | `cart_wasm_test.cjs` passes on every bundled cart. Mutants 13, 14 and 22 fail **Done 2026-12-22, see 12.16.** |
| **J1c** | `ec_wasm_step`: slices, the late-result rule, warm-up, unloading | The switch tests pass. The first compiled tick is under 1 ms on a quiet machine. 300 loads leave one live module **Done 2026-12-22, see 12.16.** |
| **J1d** | The page: origin rule, reason in the log, settings, kill switch; both web modules rebuilt | The full web gate passes, and the browser test in Chromium and Firefox **Done 2026-12-22, see 12.16.** |
| **J1e** | Measure with `web_perf.cjs`, on a phone too if one is available. Set `kBrowserNsPerUnit` and its copy in `editor.js`. Update the guide and the README | The ROADMAP table has the new column **Done 2026-12-22, see 12.16.** |
| **J1f** | The differential fuzzer (GA-COMP-06): generated carts, interpreter against WebAssembly against the x64 JIT | A clean run of at least 100,000 programs, and every mutant found by it or listed as out of its reach. Then community carts are compiled |

- **J1a and J1b touch `src/`.** Each ends with both web modules rebuilt and re-stamped.
- **`web_perf.cjs` needs one change:** it ticks without ever yielding, so a background compile would never finish and it
  would go on measuring the interpreter. It must call `ec_wasm_step` until ready, and print `ec_stat(16)` in each row.
- **The browser's cost per unit is no longer one number.** It was 22 ns on the interpreter. Compiled, it was 0.2 ns for
  Ridge Run, 0.4 for Mosskeep, 0.8 for Steamworks and 1.3 for Cairnlight, because drawing is undercharged. J1e sets it from
  the worst cart, and keeps 22 for a cart that is on the interpreter.
- **Ridge Run, Mosskeep and Steamworks in `web_perf.cjs` are the measure of success.** The aim is a p50 under 0.25 ms and
  a p99 under 2 ms on a quiet desktop.

### 12.14 Risks

| Risk | Answer |
|---|---|
| A cart is wrong in a place no test plays | The random back end at every tick, low budgets, then the fuzzer. The kill switch |
| Phones compile slowly | Nothing waits for the compile. The cart runs as it does today until it is ready |
| The warm-up steals frames | 2 ms a frame, after the frame is shown; measured on a phone in J1e |
| Other branches add natives or operations (`spec/block-game-full`, `feat/gpu-shaders`) | Natives need no emitter change (12.5). A new operation is a named refusal, and the cart stays on the interpreter. Bundled carts may not be refused: that fails the test |
| `agg_exts` misses an aggregate | An address taken outside a range is a refusal, never a guess |
| W-RUN-4 wants to keep compiled carts between visits | These modules contain addresses of one session. That step must import them as constants instead. It gains little on its own: most of a load is the front end, not the emitter (12.1) |
| The emitter's control-flow builder is recursive | The largest cart function has 279 blocks; the suite passes 1,804. Above 2,000 blocks the cart is refused |

### 12.15 J1a: built (2026-12-22, branch `feat/carts-wasm`)

The emitter half of W-RUN-1. Nothing runs in a browser yet: that is J1b. Three commits: the emitter, the suite, the census.

**What was built**
- `WasmEmitOptions::Memory::Imported` (`src/thin_emit_wasm.*`). Every address is an option: the budget, the depth limit, the trap record,
  the shadow stack, the globals; with `embed_data` the module carries the globals image and the string literals as data segments, so a host
  that is not the console (the test host) can run it. The self-contained mode is untouched: the 1,226 modules of the corpus (both pass
  settings) and the four filters hash the same before and after.
- `ThinFramePlan::agg_exts`, filled by `alloc_local` in `thin_lower.cpp`, not serialised. Only used aggregates get shadow-frame space
  (16-byte aligned, 8 spare bytes). An access outside every extent is a named refusal (`range`), never a guess.
- Slices in slots, parameters, arguments, results, aggregates, behind pointers and in globals (the global's stored pointer is relative to
  the globals block, as the interpreter's). `MakeSlice`, `StringDecrypt`, `ConstStringRef`, `CopyBytes` in every direction, a struct result
  through the hidden pointer, a struct by value (the callee copies it), `IndexAddr` and `FieldAddr` on locals, `StructLitInit`,
  `ArrayLitInit`, floats in local structs, `FMod` (the import `ember.$fmod`, C's `fmod`).
- Natives: `ember.<name>` imports, typed from the `NativeSig` (a slice is a pointer and a length, so the shapes of 12.5 need no list), and
  after each one that may spend budget a check of the counter, with the interpreter's text. `NativeSig::slice_readonly` (default false).
- Literals: used where they lie unless the function may write through a pointer: it stores through one (`StoreAddr`, `StoreFrame` with a
  pointer, `CopyBytes` into one), passes a byte slice to a native not marked `slice_readonly`, or passes one to a function that may
  write. This is wider than the probe's rule and copies in 15 to 156 functions per cart; the copy is one `memory.copy`.
- Depth: without recursion no check, and the module records `min_call_depth`, the smallest limit at which that is right (the console runs a
  call below it on the interpreter: J1b). With recursion the checks read the limit from memory.

**What compiles.** All 16 bundled carts (Blaze Maze, Cinder Run, Ember Pinball, Ember Pong, Hello, Homefire, Iron Crater, Last Ember,
Launcher, Mosskeep, Ridge Run, Steamworks, Sunward, Tidewatch, Updraft, Warmlings), the 3 market carts (Ember Spark, Glacier Slide, Star
Hopper) and the 6 drafts in `ANS13_tools/drafts` (Ember Pinball, Glasskey Hall, Lantern Wall, Ridge Run, Romi's Castle, Spire Flight):
25 of 25, each accepted by node's V8 (`tools/perf/test_cart_wasm_check.sh`). Sizes 4.8 KB (Hello) to 572 KB (Homefire), 4 to 453
functions, 16 to 48 imports; every one without depth checks (minimum limit 5 to 21).

**What is refused, and why** (each a named refusal that leaves the cart on the interpreter and says so):
`CallCrossModule`, lambdas, `Throw`, and in a program that throws `TryCatch`, `CatchCleanup`, `CatchEntry` (since 2027-01 a program in which nothing
can throw has them compiled, see "Handlers that are never used" below), `GcDerefCheck`,
`IntOverflowCheck` (`--debug` arithmetic), an encrypted literal (`str_key`), `FieldAddr` with a frame home (`field_addr_home`; the lowering
only makes it for lambdas), a struct parameter of array type, overlapping or mixed-class slots, a call path that needs more shadow stack than
the host gave. No bundled cart, market cart or draft meets any of them. Not run here: Cairnlight (`spec/block-game-full`) and
`voxel.ember` (`feat/gpu-shaders`), which need natives of those branches; their shapes are covered by fixtures (IIII to I, structs by value,
floats in structs) and `vox_pack` and `vox_unpack` must be registered without `slice_readonly` (they write their buffer).

**Handlers that are never used** (2027-01). A block with `defer` that calls a function has a try handler around it (GA-LANG-01: the deferred line runs also
when the function throws), so such a program was refused although it never threw. `plan_handlers` looks at the blocks of every function that can run when
nothing throws (what the terminators reach; the landing of a handler is not among them). When none of them has a `Throw`, there never is a first throw: the
handlers, a written `try` too, become nothing. What is left is their number: every back end traps above `MAX_CATCH_DEPTH` (256) open ones. Without recursion the
most that can be open is worked out from the calls, and no code is made; above 256, or with recursion, the module counts them in a fourth wasm global, set back to 0
when a call comes from the host (call depth 0), and keeps its depth checks. A module that has no handler is the same to the last byte. Mutants: 24 (one more
allowed), 25 (never given back), 26 (not set back for the next call from the host; seen by Ember Window's tests, the conformance suite makes an instance for each case).

**A variable without a start** (2027-01). `let x: f32;`, and `resize()` of a bounded list of floats, write a whole-number 0 into the slot of a float; that was
"overlapping frame slots". A vreg that is only ever the constant 0 now fits the class of whatever slot it is written to (`find_zeros`).

**Tests**
- `run_backend_conf.sh corpus`: self-contained, passes none and default, 268 scripts compared, as before; imported, 385 of 617 compared
  (floor 350, own allowlists `allowlist_imported_*.txt`); the 7 scripts of `tests/backend_conf/imported/` (45 cases: native shapes, slices,
  literals, aggregates, traps and the budget with frames, shadow-stack give-back, hand-built IR); the matrix at a call-depth limit of 6.
  One script is listed as `compiled:globals-hold-addresses`: a slice inside a global struct is stored as an absolute address, so the
  globals hash differs by design (its result and units still compare).
- Controls: an empty corpus fails; a perturbed result on the JIT, the interpreter, the module and the imported module is reported; a run
  below its floor fails.
- Mutants: 13 (no budget check after a native), 14 (a baked depth limit), 15 (literal used in place), 16 (`slice_readonly` ignored), 17
  (two aggregates overlap by 8 bytes), 18 (shadow stack not given back), 20 (a struct by value not copied), 21 (a slice's length from the
  wrong vreg) and 22 (two natives of one shape swapped) are killed, with 1 to 12 run on the imported module as well. **19 is not
  observable** (12.12).
- `ctest -R console_cart_wasm_check`: the census above, native, from `console_run --wasm-check [--wasm-out FILE]`.

**Not done here.** Running a cart's module against the interpreter (frames, audio, saves, trap text) needs the console as host:
`cart_wasm_test.cjs`, J1b. The module's bytes contain host addresses (literals), so they differ between runs; only the embedded-data form
is byte-stable.

### 12.16 J1b to J1e: built (2026-12-22, branch `feat/carts-wasm`)

The console half of W-RUN-1. The page starts a cart on the interpreter, compiles it in the background and switches at a tick
boundary. J1b to J1d are done and J1e is measured; J1f (the fuzzer) is not started, so community carts stay on the interpreter.

**What a player gets.** A bundled, official Market or own cart starts on the interpreter as before. After 30 ticks the module
emits the cart as WebAssembly (one slice of 3 to 16 ms, after a frame is on screen), hands it to the browser's compiler (off the
main thread), links it, warms it up in slices of at most 2 ms, and switches at the next tick. The meter next to the status shows
`interpreter`, `interpreter, compiling` or `WebAssembly`, and the log has one line, `backend: compiled to WebAssembly`, with the
sizes and times (or `staying on the interpreter` and the reason). The Interpreter box in the toolbar, or `?backend=interp`, turns
it off at once (the next tick). Ridge Run: 4.5 ms p50 and 15.5 p99 a tick before (7.1 and 14.5 in the baseline of 12.15), 0.07 and 0.10 ms after.

**Where the code is**
- `console/core/console_wasm.{hpp,cpp}`: `WasmCart` and the JavaScript glue (`EM_JS`: compile, poll, instantiate, warm, call,
  free; ASCII only). One `WasmCart` per `Module` owns the static `context_t` (the budget and the depth limit live there, at
  addresses baked into the module), the trap record and the 1 MiB shadow stack (4 MiB when the emitter asks for more). The
  glue keeps one entry per build in `Module.ecw[id]`; freeing the cart deletes it, so a compile that finishes after a hot swap
  or a load finds nothing and is dropped. The pure-JavaScript module compiles all of it out (`EMBER_CONSOLE_NO_WASM_CARTS`);
  its `ec_wasm_step` returns 0.
- `run_slot` (`console_runtime.cpp`) has a third branch: the compiled module is used when the module is ready, the page asked for
  it (`ec_set_backend(0)`, read at every call) and, for a module without depth checks, the depth limit is at least
  `min_call_depth`; otherwise that call runs on the interpreter. Each call prepares the static context as a fresh one
  (`reset_for_call`, the budget, the limit, a new store quota), runs the cart's function by its export name, and on a trap
  reads the site from the trap record (reason, text, line and column from the emitter's site table; an engine trap is
  `illegal instruction`, a `RangeError` is a stack overflow). The JavaScript call puts `ember_sp` and `ember_depth` back after
  every trap, since a trap is a bare `unreachable`.
- `ec_wasm_step(max_ms)` (state machine in `console_runtime.cpp`): none, waiting for 30 ticks, compiling, warming, ready,
  refused; `max_ms < 0` builds everything at once (tests). A trapped cart is not switched until it is resumed. A refusal
  (the emitter, the browser's compile or the link) is logged once with its reason in `ec_backend_reason()`.
  `ec_wasm_stat(0..7)` gives the state, the bytes, the emit and compile microseconds, whether depth checks were dropped,
  `min_call_depth`, the function count and the number of live compiled carts. `ec_stat(16)` is 3 for WebAssembly.
  `ec_set_backend` and `ec_backend_reason` are now exported on the web.
- The emitter returns, outside the module's bytes (the filters' modules and the corpus hashes are unchanged), the parameter
  types of every function and whether a call with the work counter at 0 can only trap at its entry check
  (`WasmEmitResult::fn_param_types`, `fn_warm_safe`). The warm-up calls only those, with zero arguments.
- Every console native that takes a `u8[]` is registered `slice_readonly` (they only read a name, a text or sprite pixels), so a
  string literal is used where it lies. A native that writes through a slice, such as `vox_pack` of another branch, must clear it.
- `web/console/app.js`: `compiledOrigin` (bundled and official Market carts, and the visitor's own carts made by New or Copy;
  not a shared link, an imported file, a remix or a community Market cart; an origin that cannot be read counts as community),
  `applyBackend` before every load, `compileStep` after every frame, the Interpreter box (a stored preference), `?backend=interp`,
  the backend name in the meter, and the compiled rate in the meter's p99 estimate (`kBrowserCompiledNsPerUnit` 1.3 ns a unit
  beside the interpreter's 22; `editor.js` has the copy, `ide_logic_test.cjs` keeps them equal). The checker instance never
  sets the back end, so it never compiles.

**Decisions made on the way**
- The emit is one slice, not several: measured 3 to 16 ms for the largest carts on a loaded host (Homefire 12.7, Ridge Run
  6.6 to 16 on a first run). A resumable emitter would be a large change for a hitch of one frame, once per load; not done.
- No `run<slot>` wrappers or `warm` export: the module exports every function by name (as the emitter always did) and the host
  calls the entry points directly. The module's bytes did not change.
- Natives are `wasmTable.get(index)` imports built from a name-to-index list the host passes at link time.
- The origin rule treats a copy as the visitor's own. A copy of a community cart is not told apart from one of a bundled cart
  in the registry; Save as my cart from a shared link records `link`, so that stays on the interpreter.

**Tests**
- `console/tests/cart_wasm_test.cjs` (in the web gate, `check_console_web.sh` `wave2_cart_wasm`, and ctest `console_cart_wasm`):
  two instances of the module, one on the interpreter, one compiled, the same seed and inputs. After every tick it compares the
  result, framebuffer, display block, light plane, audio records, saves, log, diagnostics, stats (units, trap line) and, after a
  trap, the resume. Every bundled cart, the 3 Market carts and a recursive fixture, under the default limits, tick budgets of
  60,000, 20,000, 7,001 and 1,500 and call-depth limits of 6 and 3 (a trap nearly every tick, resumed each time); then a
  switch at a fixed tick, a random back end at every tick, a hot swap, a reset, a cold reload, the background build with a
  yield between slices, a trapped cart that must wait for its resume, a compile result that arrives after a hot swap (dropped,
  nothing left behind), the three fallbacks (an emitter refusal on a try/catch cart, an injected compile failure, an injected
  link failure; the reason is logged and the frames stay equal), 300 loads (one live compiled cart, no memory growth), and the
  controls: a one-bit change is reported, equal runs are accepted, a module asked for the interpreter is not counted as
  compiled, a cart that falls back fails. `--drafts DIR` adds the drafts; `--quick` is a third of the work; `--mutant N` asks
  a module built with `EMBER_WASM_MUTANTS` for a deliberate fault.
- Mutants 13 (no budget check after a native), 22 (two natives of one shape swapped), 14 (a fixed depth limit; killed by the
  recursive fixture at limit 3, because no cart recurses) and a host fault, 101 (ignoring `min_call_depth`; killed at limit 3),
  all fail the suite. The unmutated mutant build passes.
- `console/tests/cart_wasm_browser.cjs`: the real page in Chromium 135 and Firefox 128 (skips where they are not installed). It
  shows `WebAssembly` in the meter and the log line for a bundled cart, the interpreter with `?backend=interp`, and the
  interpreter with the stored setting. By hand: it is not in CMake, because editing `CMakeLists.txt` moves the module stamps.

**Origin rule (what the browser test and a review found).** `compiledOrigin` in `app.js` is the only gate. Two holes were closed during J1e:
a cart made with New from "a copy of the cart on screen" was recorded as `copy` even when the cart on screen was a shared preview or a
community cart (now `remix` unless the cart on screen itself compiles), and Replace (with an import or a shared cart) kept the old registry
entry's `new` (now `import`, through `my_carts.js setFrom`). What is still compiled that did not come from us: a New cart the visitor pastes code into
by hand (it is theirs; the code is the same as typing it) and an entry the registry could not read (a missing or odd `from` is read as `new`
for a recovered cart). `cart_wasm_browser.cjs` has the `#share=` preview case (a control run with the rule off fails it) and the `#js` case;
the Copy and Replace paths have no UI test beyond `my_carts_test.cjs` for `setFrom`.

**Results**

*Before and after (milliseconds a tick, node 22, `web_perf.cjs`, 900 ticks after the switch, interleaved, best p50 of 3 runs and the
lowest p99 of 3).* The load average was 17 to 23 on 16 threads, so the p99 of the faster columns is mostly the machine. "Before" is the
module built from 70c4ecf8 (before J1a); "interpreter now" is the new module with the back end forced to the interpreter (the two agree
within noise, so the new code costs nothing when it is off). Every bundled cart and the three Market carts:

| Cart | Before p50/p99 | Interpreter now p50/p99 | Compiled p50/p99 | p50 speedup | Units a tick | Emit / compile ms | Module KB | ns a unit compiled |
|---|---|---|---|---|---|---|---|---|
| blaze_maze | 0.700/0.836 | 0.716/0.851 | 0.087/0.093 | 8x | 98736 | 6.7/8.9 | 151 | 0.9 |
| cinder_run | 1.652/1.891 | 1.645/2.003 | 0.037/0.058 | 45x | 112940 | 3.5/6.7 | 228 | 0.3 |
| ember_pinball | 0.561/0.766 | 0.565/0.796 | 0.036/0.042 | 16x | 113662 | 3.3/3.2 | 252 | 0.3 |
| ember_pong | 0.203/0.295 | 0.203/0.329 | 0.021/0.023 | 10x | 33918 | 2.4/1.1 | 174 | 0.6 |
| glasskey_hall | 0.195/0.275 | 0.196/0.249 | 0.029/0.051 | 7x | 18464 | 2.6/1.1 | 163 | 1.6 |
| hello | 0.008/0.010 | 0.008/0.010 | 0.003/0.004 | 3x | 1879 | 0.1/0.1 | 4 | 1.6 |
| homefire | 0.269/0.453 | 0.269/0.469 | 0.039/0.047 | 7x | 18953 | 7.9/1.8 | 542 | 2.1 |
| iron_crater | 0.651/0.878 | 0.650/0.782 | 0.045/0.049 | 14x | 81161 | 2.7/2.9 | 204 | 0.6 |
| lantern_wall | 1.048/1.207 | 1.033/1.188 | 0.154/0.179 | 7x | 88551 | 4.3/1.1 | 283 | 1.7 |
| last_ember | 0.159/0.205 | 0.159/0.203 | 0.014/0.018 | 11x | 52230 | 2.0/0.9 | 150 | 0.3 |
| launcher | 0.149/0.158 | 0.148/0.155 | 0.036/0.040 | 4x | 14086 | 1.2/0.7 | 87 | 2.6 |
| mosskeep | 1.661/1.993 | 1.658/1.958 | 0.175/0.186 | 9x | 388687 | 5.0/0.6 | 386 | 0.5 |
| ridge_run | 1.850/2.453 | 1.852/2.503 | 0.047/0.060 | 39x | 286094 | 4.4/9.8 | 336 | 0.2 |
| spire_flight | 0.441/0.505 | 0.439/0.501 | 0.021/0.030 | 21x | 64742 | 3.6/1.1 | 261 | 0.3 |
| steamworks | 1.245/1.389 | 1.249/1.391 | 0.031/0.039 | 40x | 63614 | 3.5/5.6 | 255 | 0.5 |
| sunward | 0.502/0.523 | 0.504/0.524 | 0.123/0.134 | 4x | 54659 | 3.8/1.4 | 296 | 2.3 |
| tidewatch | 0.714/1.055 | 0.698/1.018 | 0.046/0.051 | 16x | 78983 | 3.5/0.6 | 273 | 0.6 |
| updraft | 0.404/0.595 | 0.405/0.582 | 0.168/0.179 | 2x | 43549 | 2.5/2.4 | 183 | 3.9 |
| warmlings | 0.447/0.480 | 0.449/0.582 | 0.040/0.048 | 11x | 33836 | 5.7/3.6 | 378 | 1.2 |

The first run (load 26 to 30) gave the same p50s within 30 percent and p99s of 2 to 4 ms on the compiled column for some carts (Cinder Run
4.1, Blaze Maze 4.1, Tidewatch 3.8): those are the host's other jobs, not the carts; the tick of the same carts in the quieter run is 0.1 or less.
Before this work Ridge Run was 4.5 p50 and 15.5 p99 on this machine at load 26 (7.1 and 14.5 in the baseline of 12.15), Steamworks 2.3 and 6.6,
Iron Crater 1.2 and 9.2, Mosskeep 3.1 and 12.9. The compiled cost is 0.2 to 0.7 ns a unit (Ridge Run 0.25, Mosskeep 0.4, Steamworks 0.7); the
meter assumes 1.3 (Cairnlight's, the worst measured), so it over-reports.

*Switch.* A cart switches at tick 35 to 65 (30 ticks of settling, then the build); with a 2 ms slice and a yield between steps the
switch lands within a second of load. Emit (one slice) is 0.1 to 31 ms for the bundled carts across the runs (Blaze Maze 19 to 31, Homefire 12 to 28, Mosskeep 10 to 17; most are
3 to 15) and browser compile is 0.2 to 49 ms off the main thread. The first compiled tick is 0.01 to 0.25 ms in the quieter run (V8 compiled
every warm-safe function during the warm-up); in the loaded run two carts had a first tick of 4.1 and 4.2 ms (Cinder Run, Mosskeep), the only ones above 0.3.
In Chromium 135 headless, on an ad hoc page that loads the committed module and posts its timings (five carts only: Ridge Run, Mosskeep,
Steamworks, Iron Crater, Cinder Run), the compiled median is 0.072, 0.096, 0.052, 0.060 and 0.054 ms against 3.07, 2.33, 3.61 (loaded), 1.90 and
4.33 on the interpreter, with the switch at tick 35 to 46, and the compiled run's frames, units and saves equal the interpreter's tick by tick
in all five (the page compares `ec_stat(1)` and `ec_stat(3)` after every 50 ticks: a coarse check; the exact one is `cart_wasm_test.cjs` in node). The worst main-thread stall was the first
build in a fresh page: 115 ms (Ridge Run, in an earlier run where it came first) and 23 ms (Mosskeep, first, in the rerun); the builds
after the first in a page were 7 to 14 ms. The page's own log line for Ridge Run in another run said 22.2 ms. So the emit costs one
dropped frame to a few at the switch, once per load, in Chromium; this is the first thing to slice if it shows on a phone. Firefox 128 ran Mosskeep at 0.19 ms (real page,
`cart_wasm_browser.cjs` checks the meter and log only).

*Parity.* `cart_wasm_test.cjs` on the final committed module: every one of the 16 bundled, 3 Market and (with `--drafts`) 6 draft carts
and the recursive fixture, in each limit set, equal tick by tick (frames, units, traps, saves, audio, log, diagnostics), 20,197 trapped ticks
resumed in the full run, 25 of 25 compiled and none refused. The long run (`--drafts` and `--ticks 3000` on the final module, 16 bundled + 3 Market + 6 drafts + the fixture): 182 runs, 20,741 trapped ticks resumed, 26 compiled, 0 refused, PASS.
(`web_perf`-style tick-by-tick equality of a switch at an arbitrary tick, a hot swap and a reload is in the same suite.)

*Module size.* The wasm module grew from 4,432,035 to 4,786,856 bytes (plus 354,821, 8 percent: the emitter, its tables and the
glue). The wasm2js module went from 6,408,897 to 6,339,054 (minus 69,843): the glue is compiled out and `console_device.cpp` registers
its natives out of line. A first build that inlined that registration per native had been 105,891 bytes larger.

*Gate.* The full web gate (`tools/check_console_web.sh` as a scratch copy) exited 0 with no `::error` line on abcb39fb, the commit that rebuilt the modules. After it: the docs, the README and the guide page (with `ide_docs_data.js`), `cart_wasm_test.cjs --ticks`, and the origin fix in `app.js`, `my_carts.js` and the browser test. The tests that read those files were rerun by hand and pass (the static page checks, `my_carts_test`, `ide_logic_test`, the docs, saves, audio, market, pad, stick, embed and shell tests); the full gate was not run a second time.

**Not done**
- The Cairnlight natives (`vox_*`, on `spec/block-game-full`) are not run or registered (the voxel example of this tree is, see 12.17). `vox_pack` and `vox_unpack` write through their
  slices: when those branches land, register them without `slice_readonly` and add their carts to `cart_wasm_test.cjs`.
- The emitter is not sliced (a hitch of up to 30 ms once per cart load, 115 ms seen once in a cold browser profile).
- J1f, the differential fuzzer, and with it any community cart on the compiled path.
- The Chromium page run covers five carts (the others only in node); the compile of a Cairnlight-sized cart in a browser was not timed.
- Safari, a phone and the ANS13's browser were not tested; the 1.3 ns a unit in the meter is the Cairnlight probe's, not remeasured.
- `cart_wasm_browser.cjs` is not a ctest (editing `CMakeLists.txt` moves the stamps; add it with the next rebuild).
- The timings above are from a loaded host; a phone's p99 and the warm-up cost there are unmeasured.


### 12.17 W-RUN-1 meets the train (2026-12-23, branch `feat/carts-wasm`)

`feat/carts-wasm` merged `train/2026-12-23` (GPU shaders, per-game palettes, sticks, three new games, two audio plugins) and was
re-proved. Conflicts were in `CMakeLists.txt` (the union of both `EC_EXPORTS` lists and both source lists), `console_runtime.cpp`,
`sema.hpp` (`NativeSig` keeps `slice_readonly` and `weak`), `check_console_web.sh` (the waves of both sides plus `wave2_cart_wasm`),
`editor.js` and the generated files, which were rebuilt.

**What is new for compiled carts, and what was found**
- **Natives.** `palette`, `palette_fade` (a `u8[]` they only read), `palette_set`, `palette_ui` and `stick` are ordinary natives: the
  emitter imports them from the `NativeSig` like the rest, and `finish_reg` marks the slice ones `slice_readonly`. The shader natives
  (`__shade`, `__shade_rect`, `__px_x`, `__sin` and the rest of `register_shader_natives`) take scalars only. No native of the console
  writes through a slice, so no mark had to be cleared (the voxel carts here use `wget`, `wset`, `wbox`; the `vox_*` natives of
  `feat/block-game` are still not in this tree).
- **`NativeSig::weak`** is a sema rule (a script function of the same name in the caller's namespace wins over the native). It is
  settled before the ThinIR exists, so the emitter only sees a call to a function or to a native; no emitter change was needed, and
  every bundled cart, Market cart, draft and example match.
- **Shader carts compile and match; they stay on the compiled path.** A cart with `@shader` functions has a generated driver per
  shader (`ember_shader_driver_N`). On a host without a GPU the CPU picture calls the driver per pixel through `run_slot`, which takes
  the compiled branch when the module is ready; the driver is a function of the module like any other and is exported by name.
  The globals a shader reads are in `gb_store`, which is also the memory the compiled code's globals address (the module's baked
  addresses), so the snapshot taken at the `shade` call (`n_shade`) and the live arrays (`ec_shader_array_data`) read what the
  compiled cart wrote. On a GPU host the shader runs on the GPU, from the `ec_shade_*` calls; those too come from `gb_store`.
  Measured (node, `shtime`-style probe, 4 ticks, CPU path): Cave 1796 ms a tick interpreted and 91 ms compiled, Plasma 82 and 14, the
  pictures of every tick equal (FNV of the 23,040 bytes). `cart_wasm_test.cjs` now also runs `console/examples/shaders/*.ember` and
  `console/examples/voxel.ember` (kind `example`, default limits only, 24 ticks, since a CPU-resolved tick costs 0.1 to 2 s) and, for each,
  a second run with `ec_shade_host(1)` (the cart draws no shader pixels, the calls are handed over): per tick a digest of every
  call's rectangle, camera, light, palette words, uniform words, picture snapshots and the live bytes of each array a shader reads,
  compared between the two back ends (160 ticks, 40 in `--quick`). The run fails if the cart makes no `shade` call. One note: the
  voxel cart's `blocks` shader is too heavy for the CPU and "stops on the CPU at pixel 0,0" on both back ends alike (colour 0), so
  the CPU picture of that cart is equal but empty; the GPU view is what carries the check for it.
- **The three new games** (Glasskey Hall, Lantern Wall, Spire Flight) and the reworked Ember Pinball compile (163 to 283 KB, none refused)
  and match the interpreter in every limit set.
- **Security as reviewed.** `app.js` has one `ec_load` and `applyBackend` runs before it; `compiledOrigin` is unchanged by the merge.
  Shared, imported, remixed and community carts stay on the interpreter.
- **My carts of unknown origin.** A registry entry with no or an unknown `from`, a recovered cart and a trash entry without its
  registry line were read as `new` (own, so compiled); they are now `import` (interpreter). `my_carts_test.cjs` follows.
- **The meter's rate.** Measured on the full set, compiled, p50 over units: 0.2 to 3.9 ns a unit. The large carts are 0.2 to 1.0; the small ones are higher
  (Updraft 3.9, Launcher 2.6, Sunward 2.3, Homefire 2.1, Lantern Wall 1.7, Glasskey Hall 1.6, Hello 1.6, Warmlings 1.2), where the fixed cost of a tick
  dominates a few thousand units. The 1.3 ns of `kBrowserCompiledNsPerUnit` is a fair figure for the large carts and under-reports
  the small ones, by at most 0.15 ms a tick. Not changed: the constant is in `ember_console.hpp` (a module input), so a change waits for the next
  rebuild; a TODO item records it.

**Before and after** (milliseconds a tick, node 22, `tools/perf/web_perf.cjs` with `CARTS=all` (the 19 bundled carts), 900 ticks measured, three runs in a row
at a load average of 5 on 16 threads, `MODULE_FILE` for the first; an earlier set of runs at load 4 to 17 gave the same p50s, with 3 to 5 ms p99s on three interpreter rows from the machine's other jobs, so it was repeated). "Before" is the module of `train/2026-12-23` (interpreter
only); "interpreter now" is this module with `BACKEND=interp` (equal within noise: the compiled path costs nothing when off);
"compiled" lets the cart switch as the page does. Units differ a little between the columns because the compiled run is measured
later in the cart's life (the carts are not periodic), not because the code differs: `cart_wasm_test.cjs` compares them tick by tick.

| Cart | Before p50/p99 | Interpreter now p50/p99 | Compiled p50/p99 | p50 speedup | Units a tick | Emit / compile ms | Module KB |
|---|---|---|---|---|---|---|---|
| blaze_maze | 0.709/0.832 | 0.711/0.828 | 0.080/0.094 | 9x | 99011 | 10.3/41.5 | 151 |
| cinder_run | 1.658/1.851 | 1.642/1.835 | 0.060/0.208 | 28x | 112901 | 7.7/11.2 | 228 |
| ember_pinball | 0.564/0.760 | 0.565/0.770 | 0.050/0.808 | 11x | 113667 | 9.5/5.7 | 252 |
| ember_pong | 0.202/0.292 | 0.204/0.294 | 0.031/0.040 | 7x | 33918 | 6.1/3.6 | 174 |
| glasskey_hall | 0.196/0.248 | 0.197/0.248 | 0.041/0.084 | 5x | 18475 | 5.6/2.3 | 163 |
| hello | 0.008/0.010 | 0.008/0.010 | 0.007/0.008 | 1x | 1879 | 0.2/0.3 | 4 |
| homefire | 0.266/0.444 | 0.273/0.468 | 0.045/0.065 | 6x | 18954 | 14.6/3.5 | 542 |
| iron_crater | 0.656/0.777 | 0.650/0.776 | 0.068/0.082 | 10x | 81163 | 4.2/5.2 | 204 |
| lantern_wall | 1.043/1.180 | 1.049/1.180 | 0.121/0.759 | 9x | 88443 | 7.0/1.9 | 283 |
| last_ember | 0.160/0.203 | 0.160/0.207 | 0.018/0.029 | 9x | 52230 | 3.1/1.8 | 150 |
| launcher | 0.150/0.163 | 0.149/0.156 | 0.043/0.060 | 3x | 14086 | 1.9/4.7 | 87 |
| mosskeep | 1.670/1.973 | 1.650/1.955 | 0.149/1.082 | 11x | 388594 | 10.1/1.7 | 386 |
| ridge_run | 1.838/2.427 | 1.842/2.486 | 0.072/0.392 | 26x | 286337 | 7.6/20.2 | 336 |
| spire_flight | 0.441/0.505 | 0.442/0.505 | 0.030/0.573 | 15x | 65790 | 11.9/11.8 | 261 |
| steamworks | 1.246/1.380 | 1.256/1.394 | 0.047/0.500 | 27x | 63667 | 6.3/9.9 | 255 |
| sunward | 0.505/0.529 | 0.493/0.510 | 0.098/0.124 | 5x | 54662 | 8.4/7.5 | 296 |
| tidewatch | 0.707/1.032 | 0.990/3.692 | 0.042/0.054 | 17x | 78908 | 5.4/11.9 | 273 |
| updraft | 0.402/0.576 | 0.538/4.786 | 0.123/0.162 | 3x | 43575 | 4.4/3.7 | 183 |
| warmlings | 0.450/0.521 | 0.713/4.835 | 0.046/0.057 | 10x | 33841 | 16.9/9.8 | 378 |

**Results of the tests** (this branch, after the merge of the train's head 70a6dd40)
- `cart_wasm_test.cjs --drafts ANS13_tools/drafts`, full: PASS, 244 runs, 25,999 trapped ticks resumed, 37 compiled and 3 refused
  (the recursive fixtures), the background build, the random switching and the GPU view of the examples included, and three new fixtures for the weak
  natives (a cart's own global `stick` and `palette*`, a namespaced `Foo::stick` next to the native, bare calls inside a namespace): all compile and match.
  (The first full run of this list, before the fixtures, passed too: 223 runs, 34 compiled.)
- `cart_wasm_browser.cjs . chromium`: PASS.
- `console_abi_test.cjs` with the golden file on `ember_console.js` and `ember_console_js.js`: PASS, 183 checks, 0 failed each.
- Native Release build with `-DEMBER_BUILD_LINUX_CONSOLE=ON`, `ctest -j6`: 535 of 539 passed. The four: `filter_lab_howl`, `filter_lab_cascade` and
  `filter_lab_prism` timed out at 300 s on a host at load 30 (the console job of CI excludes the three) and passed alone after the build was brought up to the train's head (90, 87 and 179 s);
  `backend_conf_corpus` failed on 3 scripts timing out under that load and passes alone (48 s). `ctest -L backend_conf` on its own: 4 of 4 passed (corpus, controls, mutants, filters), 645 s of CPU.
- `console_cart_wasm_check` (the census, native): passed; `web_shader`, `pocket_shader_e2e`, `console_headless` and `console_headless_jit`: passed.
- The web gate (`tools/check_console_web.sh` as a scratch copy, once, on 53f304d4 after the merge of the train's head): rc 0, no `::error` line. The gate ran before the three weak-native fixtures were added to `cart_wasm_test.cjs` (a test-only change, run in full on its own, above); the native ctest ran before the merge of the train's head (one cast in `ext_audio.cpp`), and its three `filter_lab` tests were rerun after. Waves of `cart_wasm_test` 193 s,
  `docs_insert_fuzz_test` 1177 s, `ide_logic_test` 391 s, `scoreboards_test` 317 s; about 60 minutes in all at a load of 20 to 30.


## Appendix A. How the measurements were made

Scratch only; nothing was committed. Host: 16 threads, load average 6 to 11, so host times are indicative. Instruction
counts do not depend on load.

- **Builds:** Release, native and with `console/linux/toolchain-aarch64-rk3326.cmake`, each in a fresh directory.
- **JIT cost (1.2, 1.3):** a probe follows `EmberModule::compileSource`, with options for passes, inlining and register
  allocation. Instructions were counted with `qemu-aarch64` 9.2.3 and its `libinsn` plugin at 10 and 30 blocks of 512,
  and subtracted. The input generator and hash cost 21 of the instructions a sample and are not removed.
- **Pipelines:** "standard" is `constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,sccp,spill_elim,peephole,cse,gvn`.
  The last row is `inline,ssa,constprop,forward,copyprop,instcombine,cse,gvn,licm,lsr,bounds-elim,dce,dse,simplifycfg,spill_elim,peephole`.
- **C++ floor:** a script rewrote each `.ember` file as C++ line by line, with the natives inlined. FNV hashes of the f32
  output were compared.
- **ThinIR operations:** a copy of `thin_interp.cpp` with counters and the missing native shape.
- **Script changes (5.6):** edits to the C++ translation. They measure cost only. Their output hashes were equal to the
  originals, but with still parameters, so that says nothing about how a sweep sounds.
- **Library comparison (1.4):** the same generator built for each target; `GLIBC_TUNABLES` turned FMA off.
- **IR shape (1.6):** `--wrap` on `lower_function` in `ember_cli` and `console_run`.
- **Browsers (1.5):** a page served from localhost and opened from `file://`, results posted to a local server.

## Appendix B. How the cart measurements were made

Scratch only; nothing was committed. Host: 16 threads, load average 25 to 60, so times are indicative and the p99 most of
all. Frame hashes and units do not depend on load.

- **Build:** a copy of this branch at be3c2b84 with a load-time mode in the emitter and a hook in `run_slot`, built with
  `tools/build_console_web.sh --no-test`. Cairnlight ran in the same change applied to bcf95fab, and the `voxel.ember`
  census in the same change applied to 11674240.
- **Timing table:** `ec_tick` with `web_perf.cjs`'s input, pinned to four cores. The native column is `console_run --backend
  jit --timing` with the same input. Saves were cleared before each run; without that Ridge Run differs from run to run,
  because it saves.
- **Census:** a dump of the lowered ThinIR in `compile_inner`, run by `console_run`. It counts instructions in the code, not
  executions.
- **Browsers:** a page served from localhost that posts its results back, with and without a policy header.
- **Not measured:** Safari, any phone, the ANS13's browser, a quiet machine.

### 12.x Calls through function handles (`&f`), imported-memory module

A `CallIndirect` is compiled as a range check on the handle and a `br_table` with one arm per function of the module that has the call
site's shape (the same parameter words, the same result shape, not a lambda body: the interpreter's `call_words_match` rule); each arm is
an ordinary call. A handle that picks no arm traps `BadCallTarget`. `CallTargetGuard` emits nothing (the arms are the allowlist). The call
graph used for the depth rule and the recursion refusal gets an edge to every arm, so a cart that calls through handles stays on the
compiled back end unless the arms form a cycle. The self-contained module still refuses `CallIndirect` (and every struct by value; its
corpus entries are in `allowlist_{none,default}.txt`). Fixture: `tests/backend_conf/imported/handles.ember`.
