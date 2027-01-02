# Gotchas

This page collects the places where Ember will surprise someone coming from C, C++, or a similar systems language. None of these are bugs. Each one is a deliberate design decision, usually made for safety or to keep the v1 implementation tractable. Read this page once before you write your first non-trivial script, then come back to it whenever the compiler tells you something you did not expect.

## No Raw Pointers

Ember has no pointer type at all. There is no `T*`, no address-of operator, no pointer arithmetic. The only form of indirection in the language is the slice, `T[]`, a two-word value of pointer and length that the compiler and runtime manage for you.

> **WARNING:** If you reach for `&x` or try to declare a `T*` parameter out of habit, there is nothing to reach for. Ember has no address-of operator and no pointer type. Redesign the function to take a slice (`T[]`) or separate scalar parameters instead.

```ember
fn sum(values: i64[], count: u64) -> i64 {
    let mut total: i64 = 0;
    for (let mut i: u64 = 0; i < count; i += 1) {
        total = total + values[i];
    }
    return total;
}
```

There is no way to take the address of a local, a field, or an array element. If you need to share mutable state across calls, pass a slice into the function and let it write through the slice; that is the only indirection primitive you get.

## Indexing Is Bounds-Checked At Runtime

> **CORRECTED (2026-07-11):** this section previously claimed indexing is not
> bounds-checked. That was **false**. Slice and fixed-array indexing **are
> bounds-checked at runtime**: `arr[i]` compiles to a single unsigned
> `cmp idx, len; jae .oob_trap` before the address computation, and an
> out-of-range index (including a negative signed index, which appears as a
> huge unsigned value under the unsigned compare) traps via
> `TrapReason::BoundsCheck` — a recoverable non-local unwind to the host, not
> undefined behavior. A compile-time-constant literal index into a fixed array
> of known size is checked at **compile time** instead (variable and named
> `const` indices check at runtime). See `docs/spec/CODEGEN_SPEC.md` §9 +
> `docs/spec/SAFETY_AND_SANDBOX.md` §5.

```ember
let mut buf: i64[4];
buf[0] = 1; buf[1] = 2; buf[2] = 3; buf[3] = 4;
let idx: i64 = 10;
let bad: i64 = buf[idx]; // traps at runtime with TrapReason::BoundsCheck (literal buf[10] is a compile error)
```

An index can be any integer type, signed or unsigned, sema only requires it to be *some* integer type. There is no requirement to use an unsigned type for indexing, that is a convention some example scripts follow, not a rule the compiler enforces.

## Handle Types Are Opaque

`vec2`, `vec3`, `vec4`, `quat`, `mat4`, `string`, and the generic array handle are not structs you can peek inside. Each one is an opaque `i64` handle to host-owned memory. The script never sees the bytes behind the handle and never manages its lifetime; that is entirely the host's job.

> **WARNING:** You cannot read or write the fields of a handle type directly, there is no `.x` on a `vec3` unless a host-registered accessor function or operator overload exposes it. Treat every handle as a black box and go through the registered API.

```ember
let v: vec3 = vec3_new(1.0, 2.0, 3.0);
let x: f32 = vec3_x(v);
```

Because a handle is just an `i64` under the hood, do not cast it `as i64` expecting to inspect a memory address or reinterpret it. The value is meaningless to the script; only the host side knows what it points to.

## Defer Runs on `throw`, Not on a Trap

`defer` runs at scope exit, in LIFO order, on `return`, `break`, `continue`, normal fallthrough, and when a `throw` carries control out of the block. That includes throws from called functions: every function the thrown value passes through runs its pending defers, and so does the `try` body that catches it, all before the `catch` body starts. An uncaught `throw` also runs every pending defer before the script stops with an unhandled-throw trap.

> **WARNING:** A trap is not a `throw`. A division by zero, an out-of-bounds index, a failed `assert_eq_*`, or running out of budget or call depth unwinds straight to the host without running any pending `defer`, and `catch` cannot intercept it. Do not rely on `defer` for cleanup that must survive a hard trap (for example releasing a host-side lock or handle).

```ember
fn risky(divisor: i64) -> i64 {
    defer print_string("cleanup ran");
    if (divisor < 0) { throw divisor; }   // prints "cleanup ran", then the caller's catch runs
    return 100 / divisor;                 // divisor == 0 traps: "cleanup ran" never prints
}
```

Two details to know: a `defer` that itself throws replaces the value in flight, and the other pending defers still run; and a defer outside the `try` body of the function that catches stays pending until its own block exits.

## A Non-Empty Switch Case Must End

A `case` with statements in it must end in `break`, `return` or `continue`, or in an `if`/`else` whose branches all end that way. A case that just reaches the closing brace is the compile error `nonempty switch case must end with break, continue, or return ... implicit fallthrough is not allowed`, so a forgotten `break` is caught for you. Only an empty label shares the next case's body.

```ember
switch (code) {
    case 1: print_string("one"); break;
    case 2:
    case 3: print_string("two or three"); break;
    case 4:
        if (ready) { return 1; } else { return 2; }
    default: print_string("other"); break;
}
```

## A Switch Ends the Function Only With a default

A `switch` with a `default` clause whose every case returns satisfies the return-path analysis; so does a `match` with an unguarded `_` (or an exhaustive `bool` / typed-enum `match` where the enum has a variant `0`) whose arms all return. A trailing `return` after it is still accepted but not needed.

> **NOTE:** Sema cannot always prove a path returns. An enum value made by arithmetic can be none of its variants, so an exhaustive `match` over it can still run off the end of the function. That is a run time trap with its own reason, `missing return`, and the message names the function: `missing return in function 'season_name'`. Add a `_ =>` arm (or a final `return`) to give that case a value.

