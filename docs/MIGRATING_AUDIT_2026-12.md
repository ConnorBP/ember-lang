# Migrating code across the December 2026 security audit changes

The December 2026 security audit rounds made the compiler, the `.em` loader
and the host APIs stricter. Programs that compiled before can now be
rejected, and hosts have new requirements. This guide lists each change that
affects a script author or an embedder, the diagnostic you will see, why the
rule exists, and a before/after you can copy. The full inventory, with the
audit round that made each change, is section 5 of
[`audit/BACKLOG_2026-12-01.md`](audit/BACKLOG_2026-12-01.md).

How to read it:

- Language rejections come first (sections 1 to 15), then host and CLI
  requirements (16 to 18), then embedder APIs (19 to 23).
- Every quoted diagnostic is the start of the message the compiler prints.
  Most of these messages now continue with a one-line fix, and the original
  text is always kept as the start, so a search for the old text still finds
  it.
- Every snippet in sections 1 to 18 except section 10 was compiled with the
  built `ember_cli` (ARM64 JIT on macOS): each "before" is rejected with the
  output shown, and each "after" compiles and exits with the code shown.
  Section 10 and sections 19 to 23 have no snippet, because they are
  limits and host APIs; the names they use were checked against the tree, and
  the files that define them are named.
- The type rules themselves are in [`spec/TYPE_SYSTEM.md`](spec/TYPE_SYSTEM.md);
  the lifecycle rules are in [`LIFECYCLE.md`](LIFECYCLE.md); the sandbox model
  is in [`spec/SAFETY_AND_SANDBOX.md`](spec/SAFETY_AND_SANDBOX.md).

## Language rejections

### 1. Returning a slice that points into a local

Diagnostic:

- `cannot return a slice/view derived from a stack local`

Why: A slice is a pointer plus a length, and a local array or an array literal lives in the function's frame, which is gone once the function returns. A view of a global array is the exception: a global lives for the whole run, so `ARR[..]` may be returned, or stored into a slice global. (A slice-returning function that returns an array literal such as `[1, 2, 3]` stays rejected, since the literal is a frame temporary.)

Before (rejected):

```
fn make() -> i64[] { return [1, 2, 3]; }
fn main() -> i64 { let s: i64[] = make(); return s[0] + s[2]; }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 1: cannot return a slice/view derived from a stack local; pass a caller-owned buffer (fn fill(out: i64[]) ... let b: i64[3]; fill(b[..])) or return a slice of a global array or a slice global
```

After, the caller owns the buffer (compiles, exits 4):

```
fn fill(out: i64[]) { out[0] = 1; out[1] = 2; out[2] = 3; }
fn main() -> i64 { let b: i64[3]; fill(b[..]); return b[0] + b[2]; }
```

After, a view of a global array (compiles, exits 4):

```
global TABLE: i64[3] = [1, 2, 3];
fn make() -> i64[] { return TABLE[..]; }
fn main() -> i64 { let s: i64[] = make(); return s[0] + s[2]; }
```

### 2. A slice global needs an array literal

Diagnostic:

- `slice global 'MSG' initializer must be an array literal`

Why: A slice global is filled at load only from an array literal `[a, b, ...]`. A string literal, another global or a view used to leave the slice silently empty; now it is an error.

Before (rejected):

```
global MSG: u8[] = "he";
fn main() -> i64 { return MSG[0] as i64; }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 1: slice global 'MSG' initializer must be an array literal (`[a, b, ...]`); a string literal, another global or a view is not baked at load and would silently start empty; to start from a string's bytes write them as an array literal ([104, 101]); for a view or alias declare a global fixed array and use ARR[..] where you need the slice
```

After (compiles, exits 205):

```
global MSG: u8[] = [104, 101];
global ARR: u8[2] = [104, 101];
global VIEW: u8[] = [0];
fn main() -> i64 { VIEW = ARR[..]; return (MSG[0] as i64) + (VIEW[1] as i64); }
```

