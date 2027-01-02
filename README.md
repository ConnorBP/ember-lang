# ember

![calcifer in a prism](./img/calcifer_prism.png)

**A native-JIT embedded scripting language.** Ember compiles scripts to
native machine code (x86-64 on Windows/MinGW and Linux SysV, AArch64 on macOS
Apple Silicon and Linux ARM64), or runs via the ThinIR interpreter
(`EMBER_WASM_INTERP`) or AOT WebAssembly emitter (`ember emit-wasm`) — no
bytecode VM on native hosts. A hot loop runs as real native instructions,
posting **6-7x faster than AngelScript's bytecode interpreter** on compute-heavy
workloads (`fib`, `tight_loop`, `nested_calls`) and **within 1.04x of g++-O2**
on integer division. Around that core it ships a sandbox (per-frame instruction
budget, stack-depth guard, bounds checks, recoverable traps — when the host
installs a trap stub and checkpoint, as `ember_cli` does, a fault unwinds to
your host instead of killing the process; see `docs/spec/SAFETY_AND_SANDBOX.md`
§2 for the host checklist), **hot-reload** of live modules with stable
dispatch slots, **`.em` module bundling** (v4 signed native-code bundles, v5
IR-on-disk, and v6 keyed dispatch), a **VST3 audio plugin wrapper** (write VST
plugins fully in ember with hot-reload DSP), the **Ember Pocket retro game
console** (`EP-16` / `EP-16+`), and a Rust-like syntax built for game-engine /
modding embedding.

On Win64, the **default codegen path is the baseline x86-64 tree-walker** —
passing `--passes` selects the ThinIR backend + optimization/obfuscation passes.
On **Linux x86-64 SysV, macOS ARM64, and Linux ARM64**, **ThinIR is forced on**
(`--passes` still selects which IR passes run). Linear-scan register allocation
runs on both Win64/SysV x86-64 and ARM64 (`x20..x24` catch-safe, `x25..x28`
leaf-only).

**30 registered IR pass names (29 unique classes: 23 opt + 7 obf):**
- Optimization (23 names / 22 classes): `constprop`, `dce`, `cse`, `gvn`,
  `licm`, `lsr`, `forward`, `copyprop`, `instcombine`, `dse`, `simplifycfg`,
  `bounds-elim`, `sccp`, `unroll`, `spill_elim`, `peephole`, `branch_folding`,
  `boolbranch`, `tailcall`, `tco`, `ssa`/`mem2reg` (Cytron-style SSA/phi
  promotion aliases), `inline`
- Obfuscation (7 names): `subst` (MBA), `mba_expand`, `const_encode`,
  `opaque_pred`, `deadcode`, `str_encrypt`, `block_split`

Project version in `CMakeLists.txt`: **1.0.0** (Ember Pocket runtime **1.3.0**).

## What it looks like

A modular damage calculator that exercises type inference, enums, structs,
for-each over slices, pattern matching, operator overloads, and native calls —
with comments marking where ember's unique properties show:

```rs
// Enums are C-style named constants. The untyped form (`enum E { ... }`)
// has i32 variants auto-incrementing from 0; an explicit `= N` sets the next
// base. The typed form `enum E : T` (e.g. `enum Color : i32`) makes the enum
// name a real type backed by T — see the Language spec below. This example
// uses the untyped form; `E::A` rewrites to an i64 literal at sema time.
enum Damage { Physical, Fire = 10, Ice, Lightning }

// Structs are value types with Ember's tight-packed layout (no C++ alignment).
// Passed by value: ≤8 bytes → one register; >8 bytes → hidden pointer (Win64 ABI).
struct Enemy {
    hp: i64;
    weakness: i64;   // holds a Damage enum value (untyped i32 → i64)
    name: string;     // opaque host handle — string is an extension type
}

// Type inference: `let x = expr` infers x's type from the initializer.
// No need to write `let x: i64 = 0` — ember infers it.
fn compute_damage(base: i64, type: i64) -> i64 {
    // match: pattern matching with no-fallthrough arms (unlike switch).
    // Each arm is a separate branch — no `break` needed.
    // `_` is the wildcard/default arm.
    match (type) {
        Damage::Physical => { return base; },
        Damage::Fire     => { return base * 2; },
        _                => { return base; },
    }
    return 0;
}

// Operator overloads: `string + string` concatenates (registered by the
// string extension via BindingBuilder::add_overload). The `+` here is
// a real native call, not syntax sugar.
fn label(e: Enemy) -> string {
    return e.name + string_from_i64(e.hp);
}

fn main() -> i64 {
    // Array literal — a fixed-size i64[3] allocated on the frame.
    let hps: i64[3] = [100, 200, 50];

    // View: `arr[..]` creates a slice {ptr, len} pointing at the array's
    // backing storage. No copy — the slice is a two-word {pointer, length}.
    let slice: i64[] = hps[..];

    // for-each: iterates a slice, binding each element to `hp`.
    // Desugars to a while loop with index + bounds check.
    // The element type is inferred from the slice's element type.
    let mut total: i64 = 0;
    for (hp in slice) {
        // `as` is the explicit cast operator. Implicit narrowing is rejected
        // by sema (i64 → i32 requires `as i32`; `let y: i8 = x_i64` is an error).
        let d: i64 = compute_damage(hp as i64, Damage::Fire);
        total = total + d;
    }

    // String construction via the string extension's native functions.
    let goblin: Enemy = Enemy { hp: 150, weakness: Damage::Fire, name: string_from_i64(0) };
    let tagged: string = label(goblin);  // operator overload: string + string
    let len: i64 = string_length(tagged); // opaque handle → i64

    // The i64 return becomes the process exit code. The source `run`/`pipe`
    // paths mask the i64 with `& 0x7fffffff` (clearing bit 31) first, then the
    // OS truncates to 8 bits (>255 wraps); `--load-em` uses `int(result)` (no
    // 31-bit mask). Either way the observable exit code is the low byte.
    return total + len;
}
```

**What this example shows:**
- **Type inference** (`let total = 0`, `let d = compute_damage(...)`) — no redundant type annotations
- **Enums** — untyped (`enum E { ... }`, i32 variants) + typed (`enum E : T`); auto-increment + explicit values (`Damage::Fire = 10`, `Damage::Ice = 11`); variant values may be a `constexpr fn` call
- **Structs** as value types with field access (`e.hp`, `e.name`)
- **for-each** over a slice (`for (hp in slice)`) — no manual index loop
- **match** with no-fallthrough arms + wildcard (`_ => default`)
- **Operator overloads** (`string + string` → concatenation via a registered native)
- **Explicit casts** (`hp as i64`) — no implicit narrowing
- **Opaque host handles** (`string` — an i64 backed by a host-side `std::string`)
- **Slice views** (`arr[..]` — zero-copy {ptr, len} pair)
- **Native calls** (`string_from_i64`, `string_length`, `sqrt` — registered via `BindingBuilder`)

All of this compiles to native machine code (x86-64 on Windows, AArch64 on
macOS Apple Silicon) at runtime — no interpreter, no bytecode.

## Platforms

ember ships **five compiler backends**:

- **x86-64 / Win64** (MinGW g++ + Ninja) — tree-walker codegen (`codegen.cpp`)
  and ThinIR backend (`emit_x64`), with linear-scan register allocation.
- **x86-64 / Linux SysV** (GCC/Clang + Ninja) — ThinIR-only (`emit_x64`,
  `sysv_x64_classify.cpp`); the tree-walker is disabled here.
