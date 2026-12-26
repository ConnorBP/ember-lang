---
name: ember-language
description: Write and debug ember scripts (.ember files) for the ember JIT scripting language. Ember is a C-style language that compiles to native x86-64 (not bytecode) via a tree-walking codegen or an optimizing three-address IR backend with 23 passes. Use when writing .ember scripts, porting AngelScript/ENMA code to ember, debugging ember compile/runtime errors, writing VST3 audio plugins in ember, or authoring custom IR passes.
---

# Ember Language — JIT-compiled C-style scripting (v1.2+)

Ember compiles `.ember` source directly to native x86-64 machine code at runtime
— no interpreter dispatch loop, no bytecode VM. A hot loop runs as real native
instructions. Runs **6-7x faster than AngelScript** on compute-heavy workloads
and **within 1.04x of g++-O2** on integer division. Designed for game engine,
modding, audio plugin, and pipeline embedding.

## Two codegen backends

- **Tree-walker (default):** correctness-first, stack-spilling. The baseline JIT.
  Always available; default-off for `--passes`.
- **ThinIR backend (`--passes`):** three-address IR with linear-scan register
  allocation + 23 optimization/obfuscation passes. Promotes hot loop-carried
  frame slots to callee-saved registers.

## Type system — DO NOT use C++ types

Ember has its own type names. C++ types are a compile error.

| Ember type | C++ equivalent | Notes |
|---|---|---|
| `i8` `i16` `i32` `i64` | `int8_t` ... `int64_t` | Signed integers |
| `u8` `u16` `u32` `u64` | `uint8_t` ... `uint64_t` | Unsigned integers |
| `f32` `f64` | `float` / `double` | IEEE-754 |
| `bool` | `bool` | `true` / `false` |
| `void` | `void` | Return type only |
| `string` | — | Owned string via the string extension (opaque host handle) |
| `slice[T]` | — | Bounded view {ptr, len} — the no-raw-pointer rule |
| `T[N]` | `T a[N]` | Fixed array (value type); `[v; N]` repeat literal fills it; `for (x in arr)` iterates it |
| `T[..N]` | — | Bounded list: fixed capacity `N`, variable `len`, inline, no allocation. Builtins `push pop insert remove remove_swap clear resize len cap` (`c.push(v)` or `push(c, v)`); `for (i, x in c)` gives index and element; `c[i]` checked against `len`; `c[..]` is a `T[]` view; global with no initializer starts empty. |
| `T[..]` | — | Growable list (global, struct field of a global, or local): starts empty, grows by doubling, memory kept for the module's life (16 MiB console). Same builtins as `T[..N]` plus `reserve(l, n)`, no `cap`. `l: T[..]` parameter = the caller's list (pass it by name; cannot be stored/returned); `ys = xs` copies; no returning lists, no lists in lists; a local list is refused in a function that can re-enter or yield. |
| `map[K]V` | — | Typed map, key = integer/bool/enum or `string` (words: `map[string]V` keeps its own copy of the letters, keys up to 255 bytes, `k` of a walk is a `u8[]` view, `==` on two `u8[]` compares letters), value = plain data: a place like a growable list (global, struct field, local, `m: map[K]V` reference parameter, `ys = xs` copies). `m[k] = v;` (statement) adds or updates, `m[k]` / `m[k] += v` / `m[k].f` need the key (trap names map and key), `has(m, k)`, `get(m, k, d)`, `remove(m, k)`, `len clear reserve`, `for (k in m)` walks keys in first-insertion order, `for (k, v in m)` gives key and a copy of the value, `ys = keys(m);` / `ys = values(m);` copy them into a growable list. No `push/pop/insert`, no `m[..]` view, no map in a map or list, no returning maps |

**Common mistakes:**
- ❌ `int x = 5;` → ✅ `let x : i32 = 5;`
- ❌ `float y = 1.5f;` → ✅ `let y : f32 = 1.5f;`
- ❌ `uint64_t addr;` → ✅ `let addr : u64;`
- ✅ `auto x = 5;` (ember HAS auto — infers i64)
- ✅ `let s = "hi";` (string literals are `slice<u8>`; `string` is an owned extension type)

## Syntax basics