> **WARNING:** A `switch` without a `default`, a case that leaves with `break`, a guarded `match` arm, or an empty last case still leaves a path that does not return, and sema reports the missing return.

```ember
fn classify(code: i64) -> i64 {
    switch (code) {
        case 0: return 10;
        case 1: return 20;
        default: return -1;
    }
}
```

## Operator Overloads Resolve Statically

Operator overloads for handle and struct types are registered host-side through `TypeBuilder`, and sema resolves them statically at compile time based on the operand types. There is no runtime virtual dispatch, and no way for a script to intercept or override an operator at runtime.

> **WARNING:** Do not expect operator resolution to change based on runtime values. `a + b` is bound to one specific host function at compile time, chosen purely from the compile-time types of `a` and `b`. If no matching overload is registered for that exact type pair, it is a compile error, not a fallback to some default behavior.

```ember
let result: string = "score: " + string_from_i64(points);
```

The `+` above is resolved at compile time to whichever overload was registered for `(string, string)`. If you pass a type pair that was never registered, for example adding a `vec3` to a `quat` when no such overload exists, the compiler rejects it before the script ever runs.

## Structs Can Be Passed By Value Across a Call Boundary

> **CORRECTED (2026-07-11):** this section previously claimed structs cannot
> cross a call boundary by value. That was **false**. Structs **can** be
> passed by value and returned by value (shipped 2026-07-10): a struct ≤8
> bytes is passed in one register; a struct >8 bytes uses the Win64
> hidden-pointer by-value path (caller allocates, passes a pointer in the
> first arg slot, callee fills it). A native by-value arg is rejected only if
> its registered struct size exceeds 128 bytes. A fn can `return V3 { ... };`
> directly and pass a struct literal / struct-returning call as a by-value
> arg. See `docs/spec/TYPE_SYSTEM.md` §12 + `docs/spec/CODEGEN_SPEC.md` §16.

```ember
struct Point { x: f32; y: f32; }

fn distance(a: Point, b: Point) -> f32 {   // structs by value — works now
    let dx: f32 = b.x - a.x;
    let dy: f32 = b.y - a.y;
    return sqrt(dx * dx + dy * dy);
}

let a: Point = Point { x: 0.0, y: 0.0 };
let b: Point = Point { x: 3.0, y: 4.0 };
let d: f32 = distance(a, b);
```

## No Implicit Int-to-Bool

An integer is never a valid condition on its own. `if (x)`, `while (x)`, and the ternary condition all require an actual `bool` expression; there is no "0 is falsy, anything else is truthy" rule anywhere in the language.

> **WARNING:** Writing `if (count)` where `count` is an integer does not compile. You must write the comparison out explicitly, `if (count != 0)`, every time.

```ember
let count: i64 = get_item_count();
if (count != 0) {
    print_string("has items");
}
```

The same applies to loop conditions and the ternary operator's condition. There is no `as bool` cast: write the comparison (`x != 0`).

## No Implicit Int-Float Conversion

Arithmetic and comparison operators require both operands to be the exact same type. Mixing an integer and a float in the same expression, even something as small as `i64` plus `f64`, is a compile error, not a silent promotion.

> **WARNING:** `1 + 2.0` does not compile if the `1` is inferred as an integer type and `2.0` as a float type. Cast one side explicitly with `as`, for example `(1 as f64) + 2.0`.

```ember
let count: i64 = 5;
let average: f64 = (count as f64) / 3.0;
```

This also applies to comparisons: comparing an `i64` against an `f64` directly does not compile, cast first. Only the numeric widening conversions (`i8` to `i32` to `i64`, `f32` to `f64`, and the unsigned equivalents) happen implicitly; crossing between the integer and floating-point families always needs an explicit `as` cast.

## Programs That Compiled Before

Since January 2027 the compiler refuses three things that it used to accept, because they did something else than they said:

- **`==`, `!=`, `<` and the others on two views** that are not texts (`i64[]`, `f32[]` and the like), and **on two lambdas**. They compared where the
  two lie in memory: two views of equal numbers were "not equal", and `a[0..1] == a[0..4]` was true. Compare the lengths and then the elements:

```ember
fn same(a: i64[], b: i64[]) -> bool {
    if (len(a) != len(b)) { return false; }
    for (i in 0..len(a)) { if (a[i] != b[i]) { return false; } }
    return true;
}
```

  For lambdas keep a number or an enum beside each that says which one it is, and compare that; or use function handles (`&f`), which do compare.
  Two texts (`u8[]`) compare by their letters, as you would expect.
- **An index that moves what it looks into:** `rooms[0].items[spawn()] = 5` where `rooms` is a growable list (or a map) and `spawn`, or anything it
  calls, makes `rooms` longer or takes a key out of it. The element was found before `spawn` ran, so the 5 was lost. Work the index out first:

```ember
let i = spawn();
rooms[0].items[i] = 5;
```

## Reading a Compiler Message

A message says what is wrong, where (`file:line:col`) and, where the compiler can tell, what to write instead.

- One mistake gives one message. A name that is not defined is reported once; the expressions that use it stay quiet
  (no "got void" behind it), so fix the first message and recompile.
- A type mismatch names both types and the conversion: `let type mismatch (u8 = i64); write `x as u8` to convert`,
  an integer literal into a float says to write `1.0`, a float into an integer says it is cut toward zero, an integer
  for a `bool` says to write `x != 0`.
- An unknown name, function, field or struct says the nearest one in scope: `undefined name 'spead'; did you mean 'speed'?`.
  Built-in functions (natives) are in the list. A name that is a function says to call it or take `&name`.
- A misspelled annotation (`@on_tik`) names the nearest known one.
