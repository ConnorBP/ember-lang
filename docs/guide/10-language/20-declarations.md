# Declarations

Ember has six kinds of declaration: `fn`, `struct`, `global`, `let`, `const`, and the `mut`
modifier that attaches to `let`. This page is the full reference for each of them, plus the built-in
function annotations (`entry`, `on_tick`, `event`, `on_reload`, `obf`, `obf_keyed`) and the
default-parameter-values feature. For what can go inside a function body (statements, control flow,
`defer`), see [30-statements.md](30-statements.md).

## Functions (`fn`)

`fn` declares a function: a name, typed parameters in parentheses and an optional return type.

```ember
fn name(param: type, param2: type) -> rettype {
    // body
}
```

The `-> rettype` clause is optional. Omit it for a void function:

```ember
fn log_startup() {
    print_string("starting up");
}
```

Every path through a non-void function must return a value; sema checks this for you at compile time.

```ember
fn add(a: i64, b: i64) -> i64 {
    return a + b;
}
```

Parameters are comma-separated `name: type` pairs. A parameter is a local variable that the function may change (`n = n + 1;`, `s.x = 4;`): a number, a struct or an array is a copy, so the caller's value stays as it was, while a slice parameter points at the caller's elements and a write through it (`v[0] = 6;`) is seen by the caller. `let` makes a variable that cannot change; there is no `mut` on a parameter. Structs **can** be passed by value across a function call boundary (shipped 2026-07-10). A struct ≤8 bytes is passed in one register; a struct >8 bytes uses the Win64 hidden-pointer by-value path. A native by-value arg is rejected only if its registered struct size exceeds 128 bytes. A fn can `return V3 { ... };` directly and pass a struct literal / struct-returning call as a by-value arg. A struct value may come from any expression of that struct type: a local, a field (`pr.a`), an element (`arr[i]`, `garr[next()]`, evaluated once), a ternary, a call, or a field of a call (`mk(4).pos`). It can be an argument, a nested field of a struct literal, or a `return` value, and it is always a copy: the callee writing its parameter never changes the source. The rules against a slice of a local outliving its frame apply to these shapes too. See `docs/spec/TYPE_SYSTEM.md` §12 + `docs/spec/CODEGEN_SPEC.md` §16.

```ember
struct Rect {
    width: f32;
    height: f32;
}

fn rect_area(r: Rect) -> f32 {
    return r.width * r.height;
}
```

### Default parameter values

A parameter can carry a default value:

```ember
fn greet(name: string, times: i64 = 1) -> string {
    return name;
}
```

A default value must be a bare literal (an int, float, bool, or string literal), not an arbitrary
expression. Writing `b: i64 = a + 1` is a compile error; only `b: i64 = 1` is allowed.

**Trailing-only rule:** once a parameter has a default, every parameter after it must also have one. A
required parameter cannot follow a defaulted parameter.

```ember
fn f(a: i64, b: i64 = 10) -> i64 { return a + b; }   // ok
fn g(a: i64 = 10, b: i64) -> i64 { return a + b; }   // compile error: 'b' has no default
                                                       // but follows a parameter that does
```

At a call site you may omit any trailing run of defaulted arguments; the compiler fills in the
missing ones for you.

```ember
f(5);       // b defaults to 10, same as f(5, 10)
f(5, 20);   // b = 20
```

## Structs

```ember
struct Name {
    field: type;
    field2: type;
}
```

Fields are separated by semicolons, not commas. Struct layout follows **Ember's tight-packed layout**: fields are placed in declaration order at consecutive offsets with no alignment padding and no trailing padding (the offset of each field is the sum of the previous fields' Ember sizes; `build_struct_layouts` in `src/sema.cpp`). This is **not** MSVC/C layout by default; use `@layout(c)` on a script struct (`docs/spec/TYPE_SYSTEM.md` §2) or an explicit host-mapped struct (`docs/spec/BINDING_API.md`) when C-compatible alignment and trailing padding are needed. Structs cannot
be self-referential (a field whose type is, directly or indirectly, the struct itself is a compile
error), and an empty struct is legal (size 0, align 1).

```ember
struct Point {
    x: i64;
    y: i64;
}

struct Pair {
    a: Point;
    b: Point;
}
```

### Field defaults

A field can have a default, written like a parameter default: a literal after the type. A struct literal that leaves that field out gets the default; a field you write wins, and `P {}` takes every default:

```ember
struct Ship { x: i64 = 0; y: i64 = 0; hp: i64 = 100; speed: f32 = 1.5f; alive: bool = true; }
fn launch() {
    let a = Ship {};                 // hp 100, speed 1.5, alive true, everything else 0
    let b = Ship { hp: 40, x: 8 };   // y, speed and alive from the defaults
}
```