### Variable declaration
```
let x : i64 = 42;          // explicit type
let mut y = 3.14f;         // mut + type inference (infers f32)
auto z = 5;                // infers i64
const Z : i64 = 100;       // immutable
```

### Functions
```
fn add(a: i64, b: i64) -> i64 {
    return a + b;
}

fn void_fn() {             // void return (no -> prefix needed)
    print_i64(42);
}

constexpr fn fib(n: i64) -> i64 {   // constexpr fn — const-evaluated at sema
    if (n < 2) { return n; }        // time when called with all-constant args
    return fib(n - 1) + fib(n - 2); // (i64 integer fns only; falls back to
}                                  //  runtime call for non-constant args)
```

### Control flow
```
if (x > 0) { ... }
else if (x == 0) { ... }
else { ... }

while (i < 10) { i += 1; }

for (let i : i32 = 0; i < 10; i += 1) { ... }

for (i in 0..n) { ... }   // i = 0 .. n-1 (a..=b includes b); i is read-only; n is read once
for (hp in slice) { total += hp; }    // for-each over a slice, array handle, fixed array or bounded list

do { i += 1; } while (i < 10);
assert(n > 0, "n must be positive");   // statement; a false condition traps ("assertion failed: text"), not catchable

switch (x) {
    case 1: { ... break; }
    default: { ... break; }
}

// match: pattern matching with no-fallthrough arms (no break needed)
match (type) {
    Damage::Fire     => { return base * 2; },
    Damage::Physical => { return base; },
    _                => { return base; },   // _ = wildcard/default
}
// several values and inclusive ranges in one arm (ints; enums/bools list values with |)
match (n) { 0 | 1 => { ... }, 2..=9 => { ... }, -5..=-1 => { ... }, _ => { ... } }
switch (n) { case 1 | 2: ...; break;  case 10..=20: ...; break; }
// not Rust: `match` is a statement (no `let v = match ...`), its value and the head of `for` go in
// parentheses, a pattern range is `a..=b` only, patterns are literals (no named const), the loop
// variable of `for (i in a..b)` has no `let` and no type, and `a..b` is not a value (`let r = 0..5` fails)
```

### Enums (untyped + typed)
```
enum Damage { Physical, Fire = 10, Ice, Lightning }  // untyped: i32 variants
//   Damage::Fire rewrites to i64 literal 10 at sema time
//   Damage::Ice auto-increments to 11

enum Color : i32 { Red, Green, Blue }  // typed: Color is a real type backed by i32
//   enum→int implicit widening allowed; int→enum is rejected
```

### Structs (POD value types, tight-packed layout)
```
struct Pair { a: i64; b: i64; }
fn sum(p: Pair) -> i64 { return p.a + p.b; }
let x : Pair = Pair { a: 10, b: 20 };
struct Ship { hp: i64 = 100; alive: bool = true; }   // field defaults: a literal; Ship {} / Ship { hp: 5 } use them
// f-string format specs: f"{x:.2}" f"{n:x}" f"{n:>8}" f"{n:08}" f"{dir:?}" (enum variant name)

// struct destructure:
let Pair { a, b } = x;    // binds a = 10, b = 20
```

### Namespaces
```
namespace cs2 {
    fn process(addr: u64) -> u64 { ... }
}
// call: cs2::process(0x1234)
```

### Defer (lexical-block-exit cleanup, LIFO)
```
fn example() -> i64 {
    let buf = array_new(1, 256);
    defer { array_free(buf); }    // runs at block exit (incl. return/break)
    // ... use buf ...
    return 0;                      // defer runs here
}
```

### Try / catch / throw (exceptions)
```
fn risky() -> i64 {
    try {
        if (bad) { throw 42; }
        return 1;
    } catch (e: i64) {
        return e;                  // e = thrown value
    }
}
```

### Coroutines / yield
```
fn generator() -> i64 {
    yield 1;
    yield 2;
    yield 3;
    return 0;    // done
}
// driven by the coroutine extension (Windows fibers)
```

### Lambdas (with capture)
```
fn make_adder(n: i64) -> i64 {
    let add = fn(x: i64) -> i64 { return x + n; };  // captures n by value
    return add(10);
}
// by-ref capture via the GC-backed lambda env (use_gc_env flag)
```