- **AArch64 / AAPCS64** (macOS Apple Silicon & Linux ARM64) — ThinIR-only
  (`emit_arm64`, `aapcs64_classify.cpp`), with ARM64 linear-scan regalloc
  (`x20..x24` catch-safe, `x25..x28` leaf-only). W^X JIT via `MAP_JIT` on
  macOS (16 KiB pages) and `mmap`/`mprotect` on Linux.
- **ThinIR interpreter** (`src/thin_interp.cpp`, `EMBER_WASM_INTERP` / web
  console fallback).
- **ThinIR AOT WebAssembly** (`src/thin_emit_wasm.cpp`, `ember emit-wasm`,
  used for browser-compiled console carts and audio filters).

**Test suite size:** 262 CTest definitions in `CMakeLists.txt` and 1,490 `.ember`
tests under `tests/lang/`. See `docs/spec/CODEGEN_SPEC_ARM64.md` for the ARM64
backend reference and `AGENTS.md` for agent build/test workflows.

> **macOS distribution note:** a hardened-runtime build needs the
> `com.apple.security.cs.allow-jit` entitlement for the W^X `MAP_JIT` path
> (a plain `clang++` dev build is adhoc/linker-signed and does not require it).

## Getting started

C++17, no external deps beyond `Windows.h` (Windows) / POSIX + Mach APIs
(macOS) / POSIX (Linux). Builds clean on **MinGW g++ + Ninja** (Windows),
**GCC/Clang + Ninja** (Linux x86-64 & ARM64), and **Apple Clang + Ninja**
(macOS Apple Silicon). MSVC x64 is unsupported — CMake fails loudly because no
working MSVC B1 thunk exists.

```bash
cd ember
mkdir buildt && cd buildt
cmake -G Ninja -DCMAKE_CXX_COMPILER=/c/msys64/mingw64/bin/g++.exe ..
cmake --build .          # or: ninja
ctest -E '^(bench_ember_vs_as|bench_codegen_paths)$' -LE soak   # what CI runs (minus the timing benchmarks + soak)
```

Run and bench a script (`ember` = `buildt/ember_cli.exe`):

```bash
ember run hello.ember              # compiles + calls main(); exit code = low byte of (i64 & 0x7fffffff)
ember bench hello.ember            # microbenchmark: warmup + N timed iters, prints min/median/mean/p99/stddev
ember test tests/lang --trust-test-flags   # native test runner: classify + compile/run every .ember in a directory
```

CLI reference:

```
ember run <file.ember> [--fn NAME] [--dump] [--debug] [--ffi] [--allow-native-code] [--emit-em OUT.em] [--passes P1,P2,...] [--jit-level 0|1|2|WORDS] [--budget N] [--max-depth N] [--mem-limit SIZE] [--strict-globals] [--tick [--tick-count N] [--tick-interval MS] [--poll-ms MS]]
ember emit-em <file.ember> <out.em>      # precompile without running (.em v4/v5/v6)
ember emit-wasm <file.ember> <out.wasm> [--profile script|audio] [--passes P1,...] [--export NAME] [--max-call-depth N] [--print-sites] [--print-imports] [--no-depth-elision]
ember bench <file.ember> [--fn NAME] [--iters N] [--warmup N]
ember test [dir] [--trust-test-flags] [--shard K/N] [--in-process] [--strict-expect]
ember run --load-em <file.em> --allow-unsigned-em|--allow-raw-em [--fn NAME] [--deny-raw-em] [--module-path DIR] [--link-any-path]
ember bundle <file.ember> <output.exe> [--stub <stub.exe>] [--fn NAME] [--permissions none|native-code|ffi] [--output-permissions stub|preserve]
ember pipe <config>                     # dataflow pipeline runner (Family C): load N .em modules, stream i64s through it
ember live <file.ember> [--tick ...]    # live-coding/reload runner: recompile on file change, show tick output evolve
```