### 3. A slice nested inside a global's initializer

Diagnostic:

- `a slice nested inside a global's aggregate initializer cannot be initialized at load`

Why: A slice field inside a global struct or array has no backing storage in the globals block at load time, so an initializer cannot point it anywhere. Omit the slice field (or initialize a `u8[]` field with `""`) and assign a slice global or global-array view to it at run time (a host's `@entry` function is a natural place).

Before (rejected):

```
struct H { s: u8[]; n: i64; }
global G: H = H { s: [1, 2, 3], n: 7 };
fn main() -> i64 { return G.n + (G.s[1] as i64); }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 2: a slice nested inside a global's aggregate initializer cannot be initialized at load (it has no backing storage in the globals block); leave it out of the initializer and assign it at runtime; omit the slice field (or initialize u8[] with "") and assign a slice global or global-array view in your @entry function, or use a fixed-array field
```

After (compiles, exits 9):

```
struct H { s: u8[]; n: i64; }
global DATA: u8[] = [1, 2, 3];
global G: H = H { s: "", n: 7 };
fn main() -> i64 { G.s = DATA; return G.n + (G.s[1] as i64); }
```

### 4. Function handles and lambdas across modules

Diagnostics:

- `cross-module call 'lib::apply': parameter 1 holds a fn handle / lambda, which cannot cross a module boundary`
- `cross-module call 'lib2::get' returns a fn handle / lambda, which cannot cross a module boundary`
- `'&lib::apply': its signature holds a fn handle / lambda, which cannot cross a module boundary`

Why: A function handle is a slot in its own module's dispatch table and a lambda environment points into the frame that created it, so neither means anything to another module. A call to, or `&mod::fn` of, a linked export whose signature holds a handle or lambda (a parameter, the return, or a field of either) is a compile error.

Setup:

```
ember_cli emit-em lib.ember lib.em
```

Before (rejected):

```
link "lib.em" as lib;
fn inc(x: i64) -> i64 { return x + 1; }
fn main() -> i64 { return lib::apply(&inc, 41); }
```

```
$ ember_cli run before.ember
ember: sema errors (1):
  line 3: cross-module call 'lib::apply': parameter 1 holds a fn handle / lambda, which cannot cross a module boundary (a handle is a slot in its own module's dispatch table); compile the modules together with import so handles and lambdas stay in one module, or pass data (an op code) and match on it inside the callee module
```

After, pass data (an op code) and match on it in the callee module (compiles, exits 42):

File `lib.ember`:

```
fn apply(g: fn(i64) -> i64, v: i64) -> i64 { return g(v); }
fn run_op(op: i64, v: i64) -> i64 { if (op == 1) { return v + 1; } return v * 2; }
```

File `after_data.ember`:

```
link "lib.em" as lib;
fn main() -> i64 { return lib::run_op(1, 41); }
```

After, compile the modules together with `import` so the handle stays in one module (compiles, exits 42):

```
import "lib.ember";
fn inc(x: i64) -> i64 { return x + 1; }
fn main() -> i64 { return apply(&inc, 41); }
```

### 5. Bare `fn` handles

Diagnostics:

- `` call through a bare `fn` handle passes 5 args; a call through a bare `fn` handle may pass at most 4 scalar args ``
- `` argument of type 'i64[]' cannot be passed through a bare `fn` handle ``
- `arg 1 of 'call': expected fn, got fn(i64[], i64) -> i64`

Why: A bare `fn` slot does not check its callee's signature, so a slice, struct or handle argument could be forged across it. A handle now converts to a bare `fn` only when it is scalar-safe (at most 4 plain integer, bool or float params and a scalar or void return), a call through a bare `fn` passes at most 4 plain scalar args, and a bare `fn` and a recorded `fn(A) -> R` are different types. Declare the parameter with its full signature.

Before (rejected):

```
global A: i64[3] = [1, 2, 3];
fn rd(s: i64[], i: i64) -> i64 { return s[i]; }
fn call(f: fn, a: i64[]) -> i64 { return f(a, 1); }
fn main() -> i64 { return call(&rd, A[..]); }
```

```
$ ember_cli run main.ember
ember: sema errors (2):
  line 3: argument of type 'i64[]' cannot be passed through a bare `fn` handle (only plain integer/bool/float arguments may cross a bare `fn` call; declare the handle as fn(Args)->Ret); declare the parameter as fn(i64[], i64) -> i64 instead of bare fn
  line 4: arg 1 of 'call': expected fn, got fn(i64[], i64) -> i64; declare the parameter as fn(i64[], i64) -> i64 instead of bare fn
```

After (compiles, exits 2):

```
global A: i64[3] = [1, 2, 3];
fn rd(s: i64[], i: i64) -> i64 { return s[i]; }
fn call(f: fn(i64[], i64) -> i64, a: i64[]) -> i64 { return f(a, 1); }
fn main() -> i64 { return call(&rd, A[..]); }
```

Before (rejected):

```
fn sum5(a: i64, b: i64, c: i64, d: i64, e: i64) -> i64 { return a + b + c + d + e; }
fn call(f: fn) -> i64 { return f(1, 2, 3, 4, 5); }
fn main() -> i64 { return call(&sum5); }
```

```
$ ember_cli run main.ember
ember: sema errors (2):
  line 2: call through a bare `fn` handle passes 5 args; a call through a bare `fn` handle may pass at most 4 scalar args (declare the handle as fn(Args)->Ret to call it with a checked signature); declare the parameter as fn(i64, i64, i64, i64, i64) -> i64 (the full signature) instead of bare fn
  line 3: arg 1 of 'call': expected fn, got fn(i64, i64, i64, i64, i64) -> i64; declare the parameter as fn(i64, i64, i64, i64, i64) -> i64 instead of bare fn
```

After (compiles, exits 15):

```
fn sum5(a: i64, b: i64, c: i64, d: i64, e: i64) -> i64 { return a + b + c + d + e; }
fn call(f: fn(i64, i64, i64, i64, i64) -> i64) -> i64 { return f(1, 2, 3, 4, 5); }
fn main() -> i64 { return call(&sum5); }
```

### 6. A lambda and a plain function handle are different types

Diagnostic:

- `arg 1 of 'twice': expected lambda fn(i64) -> i64, got fn(i64) -> i64`

Why: A lambda is a 16-byte value (slot plus environment) and a plain handle is 8 bytes, so neither can stand in for the other. A parameter that is passed a lambda becomes a lambda slot, and then `&f` of a plain function no longer fits it. Wrap the function in a lambda, or use the same kind at every use. The reverse mix (a lambda assigned into a slot that holds a plain handle) is rejected the same way, and its diagnostic suggests passing `&f` or making every use a lambda.

Before (rejected):

```
fn inc(x: i64) -> i64 { return x + 1; }
fn twice(f: fn(i64) -> i64, x: i64) -> i64 { return f(f(x)); }
fn main() -> i64 {
    let l = fn(x: i64) -> i64 { return x + 10; };
    return twice(l, 1) + twice(&inc, 1);
}
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 5: arg 1 of 'twice': expected lambda fn(i64) -> i64, got fn(i64) -> i64; a plain function and a lambda are different types: wrap the function in a lambda (fn(x: i64) -> i64 { return f(x); }) or make every use the same kind
```

After (compiles, exits 24):

```
fn inc(x: i64) -> i64 { return x + 1; }
fn twice(f: fn(i64) -> i64, x: i64) -> i64 { return f(f(x)); }
fn main() -> i64 {
    let l = fn(x: i64) -> i64 { return x + 10; };
    let w = fn(x: i64) -> i64 { return inc(x); };
    return twice(l, 1) + twice(w, 1);
}
```

### 7. The same global name in two namespaces

Diagnostic:

- `global 'b::count' has the same name as global 'a::count'; globals in different namespaces must still have distinct names`

Why: The compiler and every host key a global by its bare name, so two namespaced globals with the same bare name would collapse onto one slot of the globals block. Give them distinct names.

Before (rejected):

```
namespace a { global count: i64 = 1; fn get() -> i64 { return count; } }
namespace b { global count: i64 = 2; fn get() -> i64 { return count; } }
fn main() -> i64 { return a::get() + b::get(); }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 2: global 'b::count' has the same name as global 'a::count'; globals in different namespaces must still have distinct names; rename one (for example a_count and b_count) or keep per-module state in one struct global with accessor functions
```

After (compiles, exits 3):

```
namespace a { global a_count: i64 = 1; fn get() -> i64 { return a_count; } }
namespace b { global b_count: i64 = 2; fn get() -> i64 { return b_count; } }
fn main() -> i64 { return a::get() + b::get(); }
```

### 8. Host-called functions take no parameters

Diagnostic:

- `@entry function 'main' cannot be called by the host: takes 1 parameter(s), expected 0 (a host-called function must be fn() -> void|int|bool)`

Why: The host calls an `@entry`, `@on_tick` or `@event` function through a fixed thunk that passes no arguments, so a declared parameter would bind whatever the thunk left in the parameter registers (a slice parameter would become a view over host memory). Keep the state in a global and read host data through natives; see `docs/LIFECYCLE.md`.

Before (rejected):

```
@entry fn main(seed: i64) -> i64 { return seed + 1; }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 1: @entry function 'main' cannot be called by the host: takes 1 parameter(s), expected 0 (a host-called function must be fn() -> void|int|bool); annotated host functions take no parameters; keep state in a global and read host data through natives (see docs/LIFECYCLE.md)
```

After (compiles, exits 42):

```
global SEED: i64 = 41;
@entry fn main() -> i64 { return SEED + 1; }
```

Before (rejected):

```
fn add(a: i64, b: i64) -> i64 { return a + b; }
fn main() -> i64 { return 1; }
```

```
$ ember_cli run es.ember --fn add
ember: entry function 'add' cannot be called by the host: takes 2 parameter(s), expected 0 (a host-called function must be fn() -> void|int|bool)
```

### 9. Coroutine and thread bodies

Diagnostics:

- `` coroutine_start: the coroutine body must be `&f` of a function in this module with signature fn() -> i64 or fn(i64) -> i64 ``
- `arg 1 of 'thread_spawn': expected fn(i64) -> i64`

Why: `coroutine_start` and `thread_spawn` enter the body through a fixed `fn(i64) -> i64` trampoline, so a body with another shape would read a parameter register the trampoline never set. A coroutine body is `fn() -> i64` or `fn(i64) -> i64`; a thread worker is `fn(i64) -> i64`. Return 0 from a void body and pass extra state through a global.

Before (rejected):

```
fn body(first: i64, extra: i64) -> i64 { yield first + extra; return 0; }
fn main() -> i64 { let c: i64 = coroutine_start(&body, 5); return coroutine_next(c); }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 2: coroutine_start: the coroutine body must be `&f` of a function in this module with signature fn() -> i64 or fn(i64) -> i64 (got fn(i64, i64) -> i64); the body must be fn() -> i64 or fn(i64) -> i64; return 0 from a void body and pass extra state through a global
```

After (compiles, exits 7):

```
global EXTRA: i64 = 2;
fn body(first: i64) -> i64 { yield first + EXTRA; return 0; }
fn main() -> i64 { let c: i64 = coroutine_start(&body, 5); return coroutine_next(c); }
```

Before (rejected):

```
global DONE: i64 = 0;
fn worker(a: i64, b: i64) { DONE = a + b; }
fn main() -> i64 { let t: i64 = thread_spawn(&worker, 4); thread_join(t); return DONE; }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 3: arg 1 of 'thread_spawn': expected fn(i64) -> i64, got fn(i64, i64) -> void; a thread worker must be fn(i64) -> i64; return 0 from a void worker and pass extra state through a global
```

After (compiles, exits 7):

```
global DONE: i64 = 0;
global EXTRA: i64 = 3;
fn worker(a: i64) -> i64 { DONE = a + EXTRA; return 0; }
fn main() -> i64 { let t: i64 = thread_spawn(&worker, 4); thread_join(t); return DONE; }
```

### 10. Slice arguments around call cycles (the borrow/retain budget)

Diagnostic:

- `slice borrow/retain analysis exceeded its work budget`

Why: The compiler checks that a slice argument cannot be retained past its caller's frame by following every call, including calls through handles and across cycles, and it meters that work: the budget is the larger of 2^23 steps and 64 steps per AST node. A program that needs more fails with this error, which now names the knob and the script-side fixes. In the script, pass fewer slice parameters around call cycles (a struct parameter that contains a slice still counts), pass one slice plus offsets or use a global, or break the call cycles. An embedder can raise the budget with `SemaLimits::borrow_retain_steps` (see the embedder section below). Under the default budget only a very large program reaches this error, so `tests/sema_fix_test.cpp` pins it by lowering `SemaLimits::borrow_retain_steps` instead of a snippet here.

### 11. Fixed arrays by value in calls

Diagnostics:

- `` cannot pass a fixed array i64[3] by value: fixed-array call args / returns are not supported; pass a slice (`arr[..]`) and take a `i64[]` parameter ``
- `function 'mk' returns a fixed array i64[2] by value: fixed-array call args / returns are not supported; return a slice or write through a slice parameter`

Why: A fixed array can no longer be passed to, or returned from, a function by value on any call path. Pass a slice of it, and write results through a slice parameter.

Before (rejected):

```
fn pick(a: i64[3]) -> i64 { return a[1]; }
fn main() -> i64 { let a: i64[3] = [1, 2, 3]; return pick(a); }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 2: cannot pass a fixed array i64[3] by value: fixed-array call args / returns are not supported; pass a slice (`arr[..]`) and take a `i64[]` parameter
```

After (compiles, exits 2):

```
fn pick(a: i64[]) -> i64 { return a[1]; }
fn main() -> i64 { let a: i64[3] = [1, 2, 3]; return pick(a[..]); }
```

Before (rejected):

```
fn mk() -> i64[2] { let a: i64[2] = [1, 2]; return a; }
fn main() -> i64 { return 0; }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 1: function 'mk' returns a fixed array i64[2] by value: fixed-array call args / returns are not supported; return a slice or write through a slice parameter
```

After (compiles, exits 3):

```
fn fill(out: i64[]) { out[0] = 1; out[1] = 2; }
fn main() -> i64 { let a: i64[2]; fill(a[..]); return a[0] + a[1]; }
```

### 12. Comparing aggregates, and assigning into a temporary

Diagnostics:

- `cannot compare by-value struct / fixed-array values (got P and P); compare their fields / elements instead`
- `assignment target is not addressable storage: a field / element of a temporary struct or fixed-array value (a ternary, assignment, call or cast result) cannot be assigned; assign to a variable's field/element instead`

Why: `==`, `!=` and the ordering operators are not defined on by-value structs and fixed arrays, and a field or element store needs an addressable root, so `(c ? a : b)[1] = v` is an error. Compare field by field, and assign through a variable.

Before (rejected):

```
struct P { x: i64; y: i64; }
fn main() -> i64 { let a: P = P { x: 1, y: 2 }; let b: P = P { x: 1, y: 2 }; if (a == b) { return 1; } return 0; }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 2: cannot compare by-value struct / fixed-array values (got P and P); compare their fields / elements instead
```

After (compiles, exits 1):

```
struct P { x: i64; y: i64; }
fn main() -> i64 { let a: P = P { x: 1, y: 2 }; let b: P = P { x: 1, y: 2 }; if (a.x == b.x && a.y == b.y) { return 1; } return 0; }
```

Before (rejected):

```
fn main() -> i64 { let a: i64[2] = [1, 2]; let b: i64[2] = [3, 4]; let c: bool = true; (c ? a : b)[1] = 9; return 0; }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 1: assignment target is not addressable storage: a field / element of a temporary struct or fixed-array value (a ternary, assignment, call or cast result) cannot be assigned; assign to a variable's field/element instead
```

After (compiles, exits 9):

```
fn main() -> i64 { let a: i64[2] = [1, 2]; let b: i64[2] = [3, 4]; let c: bool = true; if (c) { a[1] = 9; } else { b[1] = 9; } return a[1]; }
```

### 13. A stack slice passed to a lambda call

Diagnostic:

- `cannot pass a slice derived from a stack local to a lambda call (arg 1)`

Why: The callee's body is not visible at a call through a lambda, so it may retain the pointer past the frame. Pass a global-backed slice instead (or a `string` handle).

Before (rejected):

```
global KEEP: i64[] = [0];
fn keep(s: i64[]) -> i64 { KEEP = s; return 0; }
fn main() -> i64 { let a: i64[2] = [1, 2]; let f = fn(s: i64[]) -> i64 { return keep(s); }; return f(a[..]); }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 3: cannot pass a slice derived from a stack local to a lambda call (arg 1); the callee's body is not visible at this call site, so it may retain the pointer past the frame. Materialize it to a `string` handle or a rodata/global-backed slice first.
```

After (compiles, exits 2):

```
global G: i64[2] = [1, 2];
global KEEP: i64[] = [0];
fn keep(s: i64[]) -> i64 { KEEP = s; return 0; }
fn main() -> i64 { let f = fn(s: i64[]) -> i64 { return keep(s); }; return f(G[..]) + KEEP[1]; }
```

### 14. Reserved names, and handles without an initializer

Diagnostics:

- `function name '__helper' is reserved (names starting with '__' are compiler-generated)`
- `local 'f' of type fn(i64) -> i64 holds a function handle/lambda and must be initialized`

Why: Names that start with `__` belong to the compiler (`__lambda_N` bodies and the hidden environment parameter). A zero-filled handle would be dispatch slot 0, so a handle or lambda must be initialized where it is declared.

Before (rejected):

```
fn __helper() -> i64 { return 1; }
fn main() -> i64 { return __helper(); }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 1: function name '__helper' is reserved (names starting with '__' are compiler-generated)
```

After (compiles, exits 1):

```
fn helper() -> i64 { return 1; }
fn main() -> i64 { return helper(); }
```

Before (rejected):

```
fn main() -> i64 { let f: fn(i64) -> i64; return 0; }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 1: local 'f' of type fn(i64) -> i64 holds a function handle/lambda and must be initialized
```

After (compiles, exits 2):

```
fn inc(x: i64) -> i64 { return x + 1; }
fn main() -> i64 { let f: fn(i64) -> i64 = &inc; return f(1); }
```

### 15. The globals block is capped at 64 MiB

Diagnostic:

- `total size of globals exceeds the 64 MiB globals-block budget`

Why: The total size of all globals is bounded so a script cannot ask the host for an unbounded block. Shrink the array, or keep large data in host memory and read it through natives.

Before (rejected):

```
global BIG: i64[10000000] = BIG;
fn main() -> i64 { return BIG[0]; }
```

```
$ ember_cli run main.ember
ember: sema errors (1):
  line 1: total size of globals exceeds the 64 MiB globals-block budget
```

After (compiles, exits 3):

```
global BIG: i64[1000] = BIG;
fn main() -> i64 { return BIG[0] + 3; }
```

## Host, CLI and embedder requirements

### 16. A capturing lambda that outlives its frame needs GC lambda environments

Diagnostics:

- `lambda stored in global 'CB' may outlive its stack-allocated capture environment; compile with GC lambda environments or keep the lambda within its creating frame` (a warning)
- `compile failed: ARM64: IR lowering: fn 'install': a lambda capture environment escapes the frame that created it; compile with GC lambda environments (CodeGenCtx::use_gc_env)` (the ARM64 wording)

Why: Without GC lambda environments the environment of a capturing lambda lives in the creating frame, so once that frame returns the lambda would read back stack data. A function whose lambda environment escapes (stored in a global, returned, or passed to an opaque callee) now refuses to compile unless lambda environments are allocated on the GC heap. `ember_cli` takes `--gc-env`; an embedder sets `CodeGenCtx::use_gc_env`. The sema warning names the destination.

Before (rejected):

```
global CB: fn(i64) -> i64 = fn(x: i64) -> i64 { return x; };
fn install(k: i64) { CB = fn(x: i64) -> i64 { return x + k; }; }
fn main() -> i64 { install(5); let f = CB; return f(2); }
```

```
$ ember_cli run gc_env.ember
ember: sema warnings (2):
  line 1: lambda stored in global 'CB' may outlive its stack-allocated capture environment; compile with GC lambda environments or keep the lambda within its creating frame
  line 2: lambda stored in global 'CB' may outlive its stack-allocated capture environment; compile with GC lambda environments or keep the lambda within its creating frame
ember: compile failed: ARM64: IR lowering: fn 'install': a lambda capture environment escapes the frame that created it; compile with GC lambda environments (CodeGenCtx::use_gc_env) (no x86 tree-walker fallback) for install
```

After, run with the flag; the warnings are still printed (compiles, exits 7):

```
$ ember_cli run gc_env.ember --gc-env
```

### 17. Linking `.em` files from a script

Diagnostics:

- `link '../mods/m.em' rejected: link path escapes the script's directory (pass --link-any-path to allow)`
- `link 'mods/m.em' rejected: unsigned .em script links are disabled by default (pass --allow-unsigned-em to allow unsigned v5/v6 IR, or --allow-raw-em for raw native code)`
- `link 'mods/raw.em' failed: em_loader: format: raw x86 format v3 rejected by default (only v5/v6 IR accepted); pass EmLoadPolicy{allow_raw_x86=true} for back-compat`

Why: `ember_cli` confines a script's `link` to the script's own directory tree and requires a regular file; `--link-any-path` lifts the confinement. Because the v5/v6 IR loader is not a full pointer-provenance verifier for hostile unsigned IR (D1), `ember_cli` also refuses unsigned `.em` script `link` loads by default; pass `--allow-unsigned-em` to allow unsigned all-IR v5/v6 modules you trust. Raw native `.em` code (format v3) loads through a script `link` only with `--allow-raw-em` (which implies `--allow-unsigned-em`), because raw code is for trusted loaders only; `emit-em` falls back to raw v3 when a module's IR form does not load, and says so in a note when it does. Operator-named `--load-em` and `pipe` loads are unchanged (`--deny-raw-em` refuses raw code there too). Embedders choose the same policy through `EmLoadPolicy`.

Setup:

```
ember_cli emit-em mods/m.ember mods/m.em
```

Before (rejected):

```
link "../mods/m.em" as m;
fn main() -> i64 { return m::twice(21); }
```

```
$ ember_cli run sub/main.ember
ember: link '../mods/m.em' rejected: link path escapes the script's directory (pass --link-any-path to allow)
```

After, with the operator's flags, or move the module under the script's directory and pass `--allow-unsigned-em` (compiles, exits 42):

```
$ ember_cli run sub/main.ember --link-any-path --allow-unsigned-em
```

Setup:

```
ember_cli emit-em mods/raw.ember mods/raw.em
```

Before (rejected):

```
link "mods/raw.em" as r;
fn main() -> i64 { return r::five(); }
```

```
$ ember_cli run use_raw.ember --allow-unsigned-em
ember: link 'mods/raw.em' failed: em_loader: format: raw x86 format v3 rejected by default (only v5/v6 IR accepted); pass EmLoadPolicy{allow_raw_x86=true} for back-compat
```

After, with the operator's flag, or rebuild the module so its IR form loads (compiles, exits 5):

```
$ ember_cli run use_raw.ember --allow-raw-em
```

### 18. `ember test` and the `// flags:` header

Diagnostic:

- `` `// flags: --ffi` grants PERM_FFI; a test file cannot grant itself permissions: rerun with `ember test --trust-test-flags` if you trust this directory ``

Why: A test file used to be able to grant itself `--ffi` or `--allow-io` through a `// flags:` header. The header is now honoured only when the operator passes `--trust-test-flags`. A `// flags: --gc-env` header stays automatic, and an unknown flag in the header fails the test.

Before (rejected):

```
// expect: 3
// flags: --ffi
fn main() -> i64 { return 3; }
```

```
$ ember_cli test ft
not ok 1 - flags_ffi.ember (`// flags: --ffi` grants PERM_FFI; a test file cannot grant itself permissions: rerun with `ember test --trust-test-flags` if you trust this directory)

# 0/1 passed, 1 failed
```

After, with the operator's flag (passes):

```
$ ember_cli test ft --trust-test-flags
```

### 19. A host-map name needs a declaration in the module

Diagnostic:

- `'ghost' has a dispatch slot in the host's slot map but no function declaration of that name in this module; declare it, or build the slot map for this module with assign_script_slots`

Why and what to do: A name in the host's slot map for which the module has no function of that name is a hard error. Build the slot map from the module you compile with `assign_script_slots(Program&)` (`src/lifecycle.hpp`), which keys a top-level function by its name and a namespaced one only as `Ns::name`. The case is pinned by `tests/sema_fix_test.cpp`.

### 20. Entry shapes must be recorded and checked

Why and what to do: A host calls a script function through a fixed thunk, so it must check the declared shape first. `host_signature_ok` (`src/lifecycle.hpp`) is the check the shipped hosts use, and `entry_shape_of` (`src/engine.hpp`) summarizes a declaration as an `EntryShape`. The safe keyed host API fails closed: a slot with no recorded shape is never entered. Call `record_entry_shapes(inst, funcs)` on an identity instance, or set `ModuleCallable::host_shape` on a plan-built keyed record, before the first keyed call. Both are described in the comments above `record_entry_shapes` in `src/engine.hpp`.

### 21. Aggregate, slice and lambda globals need a typed globals layout

Diagnostic:

- `global 'NAME' is an aggregate/slice/lambda but the host wired no typed globals_offsets (no index*8 fallback for it)`

Why and what to do: A host that sized the globals block as `count * 8` is only sound for one-word globals; an aggregate, slice or lambda global laid out that way overlaps its neighbours and can run past the block, so it no longer compiles. Lay the block out with `compute_host_globals_layout` (`src/lifecycle.hpp`) and wire its offsets into the code generator's `globals_offsets` (`CodeGenCtx`).

### 22. Register the dispatch table size with the module

Why and what to do: `register_jit_module` and `register_jit_module_with_handles` (`src/module_linker.hpp`) take a trailing `dispatch_slot_count`, the number of entries in the dispatch table. The default of 0 publishes a count of 0, so a v5 IR cross-module call into that module fails validation closed. Pass the real count.

### 23. The slice analysis budget is a sema option

Diagnostic:

- `slice borrow/retain analysis exceeded its work budget ...`

Why and what to do: `sema()` takes a trailing `SemaLimits`; setting `SemaLimits::borrow_retain_steps` (0 means the default) raises or lowers the step budget of the slice borrow/retain analysis (`src/sema.hpp`). `SemaResult::borrow_retain_steps` and `SemaResult::borrow_retain_budget` report the steps spent and the budget the run used, so a host can measure before it raises the limit.

## Not covered here

Section 5 of the audit backlog also lists loader and validator checks,
resource caps, runtime semantics that now agree across backends, and new
public symbols. They are not covered with snippets here. Read it before
upgrading an embedder that loads `.em` files, drives the keyed API directly,
or runs scripts under a tight instruction budget:
[`audit/BACKLOG_2026-12-01.md`](audit/BACKLOG_2026-12-01.md), section 5.