### Static assertions
```
static_assert(sizeof(i64) == 8, "i64 must be 8 bytes");
static_assert(MY_CONST == 42, "config mismatch");
// cond is folded at sema time (may be a constexpr fn call)
// false = compile error with msg; true = elided (no runtime code)
```

### Type conversions (explicit `as`, never implicit)
```
let i : i64 = 42;
let f : f32 = i as f32;     // explicit cast
let n : i32 = i as i32;     // narrowing (truncates)
let u : u64 = i as u64;     // signed→unsigned (explicit)

// ❌ implicit conversion is an ERROR:
// let f : f32 = i;          // compile error — must use `as`
```

### Operators
```
+  -  *  /  %          // arithmetic (same-type operands required)
&  |  ^  ~  <<  >>     // bitwise (integers only)
== != < <= > >=        // comparison (same-type required, produces bool)
&& || !                // logical (bool operands only, short-circuit)
+= -= *= /= %=         // compound assign
++ --                  // prefix and postfix (integers only)
?  :                   // ternary (both arms must be same type)
```

**No implicit promotion** — `i32 + i64` is a compile error. Both operands
must be the same type. Use `as` to convert one.

### Literals
```
42            // i64 (default integer type)
42 as u64     // u64 (integer width suffixes like 42u / 1u8 are a compile error)
0xFF          // hex (i64)
0b1010        // binary (i64); 1_000_000 / 0xFF_FF: `_` between digits is allowed
'A'           // character literal: u8 65 (u8 unless the context wants another int type); '\n' '\x41' escapes
3.14f         // f32 (f suffix forces float)
3.14          // f64 (default float type)
"hello"       // slice<u8> (string literal; escapes \n \t \r \\ \" \0 \xNN)
true false    // bool
```

### Globals
```
global g_count : i64 = 0;
global g_factor : f32 = 1.5f;
const MAX : i32 = 100;
```

### Annotations
```
@entry
fn main() -> i64 { return 1; }

@on_tick
fn render() { ... }

@obf("mba")       // MBA arithmetic obfuscation
@obf_keyed        // CPUID-keyed entry gate
fn sensitive() { ... }

@realtime         // real-time safety validation (rejects GC/alloc/IO/threads)
// A misspelled annotation (@on_tik, @realtme) is a compile error naming the nearest known one.
// Switch: case labels are literals (`case -1:` ok); a case outside the switch type's range is an error;
// a non-empty case must end in break/continue/return or an if/else whose branches all end that way.
fn dsp_process() { ... }   // for VST3 audio plugins
```

### Imports (textual include, not a C preprocessor)
```
import "lib/cs2.ember";
import "../features/bomb_timer.ember";
```
- Idempotent (a file imported twice inlines once)
- Cycle-safe
- Resolves relative to the importing file's directory

### Cross-module linking
```
link "mod.em" as m;        // load a pre-compiled .em bundle
let v : i64 = m::do_thing(42);   // cross-module call through dispatch table
```

### Method-call sugar
```
let buf : i64 = array_new(1, 64);
buf.array_set_u8(0, 0xFF);     // desugars to array_set_u8(buf, 0, 0xFF)
let n : i64 = buf.array_length();
```
`obj.method(args)` → `method(obj, args)` — receiver becomes arg[0].

### Slices + fixed arrays
```
let s = "hello";              // slice<u8> (rodata, immutable)
let arr : i64[8] = 0;         // fixed array (8 i64's, zero-init)
let view : i64[] = arr[..];   // whole-array view as slice {ptr, len}
```

### Operator overloads (for registered handle types)
vec3 is an opaque `i64` handle with registered overloads:
```
let a : vec3 = vec3_new(1.0f, 2.0f, 3.0f);
let c : vec3 = a + b;           // auto-dispatches to vec3_add(a, b)
let eq : bool = (a == a);
```

## String literal obfuscation (ember_cli default; NOT a secrecy mechanism)
`ember_cli` XORs string literals in the compiled rodata
with a fixed single-byte key, so they do not show up in a plain `strings` dump.
This is obfuscation, not encryption: the key is fixed and is emitted as an
immediate next to the data, and each use decrypts the plaintext inline into a
stack temp (plus a heap copy when the literal becomes a `string`). Library
embedders get plaintext rodata unless they set `Program::string_xor_key` (it
defaults to 0 = off). **Never put secrets (API keys, license keys, passwords)
in script string literals.** The `str_encrypt` pass applies the same transform
as a composable IR pass.