- `run` compiles and calls the entry function (default `main`). An `i64`
  return becomes the process exit code: the source `run` (and `pipe`) paths
  first mask the result with `& 0x7fffffff` (clearing bit 31), then the OS
  truncates to the low 8 bits (>255 wraps — OS truncation, not a C++ `%`);
  `void` exits 0. The `--load-em` path instead uses `int(result)` (no 31-bit
  mask) before the same OS 8-bit truncation, so the two paths agree on the
  low byte but differ on whether bit 31 is cleared first.
- `--debug` (also on `test`, `emit-em`, `bundle`, `bench`, `pipe`, `live`, `--load-em`; per-fixture
  `// flags: --debug`) compiles a debug build: signed `+ - *`, unary `-`, `++`/`--` and `+= -= *=`
  trap `IntegerOverflow` when the result does not fit the operand's declared width. The default is a
  release build, where they wrap. Unsigned arithmetic always wraps; `MIN / -1` and `MIN % -1` trap
  `DivOverflow` and `x / 0` traps `DivByZero` in both builds. A `.em` records the mode and is refused
  by a host running the other one.
- `--fn` overrides the entry. `--dump` prints each compiled fn's slot, byte
  size, and reloc count. `--emit-em` precompiles to a `.em` bundle.
- `--budget N` (instructions per call, default 100000000, `0` = unlimited) and `--max-depth N`
  (call depth, 1 to 512; 512 is the default and the most) work on `run`, `test`, `live` and `pipe`;
  K, M and G suffixes are accepted (binary, as for `--mem-limit`). A budget trap says
  "(raise with --budget)"; a depth trap says "(raise with --max-depth)" when the limit was
  lowered. In `ember test`, a file's
  `// flags: --budget=N` / `--max-depth=N` header may lower a limit, never raise it.
- `print`, `println`, `print_i64` and `print_f64` work without any flag in
  `ember run`, `test`, `live`, `pipe` and bundled programs.
- `--ffi` grants all `PERM_FFI` bits: files, folders, processes, `read_line`,
  and native code (`print`/`println`/`print_i64`/`print_f64` need no flag).
  `--allow-native-code` grants `PERM_NATIVE_CODE` only (`call_raw`,
  `make_executable`) without file, folder, process, or `read_line` access.
  `--allow-io` is a deprecated alias of `--ffi` that warns when a script calls
  `call_raw`/`make_executable`. Without the required grant, such a call is a
  compile-time sema error.
- `--gc-env` allocates lambda closure environments on the tracing-GC heap
  instead of stack-frame temporaries (off by default); needed for a by-value
  lambda that escapes its defining scope without a use-after-scope.
- `--tick` runs `@on_tick` fns + any `register_routine`-registered routines on a
  tick thread (its own `context_t`, isolated from the main thread) at
  `--tick-interval` ms (default 16); `--tick-count N` auto-stops after N ticks.
- `ember_check <file>` (parse-only) and `sema_check <file>` (parse+sema) are the
  one-shot "does this parse/sema-check?" tools the lang regression suite drives.

`import "path";` is textual inclusion before lexing (cycle-detected, deduped),
so multi-file scripts work. The CLI `run --load-em <file.em>` action loads a
pre-compiled `.em` bundle (see the CLI reference above); a `.em` nobody signed is
refused, there and in `pipe` and `link`, unless `--allow-unsigned-em` (or
`--allow-raw-em` for raw native code) says that its maker is trusted. The host
`load_em_file`/`link_em_file` API and the `link "mod.em" as m;` source
directive are the embedding-side equivalents. A v1 `.em` carries embedded
process-local pointers, so it is ABI/process-trusted, not a portable
interchange format.

## Use cases & quick start

ember is built for **embedding** — you use it as a scripting layer inside a
host application (game engine, audio plugin, tool, pipeline). Pick your use
case and follow the quick start:

### 1. Game engine scripting (hot reload, game logic)

Write game logic in ember, hot-reload it while the game runs:

```bash
# Run a standalone script with @on_tick (game_logic.ember runs inside game_host)
ember live tests/features/live_tick.ember --tick --tick-count 3 --tick-interval 16

# Edit the .ember file → ember recompiles on save, no restart needed
```

- **Hot reload:** `docs/HOT_RELOAD.md` — dispatch slots, epoch/quiescence reclamation
- **Lifecycle:** `docs/LIFECYCLE.md` — `@entry`, `@on_tick`, `@event(...)` annotations
- **Example:** `examples/scripts/game_logic.ember` — modular damage calculator
- **Host embedding:** `examples/game_host.cpp` — how to embed ember in a C++ host

### 2. VST3 audio plugins (DSP, hot reload, real-time)

Write VST3 plugins **fully in ember** — the C++ wrapper handles the VST3 API,
you write the DSP:

```bash
# Build the VST3 wrapper plugin
cmake --build buildt -j 8
# Output: buildt/VST3/Release/ember_gain.vst3/

# Write your DSP in ember (see examples/vst3_wrapper/gain_vst.ember)
# @realtime annotation validates real-time safety at compile time
```

- **Plan:** `docs/planning/plan_VST3_EMBER_WRAPPER.md` — full architecture
- **Example plugin:** `examples/vst3_wrapper/gain_vst.ember` — stereo gain
- **DSP harness:** `examples/vst_dsp_harness.cpp` — headless DSP testing
- **Audio natives:** `extensions/audio/` — `load_f32`/`store_f32`/`audio_*`
- **@realtime checker:** rejects GC/alloc/IO/threads/exceptions in RT functions

### 3. Dataflow pipelines (stream processing)

Chain ember modules into a pipeline that processes a stream of values:

```bash
# Run a 3-stage pipeline: A::process -> B::reduce -> C::square
ember pipe tests/features/pipe_3stage.pipe
```

- **Pipeline config:** `.pipe` text format — `module <alias> <path>`, `stage <alias>::<fn>`, `input <start> <count>`
- **Examples:** `tests/features/pipe_2stage.pipe`, `pipe_3stage.pipe`
- **Modules:** `docs/MODULES.md` — `.em` bundling + cross-module linking

### 4. Live coding (iterate on tick-based scripts)

Run a script with `@on_tick` functions, recompile on file change:

```bash
ember live tests/features/live_tick.ember --tick --tick-count 10 --tick-interval 100
# Edit live_tick.ember → ember recompiles, prints "reloaded (epoch N)"
```

- **Hot reload mechanics:** `src/hot_reload.hpp` — `HotReloadDomain`, `ExecutionGuard`
- **Example:** `tests/features/live_tick.ember`

### 5. Standalone exe bundling (distribute without ember installed)

Bundle a `.ember` script + the ember runtime into a single `.exe`:

```bash
# Bundle a script into a standalone executable
ember bundle my_script.ember my_app.exe
# Or use the dedicated bundler:
ember_bundle my_script.ember my_app.exe

# Run it anywhere — no ember install needed
./my_app.exe
```

- **Bundling:** `docs/BUNDLING_AND_EM_MODULES.md` — the `.em` format, relocations
- **Stub:** `examples/ember_stub_main.cpp` — the runtime stub
- **Bundler:** `examples/ember_bundle.cpp` — the bundler tool
- **Release packaging:** `scripts/package_release.sh`

### 6. Self-hosted compiler (ember written in ember)

The ember compiler (lexer, parser, sema, codegen) is being ported to ember itself:

```bash
# Run the self-hosted end-to-end pipeline (--allow-native-code or --ffi)
ember run self_hosted/full_pipeline.ember --fn run_demo --allow-native-code
# Compiles + executes `fn main() -> i64 { return 1 + 2 * 3; }` → 7
```