The default is a bare literal of the field's type (a number, a negative number, `true`/`false`, or a string for a slice field), not an expression. A field with no default must still be written in every literal (`struct literal for 'Ship' is missing field 'hp' ...`). A variable declared without an initializer (`let s: Ship;`, a `global` with no `=`) stays all zero: defaults only apply to struct literals (and `new Ship { ... }`).

Structs do not carry methods in the declaration itself; methods only come from host-registered
`TypeBuilder` operator overloads on handle types. Only `@layout(c)` is supported on structs (natural field alignment and trailing padding).

## Globals

```ember
global name: type = literal;
```

A global's initializer is evaluated once at load time. Literals and constant expressions bake into the
global, and so does an initializer that names a `const` aggregate (`global g: i64[2] = Z;`, `Z[1]`,
`S.field`). Any other initializer (a call, another mutable global) is never evaluated: the global starts at
zero, the compiler warns, and `--strict-globals` turns the warning into an error. Assign such a global in
your `@entry` function.

A `const` is a global that cannot be assigned, and its initializer must fold to a constant. It may name
other consts, declared before or after it, in any namespace or import, and use `+ - * / %`, the bit and
shift operators, comparisons, `&&` and `||`, casts, a ternary with a constant condition, `sizeof`,
`offsetof` and `constexpr` calls with constant arguments. Values are computed at the declared type, so a
`u8` const wraps like a `u8` does at run time.

```ember
const A: i64 = 3;
const B: i64 = A + 1;
const MASK: i64 = (1 << A) | (1 << 2);
```

These are compile errors, each with the line and column of the const:

- a cycle (`const A: i64 = B; const B: i64 = A;`, or `const A: i64 = A + 1;`);
- an initializer that names a mutable `global`, calls a function that is not `constexpr` (or whose
  arguments are not constant), or is not otherwise a constant;
- a division or remainder by zero, or a signed `MIN / -1` at the type's width (which traps at run time);
- (in a `--debug` build) a signed `+ - *` or negation whose result overflows the const's type;
- a ternary whose condition is not constant (a float-to-integer cast always folds: it saturates, so
  `const Y: i64 = 1e30 as i64;` is `INT64_MAX`);
- a struct, array or opaque-handle const initialized by naming another value (`const Q: P = O;`, a
  field or element that names an aggregate) instead of a literal. A top-level `string` const takes a
  string literal; a non-empty string literal as a struct field or array element of a const is
  rejected, since only the top-level string is baked. An empty string `""` is allowed as a struct
  field.

### Zero-default globals

A global may omit its initializer. It then starts as all zero bytes whatever its type: `0`, `false`, `0.0`,
an empty slice, an empty list, every field of a struct zero. A hot swap keeps it and Reset zeroes it again.
A `const` always needs an initializer, and so does a global holding a fn handle or lambda.

```ember
global frame: i64;
global buf: u8[432];
global pool: Part[..64];
global pos: P;
```

### Repeat literals

`[v; N]` fills an array with `N` copies of `v`, in a `let` or a global initializer:

```ember
global lives: i32[8] = [3; 8];
global table: i64[4][2] = [[7; 2]; 4];
```

### Named-const sizes

An array size, a bounded-list capacity or a repeat count may be the name of an integer `const`
(optionally `ns::NAME`) instead of a literal. The const must be declared earlier in the source
text (imports are textual, so an earlier imported const counts); a forward reference, a
non-const global or a non-integer const is a compile error, as is a namespace size name whose own
`const` comes later in that namespace. The size always equals the const's run-time value: the
initializer is evaluated in the const's declared integer type, and a value that does not fit it
(`const B: u8 = A + 2` with `A = 255`) is rejected instead of wrapping.

```ember
const MAX_PARTS: i64 = 64;
const BUF: i64 = 16 * 27;
global parts: Part[..MAX_PARTS];
global buf: u8[BUF] = [0; BUF];
```

The name is replaced by its number at the point of use, so `Part[..MAX_PARTS]` is the same type
as `Part[..64]`. Changing the const therefore changes the type, and console hot swap resets that
global.

A plain `global` that cannot fold still starts at zero; the compiler warns, and `--strict-globals` makes it an error.

```ember
global g_proc: i64 = 0;
global g_addr: u64 = 0;
```

Annotations are not supported on globals.

## Locals: `let`, `mut`, `const`

Inside a function body you have several ways to introduce a local:

| Form | Mutability | Type | Initializer |
|---|---|---|---|
| `let x: type = expr;` | immutable | explicit | required |
| `let x = expr;` | immutable | inferred from `expr` | required |
| `let mut x: type = expr;` | mutable | explicit | required |
| `let mut x = expr;` | mutable | inferred from `expr` | required |
| `const x: type = expr;` | immutable, compile-time constant | explicit | required |
| `const x = expr;` | immutable, compile-time constant | inferred from `expr` | required |