## Safety model + failsafes

The guards below are what `ember_cli` enables. They are **opt-in for library
hosts**: a default `CodeGenCtx` emits no budget or depth checks, no trap stub
(a fault executes `ud2`/`udf` and kills the process) and no indirect-call
allowlist. A host compiling untrusted scripts must set them up itself (see
`docs/spec/SAFETY_AND_SANDBOX.md`): `CodeGenCtx::safe_defaults()` (budget +
depth checks only), a trap stub with `trap_ctx`/`use_context_reg`, the
function-reference allowlist (`build_fn_allowlist` -> `fn_allowlist_base` /
`fn_slot_count`), and calls through the `ember_call_*` thunks under a
checkpoint.
- **Per-call instruction budget** (100M in `ember_cli`) — exhaustion → trap
- **Stack-depth guard** (call-depth limit, 512 in `ember_cli`) — stack overflow → trap
- **Bounds checks** — slice/array OOB → trap
- **Recoverable traps** — with a trap stub and checkpoint installed (as
  `ember_cli` does), every trap (budget, depth, bounds, div-by-zero, bad call
  target, uncaught throw) funnels through ONE non-local unwind to the host and
  the host keeps running; without them a trap terminates the process. The RSS
  cap below is NOT a trap.
- **`PERM_FFI`** gates native calls (FFI must be explicitly enabled)
- **RSS memory cap** (2 GiB of RSS growth since a baseline, default) —
  unbounded allocation (JIT pages, pass pipeline, GC heap growth via
  `gc_new`) → `abort()` of the WHOLE process, not a recoverable trap.
  Process-global; embedders disable it with `safety::set_memory_limit_kb(0)`
  or set a host-sized limit at startup
- **Compiler recursion depth guards** — deep ASTs → clean compile error
  (not a C++ stack overflow crash)
- **Wall-clock deadlines** on all harnesses (test runner 120s, bench 60s, VST3
  process 5s) — runaway loops are killed before they freeze the host

## Optimization + obfuscation passes (23 total)

Use `--passes P1,P2,...` to enable the ThinIR backend + passes:

```
ember run my_script.ember --passes constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,bounds-elim,sccp,unroll,spill_elim,peephole,lsr
```

**16 optimization passes:** constprop, dce, cse, licm, forward, copyprop,
instcombine, dse, simplifycfg, bounds-elim, sccp, unroll, spill_elim,
peephole, branch_folding, lsr

**7 obfuscation passes:** subst (MBA), opaque_pred, deadcode, mba_expand,
const_encode, str_encrypt, block_split

Write your own passes — see `examples/custom_pass/` and `docs/PASS_AUTHORING.md`.

## CLI reference

```
ember run <file.ember> [--fn NAME] [--dump] [--emit-em OUT.em] [--passes P1,P2,...] [--tick ...]
ember bench <file.ember> [--fn NAME] [--iters N] [--warmup N]
ember test [dir] [--trust-test-flags]   # run every .ember file in <dir> (a `// flags: --ffi` header needs the flag)
ember run --load-em <file.em> [--fn NAME]   # run a pre-compiled .em bundle
ember bundle <file.ember> <output.exe> [--fn NAME]   # bundle into standalone exe
ember pipe <config.pipe>                # dataflow pipeline: load N .em modules, stream i64s
ember live <file.ember> [--tick ...]    # live-coding: recompile on file change
```

- `run` compiles and calls the entry function (default `main`). An `i64` return
  becomes the process exit code (8-bit, so >255 wraps — OS truncation).
- `--tick` runs `@on_tick` fns on a tick thread at `--tick-interval` ms.
- `--passes` enables the ThinIR backend + optimization/obfuscation passes.
- `ember_check <file>` (parse-only) and `sema_check <file>` (parse+sema) are
  one-shot check tools.

## VST3 audio plugins

Write VST3 plugins **fully in ember** — the C++ wrapper handles the VST3 API,
you write the DSP. `@realtime` annotation validates real-time safety at compile
time (rejects GC/alloc/IO/threads/exceptions in RT functions).

```bash
# Build the VST3 wrapper plugin
cmake --build buildt -j 8
# Output: buildt/VST3/Release/ember_gain.vst3/