- **Stages:** `self_hosted/lex.ember`, `parse.ember`, `sema.ember`, `codegen.ember`
- **Compiler entry:** `self_hosted/emberc.ember` — the self-hosted compiler
- **Tests:** `self_hosted/*_test.ember` (wired into ctest)
- **Status:** subset of ember supported (i64/bool/void, let, if/while/for, arithmetic, calls)

### 7. Custom optimization & obfuscation passes

Write your own IR passes — optimization or obfuscation:

```bash
# Run built-in passes
ember run my_script.ember --passes constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,bounds-elim,sccp
# Obfuscation passes
ember run my_script.ember --passes opaque_pred,deadcode,mba_expand,const_encode,str_encrypt,block_split
```

**30 registered pass names (29 unique classes: 23 opt + 7 obf):**
- Optimization: `constprop`, `dce`, `cse`, `gvn`, `licm`, `lsr`, `forward`, `copyprop`, `instcombine`, `dse`, `simplifycfg`, `bounds-elim`, `sccp`, `unroll`, `spill_elim`, `peephole`, `branch_folding`, `boolbranch`, `tailcall`, `tco`, `ssa`/`mem2reg` (aliases), `inline`
- Obfuscation: `subst` (MBA), `mba_expand`, `const_encode`, `opaque_pred`, `deadcode`, `str_encrypt`, `block_split`

String encryption (`str_encrypt`) and block splitting (`block_split`) are
shipped obfuscation passes: string encryption transforms `ConstStringRef` IR
ops into `StringDecrypt` (XOR-decrypt at runtime), matching ember's built-in
`string_xor_key` feature but as a composable pass; block splitting
deterministically splits long basic blocks. Both are value-preserving (pinned
by `tests/lang/valid_obf_str_encrypt.ember` and `valid_obf_block_split.ember`,
run with `--passes str_encrypt` / `--passes block_split`).

- **Pass system:** `docs/spec/PASS_SYSTEM_DESIGN.md` — architecture, registration, lifecycle
- **Pass authoring guide:** `docs/PASS_AUTHORING.md` — how to write a custom pass
- **Custom pass examples:** `examples/custom_pass/` — minimal_pass, nop_injection, block_merge + README
- **Optimization research:** `docs/planning/plan_OPTIMIZATION_PASSES.md`
- **Obfuscation research:** `docs/planning/plan_OBFUSCATION_PASSES.md`

## Docs

**Spec** (`docs/spec/`)
- `TYPE_SYSTEM.md` — primitives, struct layout, slices, the no-raw-pointer rule, conversion matrix
- `COMPILER_PIPELINE.md` — lexer/BNF/AST, sema passes, the shipped tree-walking lowering, deferred SSA-lite
- `CODEGEN_SPEC.md` — the x86-64 backend: calling convention, encodings, regalloc, traps
- `CODEGEN_SPEC_ARM64.md` — the AArch64 (macOS Apple Silicon) backend: ThinIR-only selection, AAPCS64, register reservations, frame model, W^X MAP_JIT, host thunks + coroutines, traps, pitfalls, self-hosted ARM64 codegen
- `SAFETY_AND_SANDBOX.md` — threat model, budgets, depth guard, bounds checks, `PERM_FFI`, trap surface, thread-safety
- `BINDING_API.md` — the shipped `BindingBuilder`/`NativeSig` API, Win64 slot mapping, slice convention
- `MEMORY_AND_GC.md` — ownership taxonomy, slice-escape check, globals, the v2-GC deferral rationale
- `BENCHMARK_SYSTEM_DESIGN.md` — the bench harness design, the g++ -O2 axis, methodology
- `PASS_SYSTEM_DESIGN.md` — the composable pass architecture: extension-style discovery + LLVM-style pass interface, the shipped opt/obf passes
- `CODEGEN_OPTIMIZATION_DESIGN.md` — the codegen optimization design: per-path waste mapping, staged SSA-lite IR plan, pass interface