```ember
fn scratch() -> i64 {
    let mut a: i64 = 10;
    let b = a * 2;          // bare let infers i64 from a * 2
    let mut c = a * 3;      // let mut infers i64 and allows reassignment
    const C: i64 = 100;

    a = a + 1;              // ok, a is mut
    a += 5;                 // ok, compound assignment is still assignment
    c += 1;

    return a + b + c + C;
}
```

Omitting `: TYPE` on a `let`, `let mut`, or `const` local infers the type from its initializer.
`let x = expr;` and `const x = expr;` are immutable; add `mut` (`let mut x = expr;`) when you need
to reassign the local. (The older `auto x = expr;` alias has been removed — use `let x = expr;`.)

Type-inferred `let`/`const` declarations always require an initializer; there is nothing to infer
from otherwise. Leaving one off is a compile error asking you to add either `: TYPE` or an
initializer.

### Type Inference Defaults for String Literals

When the initializer is a bare string literal (`"..."` or an f-string) and there is no explicit
`: TYPE` to adapt to - that is, a type-inferred `let x = "literal";` declaration - the inferred
type defaults to the `string` handle type, not `u8[]`. This is true even though a string literal
used in an explicitly-typed context can also convert to `u8[]` (see
[Types](10-types.md#string-literals-and-the-string-handle)); with no expected type at all to guide
that choice, `string` is the default because it is the far more generally useful type for "a
variable holding a string literal" - a `u8[]`-inferred local could not be passed to any native
expecting `string` (for example `print_string`) without an explicit `: string` annotation added
after the fact.

```ember
let name = "EMBER";            // inferred as string, not u8[]
print_string(name);            // works directly, no annotation needed

let greeting = "hello";        // same inference via bare let
let combined: string = greeting + " world";
```

If you actually want the `u8[]` slice form from a type-less local, give it an explicit type instead
of relying on inference: `let raw: u8[] = "raw bytes";`.

A top-level `const` is checked as a compile-time constant (a local `const` cannot size an array — declare array sizes as top-level `const`).

```ember
const SIZE: i64 = 8;        // top-level const
fn make_buf() {
    let buf: u8[SIZE] = [0; SIZE];
}
```

Loop-scoped locals follow the same rules and are common in `for` init clauses:

```ember
for (let mut i: i64 = 0; i < 10; i = i + 1) {
    // ...
}
```

See [30-statements.md](30-statements.md) for `for`, `while`, `do while`, `switch`, and the rest of
what can appear in a function body.

## Namespaces

`namespace Name { ... }` groups functions, structs, enums, globals, consts and `static_assert`s under a name. A
member is used from outside as `Name::member`, and the same spelling works in every type position, so structs and
enums declared in a namespace can be locals, parameters, return types, struct fields, globals, array or slice
elements.

```ember
namespace geo {
    struct P { x: i64; y: i64; }
    enum Kind : i32 { Flat, Tall }
    fn make(x: i64, y: i64) -> P { return P { x: x, y: y }; }
    fn kind(p: P) -> Kind { if (p.y > p.x) { return Kind::Tall; } return Kind::Flat; }
}

fn main() -> i64 {
    let p: geo::P = geo::make(2, 5);
    let k: geo::Kind = geo::kind(p);
    match (k) {
        geo::Kind::Tall => { return p.y; }
        _ => { return 0; }
    }
    return 1;
}
```

- Enum values are `Name::Enum::Variant` in expressions and `match` patterns.
- Inside `namespace M`, a bare `P` or `E::B` names `M::P` / `M::E::B` first and falls back to a top-level type of
  that name. There is no syntax to reach a top-level type that a same-named type in the current namespace
  shadows: rename one of them.
- Inside `namespace M`, a bare call `helper(x)` resolves a native first, then `M::helper`, then a top-level function.
  A lambda written inside `M` follows the same rule, so it can call its sibling functions by their bare names.
  `&f` inside `M` is the handle of `M::f` first and then of a top-level `f`, and `&M::f` from outside is
  the same handle, unless a linked module is named `M`, which keeps priority. When both `M::f` and a top-level `f`
  exist, the compiler warns at each bare use inside `M` that it means `M::f` (older versions called the top-level one);
  there is no syntax to reach the top-level `f` from inside `M` then: rename one of them.
- A namespace may be reopened later in the file or by an `import`, and two namespaces may each declare a type
  with the same name.
- Namespaces do not nest: `A::B::P` is an error.
- A `link "x" as m;` alias exposes functions only (`m::f()`); it cannot name a type.
- An unknown qualified name is a sema error (unknown type, unknown namespace or unknown enum variant).

## Imports

`import "path.ember";` at the top level textually includes another source file before parsing, as if its text
had been pasted at that point. The path is relative to the importing file. A file imported more than once (from
several places, or in a cycle) is included once. Imports are only the include mechanism:
organise names with namespaces.

Diagnostics keep pointing at the file you wrote. A parse, sema or warning message in any tool prints as
`path:line:col: message` with the original file and line (`lib/bad.ember:3:16: undefined name 'missing'`), and a
line in the main file after an import keeps its own line number. The column is shown when the compiler knows it.

## Annotations

An annotation is an at-sign followed by a name, optionally followed by parenthesized literal
arguments, attached directly above a function declaration:

```ember
@name
fn f() { }

@name("arg1", "arg2")
fn g() { }
```

Annotation arguments must be literals (int, float, bool, or string), same restriction as default
parameter values. Multiple annotations can stack on one function, one per line:

```ember
@obf("mba")
@obf_keyed
fn add_obf(a: i64, b: i64) -> i64 {
    return a + b;
}
```

Annotations attach to functions, except `@layout(c)` which is also accepted on `struct` declarations; they are not accepted on `global` or `enum` declarations.

A misspelled annotation is an error that names the nearest known one and its line, for example
`unknown annotation '@on_tik' on fn 'tick': did you mean '@on_tick'?`. A name that is far from every known one
(a tag only your host reads) is a warning that lists the known names.

### Built-in annotations

| Annotation | Meaning |
|---|---|
| `@entry` | Marks the function that runs once when the script loads. |
| `@on_tick` | Marks a function dispatched once per frame. |
| `@event(name)` | Marks a function as a handler for the named host event. |
| `@on_reload` | Marks a function that runs when the script is reloaded. |
| `@obf(...)` | Requests an obfuscation pass on the function body. |
| `@obf_keyed` | Emits a CPUID-keyed gate at function entry. |
| `@realtime` | Promises no allocation, locks or unbounded loops (audio and filter code). |
| `@noinline` / `@inline` | Asks the optimizer not to inline / to inline the function. |
| `@shader`, `@grid(w, h)` | Console shader functions and shader grids. |
| `@param`, `@plugin`, `@preset`, `@sidechain`, `@export` | Read by the plugin hosts. |
| `@land`, `@far`, `@wake` | Recognized lifecycle/placement tags. |

A console cart with neither `@entry` nor `@on_tick` gets the warning "no @on_tick function ... this cart does nothing";
the command line says `entry function 'main' not found` and names the nearest function or what to write.

`@entry` and `@on_tick` are the two you will use in nearly every script:

```ember
global g_proc: i64 = 0;

@entry
fn main() -> i64 {
    g_proc = ref_process(1234);
    return 1;
}

@on_tick
fn render() {
    let v: u64 = ru64(g_proc, 0);
    print_u64(v);
}
```

`@entry` runs once on load; returning a nonzero value signals success, zero signals abort. `@on_tick`
runs once per frame for as long as the script is active.

`@entry`, `@on_tick` and `@event(name)` functions are called by the host through a zero-argument
thunk, so sema requires them to take no parameters and to return `void`, `bool` or an integer type
(including a typed enum); any other shape is a compile error (`docs/LIFECYCLE.md` §2.1). A lambda
body or a coroutine body (a function that `yield`s) is never host-callable. Data an event handler
needs arrives through module globals the host writes before the call, or through host natives the
handler calls.

`@event(name)` binds a function to a specific host-fired event by name, for host integrations that
push discrete events instead of a per-frame tick. `@on_reload` binds a function that the host calls
when the script is hot-reloaded, the counterpart to setup done in `@entry`, useful for releasing or
re-acquiring resources across a reload.

`@obf` takes string literal arguments naming which obfuscation passes to apply to that function's
generated code:

```ember
@obf("mba")
fn mul_obf(a: i64, b: i64) -> i64 {
    return a * b + a;
}
```

- `@obf("mba")`: substitutes arithmetic with an equivalent mixed-boolean-arithmetic identity (for
  example, rewriting `add` as `x - (-y)`).
- `@obf("opaque")`: emits an always-taken opaque predicate wrapped around junk instructions.

`@obf_keyed` emits a CPUID-keyed gate at the start of the function, independent of `@obf`:

```ember
@obf_keyed
fn licensed_path() -> i64 {
    return 1;
}
```

`@obf` and `@obf_keyed` can be combined on the same function, and `@obf` can be repeated with
different arguments to stack passes:

```ember
@obf("mba")
@obf("opaque")
@obf_keyed
fn protected_calc(a: i64, b: i64) -> i64 {
    return a * b + a;
}
```

> **NOTE:** Annotation argument literals are still parsed as string tokens, so pass pass names as
> quoted strings: `@obf("mba")`, not `@obf(mba)`.