# 13 example plugins: gain, delay, filter, oscillator, synth,
# distortion, panner, tremolo, compressor, chorus, bitcrusher, limiter, reverb
```

Audio natives: `load_f32`/`store_f32`/`load_f64`/`store_f64`/`load_i32`/`store_i32`
+ `audio_get_sample_rate`/`audio_get_parameter`/`audio_get_event_*`/etc.

## Available extensions (15 addon + 2 pass)

| Extension | Provides |
|---|---|
| `vec` | vec3/vec4 types + operator overloads |
| `quat` | quaternion type + operations |
| `mat` | matrix types + operations |
| `string` | owned `string` type, concat, format, from_i64, length, etc. |
| `array` | host-backed arrays (opaque i64 handle) |
| `math` | sqrt, sin, cos, tan, atan, atan2, exp, log, min, max, clamp, etc. |
| `map` | hash map (opaque i64 handle) |
| `sync` | MPSC/MPMC queues, swap buffers |
| `thread` | in-context threads, thread_join |
| `coroutine` | coroutines via Windows fibers, yield/resume |
| `lifecycle` | @entry/@on_tick/@event annotation discovery, register_routine |
| `io` | console + file + path I/O |
| `call_raw` | raw native function calls |
| `gc` | tracing mark-sweep GC (for lambda env, by-ref capture, new/delete) |
| `audio` | VST3 audio buffer natives + AudioContext |
| `opt` | 16 optimization passes (registered via register_passes) |
| `obf` | 7 obfuscation passes (registered via register_passes) |

## Common syntax mistakes to avoid

1. **C-style type names** — use `i32` not `int`, `f32` not `float`, `u64` not `uint64_t`
2. **C-style declaration** — use `let x : i32 = 5;` not `int x = 5;`
3. **Implicit promotion** — `i32 + f32` is a compile error; cast explicitly with `as`
4. **`int` as bool** — `if (x)` is an error when `x` is `i32`; write `if (x != 0)`
5. **Mixed-type arithmetic** — `i32 + i64` is an error; both must be same type
6. **Signed index on array/slice** — `arr[i]` requires `i` to be unsigned; use `as u64`
7. **`cast<T>(x)`** — this is AngelScript syntax; ember uses `x as T`
8. **`#include`** — ember uses `import "path";` (not a C preprocessor)
9. **`nullptr`/`NULL`** — use `0` (handles are `i64`; `0` = null/invalid)
10. **`NULL` checks on handles** — use `if (handle == 0)` not `if (handle == null)`
11. **`string` keyword** — `string` IS now a type (owned, via the string extension);
    string literals are `slice<u8>`, use `string_from_i64` etc. to get a `string`

## Running scripts
```
# CLI runner (compiles + JITs + executes):
ember_cli run scripts/entry/main.ember

# With a specific entry function:
ember_cli run script.ember --fn my_function

# With optimization passes:
ember_cli run script.ember --passes constprop,forward,copyprop,instcombine,dce,licm,dse

# Dump JIT'd bytes for debugging:
ember_cli run script.ember --dump

# Microbenchmark:
ember_cli bench script.ember --iters 10000

# Native test runner (--trust-test-flags: honour a file's `// flags: --ffi`):
ember_cli test tests/lang --trust-test-flags

# Bundle into standalone exe:
ember_cli bundle my_script.ember my_app.exe
```

## Build

C++17, MinGW g++ 15.2.0 + Ninja, Windows-first. MSVC x64 unsupported.

```bash
cd ember
mkdir buildt && cd buildt
cmake -G Ninja -DCMAKE_CXX_COMPILER=/c/msys64/mingw64/bin/g++.exe ..
cmake --build . -j 8
ctest -E bench -LE soak --timeout 60    # 64 tests
```

## Self-hosted compiler

The ember compiler (lexer, parser, sema, codegen) is being ported to ember itself.
Entry point: `self_hosted/emberc.ember`. Currently supports a subset of ember
(i64/bool/void, let, if/while/for, arithmetic, calls). Out-of-subset constructs
are rejected by the self-hosted sema.

## License

Dual-licensed: **AGPL-3.0** (open source) or **commercial license** (proprietary
use). See `COMMERCIAL_LICENSE.md`.