**Usage**
- `docs/BUNDLING_AND_EM_MODULES.md` — the `.em` binary bundling format: `EMBL` container, relocations, writer/loader
- `docs/MODULES.md` — the module model: `.em` → dispatch table + globals, slot stability across reloads
- `docs/HOT_RELOAD.md` — dispatch table, slot stability, reload protocol, epoch/quiescence reclamation
- `docs/LIFECYCLE.md` — `@entry` / `@on_tick` / `@event(...)` annotation discovery + `register_routine`
- `docs/MIGRATING_AUDIT_2026-12.md` - what the December 2026 security audit changed for script authors and embedders, with checked before/after snippets

**Planning**
- `docs/ROADMAP.md` — every v2+ deferral with a re-entry trigger + dependency, tiered by build order; hard non-goals
- `docs/planning/DESIGN.md` — the index doc: top-level plan, architecture diagram, milestone list
- `docs/planning/GAP_ANALYSIS.md` — the completeness audit: original-request requirements → where satisfied

## Language spec

**Type system.** Primitives `i8/i16/i32/i64`, `u8/u16/u32/u64`, `f32/f64`,
`bool`, `string` (owned, via the string extension), `slice[T]` (a bounded
view — the no-raw-pointer rule), managed GC refs `*T` (`new` / `delete` /
`null`), fixed arrays `T[N]`, bounded lists `T[..N]`, growable lists `T[..]`,
and typed maps `map[K]V` (integer/bool/enum/`string` keys; plain data or
`string` values; `keys`, `values`, `resize`, `reserve`). User types: `struct`
(value type, field defaults, layout queryable via `sizeof`/`offsetof`),
`namespace`, and `enum` — **untyped** (`enum E { ... }`, i32 variants) **or
typed** (`enum E : T`, enum→int implicit widening, int→enum rejected).
First-class `fn` handles (`&fn` / `handle(args)`).

**Syntax (Rust-like).**
- Bindings: `let x: i64 = 0;`, `let mut x = 0;`, `const N: u64 = sizeof(i64);`
- Literals: `42`, `0xFF`, `0b1010`, `1_000_000`, `'A'` (`u8` char literal), `3.14f`, `3.14`, `"..."`, `r"""..."""`, `f"..."` (with format specs `{x:.2}`, `{n:x}`, `{dir:?}`)
- Functions: `fn name(p: i64) -> i64 { ... }`; default+trailing-optional params;
  `constexpr fn name(...) -> i64 { ... }` (const-evaluated at sema for all-constant i64 args)
- Assertions: `static_assert(cond, "msg");` (compile-time) and `assert(cond[, "msg"]);` (runtime trap)
- Control: `if`/`else`, `while`, `for (init; cond; step)`, `for (i in a..b)` / `a..=b`,
  `for (x in slice/array/list/map)`, `for (i, x in list)`, `for (k, v in map)`,
  `do { } while(cond);`, `switch`/`case`/`default`/`break` (supports `|` and `..=`),
  `match (expr) { pat => body, _ => default }` (supports `|` and `..=`), `try`/`catch`/`throw`, `continue`, `return`, `yield`
- `defer` — cleanup runs at **lexical-block exit** (LIFO), including on `break`/`continue`/`return` edges
- Operators: `+ - * / %`, bitwise `& | ^ ~ << >>`, comparisons, `&& || !`, ternary `? :`, `as` casts, `++`/`--`, `+= -= *= /= %= &= |= ^= <<= >>=`
- F-string lowering through the string extension

**Safety model.** W^X JIT memory; a per-frame byte budget (instructions), a
stack-depth guard, and bounds checks. Every fault — budget exhaustion, stack
overflow, div-by-zero, `INT64_MIN/-1`, OOB — funnels through **one non-local
unwind** to the host, so a trap is recoverable **when the host has installed a
trap stub and a checkpoint** (as `ember_cli` does); with a default
`CodeGenCtx` the budget/depth checks are off and a trap executes `ud2`, which
kills the process. One deliberate exception is not a trap at all: the
process-global RSS failsafe (`safety::check_memory_limit`, reached from JIT
allocation, the pass pipeline and GC heap growth) calls `abort()` when process
RSS grows by more than `safety::memory_limit_kb()` (default 2 GiB) since its
baseline; embedders call `safety::set_memory_limit_kb(0)` (off) or a
host-sized limit at startup (`docs/spec/BINDING_API.md`). The extension
stores (strings, arrays, maps, vec/quat/mat, sync objects) are bounded earlier
and recoverably: each context has a byte and a handle quota (default 256 MiB
and 2^22 handles), and exceeding it traps `out of memory`
(`ember_cli run --mem-limit SIZE`, bytes with K/M/G suffixes, 0 = unlimited).
Capability bits (`PERM_CONSOLE`, `PERM_FS_READ`, `PERM_FS_WRITE`, `PERM_PROCESS`, `PERM_NATIVE_CODE`, `PERM_THREAD`) gate privileged native calls, with `PERM_FFI` kept as the all-bits alias. In `ember_cli`, `ext_io` uses `console_free = true`, so `print`/`println`/`print_i64`/`print_f64` run without `--ffi`, while `read_line` requires `PERM_CONSOLE`, file/path/dir require `PERM_FS_READ`/`PERM_FS_WRITE`, exec/spawn/proc require `PERM_PROCESS`, and `call_raw`/`make_executable` require `PERM_NATIVE_CODE` (`--allow-native-code` or `--ffi`; deprecated `--allow-io` warns on them). v1.0 adds call-target
provenance (the REDSHELL #6 guard, emitted only when the host configures the
function allowlist) and context thread-safety (per-thread `context_t`, one
compiled body serves N contexts). The full host checklist and the documented
gaps are in `SAFETY_AND_SANDBOX.md`.

**Modules / `.em`.** `link "mod.em" as m;` resolves a compiled bundle to a
dispatch table + globals block; `m::fn()` cross-module calls go through the real
grammar. `.em` bundles use **v4** (signed native-code default, `EM_VERSION = 4u`),
**v5** (IR-on-disk), or **v6** (keyed dispatch), carry relocations
(`DispatchTableBase` / `GlobalsBase`), and keep slot stability across hot
reloads.

**Binding API.** Register natives with `BindingBuilder` + `NativeSig`; the
host maps script types to Win64 slots and ships a slice convention. The fifteen
`NativeSig` addon extensions (`vec`/`quat`/`mat`/`string`/`array`/`math`/`map`/
`sync`/`thread`/`coroutine`/`lifecycle`/`io`/`call_raw`/`audio`/`gc`) register their
`NativeSig` + `OpOverloadTable` entries the same way. (The standalone `ember` CLI
links and registers all fifteen — see `extensions/README.md`.) Two pass extensions
(`opt`, `obf`) are a separate category — they register IR→IR transforms via
`register_passes` (not `register_natives`); see
`docs/spec/PASS_SYSTEM_DESIGN.md` and `docs/PASS_AUTHORING.md`. The fluent `TypeBuilder`/`StructBuilder`
surface stays trigger-gated on a host needing script-visible C++ struct types.

## License

ember is **dual-licensed**:

- **AGPL-3.0** for open-source and community use — if you use ember in a
  project that you distribute or make available as a network service, you must
  open-source your integration under AGPL-3.0. See `LICENSE`.

- **Commercial license** for proprietary/commercial use — if you want to use
  ember without the AGPL copyleft obligation (e.g., in a proprietary product or
  commercial service), you need a commercial license. See `COMMERCIAL_LICENSE.md`
  or contact connor.postma@gmail.com.

This dual-license model ensures ember stays free for open-source development
while allowing sustainable commercial integration. External contributions
require a CLA (Contributor License Agreement) to preserve the ability to offer
commercial licenses.
