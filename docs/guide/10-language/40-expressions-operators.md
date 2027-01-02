# Expressions and Operators

This page covers every operator and expression form in Ember: arithmetic, comparison, logical, and bitwise operators, the ternary operator, assignment and compound assignment, increment and decrement, casts, indexing, field access, method-call sugar, the array-to-slice view syntax, `sizeof`/`offsetof`, operator overloading, string concatenation, and f-string interpolation.

> **NOTE:** Ember does not publish a single precise operator-precedence table in this guide. Operators are grouped by category below. When in doubt about how two different categories of operator combine in one expression, use parentheses to make the grouping explicit rather than relying on memorized precedence.

## The Same-Type Rule

Most binary operators in Ember (arithmetic, comparison, bitwise) require both operands to be the exact same type. There is no implicit mixing of, for example, `i32` and `i64`, or `i32` and `f32`, inside a single operator expression. If you need to combine two different types, cast one of them explicitly with `as` (or rely on implicit widening where it applies; see below). This rule is checked by sema and a mismatch is a compile error, not a runtime conversion.

```ember
let a: i32 = 10;
let b: i64 = 20;
// a + b is a compile error: i32 and i64 are different types
let c: i64 = (a as i64) + b;
```

## Arithmetic Operators

`+`, `-`, `*`, `/`, `%`

Both operands must be the exact same type. The result type equals the operand type. Arithmetic happens at the declared width (there is no promotion: `i8 + i8` is an `i8`). In a release build (the default) a signed overflow wraps in two's complement. Under `--debug` an overflowing signed add, subtract, multiply, negation, `++`/`--` or `+= -= *=` traps `integer overflow` instead; unsigned arithmetic wraps in both modes. A typed enum with a signed backing (`enum E: i32`) is checked like its backing type, so `E::Big + E::One` traps under `--debug` too. A const or global initializer that overflows (including `-M` where `M` holds the type's minimum) or divides by zero is a compile error under `--debug` (division by zero and `MIN / -1` in every build), never a silently wrapped constant.

```ember
fn add_two(a: i32, b: i32) -> i32 {
    return a + b;
}

fn average(a: f64, b: f64) -> f64 {
    return (a + b) / 2.0;
}
```

`%` is integer remainder; it requires integer operands of the same type, same as the other arithmetic operators.

Integer division truncates toward zero and the remainder takes the sign of the dividend (as in C99): `-7 / 2 == -3`, `-7 % 2 == -1`, `7 % -2 == 1`. A zero divisor traps (`divide by zero`) in every build. A signed `MIN / -1` or `MIN % -1` at the operand's own width (`i8`, `i16`, `i32` or `i64`) traps `division overflow` in every build, and a constant one is a compile error. Unsigned division only traps on a zero divisor.

A unary minus applied directly to an integer literal is part of the literal, so `-9223372036854775808` is a valid `i64` literal and `-128 as i8` is `i8` MIN, in both modes; `-x` for an `x` holding the type's MIN is a real negation (wraps in release, traps under `--debug`).

## Comparison Operators

`==`, `!=`, `<`, `<=`, `>`, `>=`

Both operands must be the same type. The result is always `bool`. There is no "truthy" integer: Ember has no implicit conversion from an integer to `bool`, so you must write the comparison out explicitly.

```ember
let x: i32 = 0;
// if (x) { ... }        // compile error: i32 is not bool
if (x != 0) {             // correct
    print_i32(x);
}
```

`=` is not `==`: `if (x = 5)` is an error that says so, and `if (done = true)`, which is a `bool`, gets a warning (it is always true).

**Two texts** (`u8[]`: literals, views, the keys and texts of a map) and two `string` handles compare by their letters with all six signs. The order is
that of a dictionary of bytes: the first byte that differs decides (0 to 255, so capitals come before small letters and `"10"` before `"9"`), and a text
comes before every longer one that begins with it. Where the texts lie in memory plays no part, so it is the same on every device:

```ember
fn first_of(a: u8[], b: u8[]) -> u8[] { return a < b ? a : b; }
fn main() -> i64 {
    assert("apple" < "apples" && "Zebra" < "apple" && "" < "a");
    assert(first_of("plum", "fig") == "fig");
    return 0;
}
```

Comparing `n` letters costs `n / 16` budget units. Any other two views (`i64[]` and the like), two lambdas, two arrays and two structs do not compare as
a whole; the message says what to compare instead (see [Programs That Compiled Before](50-gotchas.md#programs-that-compiled-before)). Two function
handles (`&f` and `&g`) do compare.

## Logical Operators

`&&`, `||`, `!`

Logical operators take `bool` operands and produce a `bool` result. `&&` and `||` short-circuit: the right operand is not evaluated if the left operand already determines the result.

```ember
fn in_range(v: i32, lo: i32, hi: i32) -> bool {
    return v >= lo && v <= hi;
}

fn should_skip(ready: bool, cancelled: bool) -> bool {
    return !ready || cancelled;
}
```

Because `&&` and `||` short-circuit, it is safe to guard a call behind a condition on the left side:

```ember
fn is_positive_and_even(v: i32) -> bool {
    return v > 0 && (v % 2) == 0;
}
```

## Bitwise Operators

`&`, `|`, `^`, `~`, `<<`, `>>`

Bitwise operators only accept integer operands. The two operands of a binary bitwise operator (`&`, `|`, `^`) must be the same type, following the same-type rule. `~` is unary bitwise-not. For the shift operators `<<` and `>>`, the value being shifted and the shift amount do not need to match types: the shift amount can be any unsigned integer type. The shift count is taken modulo 64 whatever the width of the shifted value (not masked to the width as in C), and the result is truncated back to that width (an `i32` `1 << n` with `n` equal to 33 at run time is `0`; a constant count like that is a compile error); `>>` is arithmetic (sign-filling) for signed values and logical for unsigned ones. Shifts never trap, in either mode. A constant count of the value's width or more (`x << 64` for an `i64`, `b << 32` for an `i32`) is a compile error that names the width.

```ember
fn set_flag(flags: u32, bit: u32) -> u32 {
    return flags | ((1 as u32) << bit);
}

fn clear_flag(flags: u32, bit: u32) -> u32 {
    return flags & ~((1 as u32) << bit);
}

fn toggle_flag(flags: u32, bit: u32) -> u32 {
    return flags ^ ((1 as u32) << bit);
}
```

## Ternary Operator

`cond ? a : b`

The condition must be `bool`. Both arms must be the same type, there is no implicit widening between the two arms even if one would normally widen to the other in isolation, and neither arm may be `void`. The ternary operator is right-associative.

```ember
fn clamp_low(v: i32, lo: i32) -> i32 {
    return v < lo ? lo : v;
}

let mut label: i64 = score > 100 ? label_win : label_lose;
```

## Assignment and Compound Assignment

`=`, `+=`, `-=`, `*=`, `/=`, `%=`

Plain assignment requires the right-hand side to match the left-hand side's type (subject to the same implicit-widening rules that apply everywhere else). Each compound assignment form follows the same-type rule of its underlying binary operator: `x += y` requires `x` and `y` to be the same type, exactly as `x + y` would.

```ember
let mut total: i64 = 0;
total += 10;
total -= 3;
total *= 2;
total /= 4;
total %= 5;
```

## Increment and Decrement

`++`, `--` (prefix and postfix)

These apply only to integer lvalues: locals, struct fields, and indexed array/slice elements. Prefix returns the new (post-modification) value; postfix returns the old (pre-modification) value. Under `--debug` a signed `++`/`--` that overflows its type traps `integer overflow`; in release it wraps. Unsigned wraps always.

```ember
let mut i: u32 = 0 as u32;
i++;        // i is now 1, expression value is 0 (old value)
++i;        // i is now 2, expression value is 2 (new value)

let mut arr: i32[4] = [0, 0, 0, 0];
arr[0]++;   // increments arr[0] in place
```

## Casts and Implicit Widening

Ember distinguishes explicit narrowing casts from implicit safe widening.

**Explicit casts** use the `as` keyword. Use `as` for:

- Narrowing an integer type (`i64 as i32`, `u32 as u16`)
- Converting between signed and unsigned, same or different width (`i32 as u32`, `u8 as i64`)
- Converting between integer and float (`i32 as f64`, `u64 as f64`, `f64 as i32`, `f64 as u8`)

```ember
let big: i64 = 300;
let small: i32 = big as i32;

let signed: i32 = -1;
let unsigned: u32 = signed as u32;

let flag: bool = signed != 0;      // there is no `as bool` and no `bool as i32`: say what you mean
let as_int: i32 = flag ? 1 : 0;
```

`bool` takes part in no cast except to itself (`invalid cast from 'bool' to 'i32'`); write the comparison or the ternary.

**Float to integer is saturating**, the same in debug and release on every platform (x64, ARM64, the interpreter, and constant folding): the value is truncated toward zero, `NaN` becomes 0, and anything out of range clamps to the TARGET type's MIN or MAX (to 0 for an unsigned target). There is no trap and no undefined result.

| expression | result |
|---|---|
| `2.9 as i32`, `-2.9 as i32` | `2`, `-2` |
| `-0.5 as i32`, `-0.999 as u8` | `0`, `0` |
| `NaN as i32`, `NaN as u64` | `0`, `0` |
| `1e30 as i32`, `+Inf as i32` | `2147483647` |
| `-1e30 as i32`, `-Inf as i32` | `-2147483648` |
| `300.7 as u8`, `300.7 as i8` | `255`, `127` |
| `-1.0 as u32` | `0` |
| `1e30 as i64` | `9223372036854775807` |
| `1e30 as u64`, `1.8446744073709552e19 as u64` | `18446744073709551615` |

**Integer to float** rounds to nearest, ties to even, in one step, including for unsigned sources (`18446744073709551615 as f64` is `18446744073709551616.0`, not `-1.0`) and `i64 as f32`. `f64 as f32` rounds the same way and overflows to infinity; `f32 as f64` is exact.

**Implicit widening** happens automatically, no `as` needed, for safe same-kind conversions that cannot lose information:

- Signed integer widening: `i8` to `i16` to `i32` to `i64`
- Unsigned integer widening: `u8` to `u16` to `u32` to `u64`
- Float widening: `f32` to `f64`

```ember
fn takes_i64(v: i64) -> i64 {
    return v;
}

let small: i32 = 5;
// takes_i64(small) would be an error if i32->i64 were not implicit
let result: i64 = takes_i64(small as i64); // explicit is always fine too
```

Never implicit: int-to-float or float-to-int in either direction, int-to-bool or bool-to-int in either direction, any narrowing conversion, and struct-to-struct conversion (Ember uses nominal typing; there is no structural coercion between different struct types).

## Indexing

`arr[i]`, `slice[i]`

The index expression must be an integer type - signed or unsigned both work (`i32`, `u32`, `u64`, ...); sema only requires *some* integer type, not specifically an unsigned one.

```ember
let mut values: i32[8] = [1, 2, 3, 4, 5, 6, 7, 8];
let idx: u32 = 2 as u32;
let v: i32 = values[idx];
```

> Indexing **is bounds-checked**. `arr[i]` compiles to a single unsigned `cmp idx, len; jae .oob_trap` before the address computation, and an out-of-range index (including a negative signed index, which appears as a huge unsigned value under the unsigned compare) traps via `TrapReason::BoundsCheck` — a recoverable non-local unwind to the host, not undefined behavior. A compile-time-constant *literal* index into a fixed array of known size is checked at **compile time** instead (a sema error, zero runtime cost). A `const`-named index (e.g. `const N: u64 = 4; arr[N]`) is not folded by sema and instead traps at runtime — still not UB. Keeping indices in range is still good practice (the trap aborts the call). See `docs/spec/CODEGEN_SPEC.md` §9 + `docs/spec/SAFETY_AND_SANDBOX.md` §5.

```ember
const N: u64 = 4;
let arr: i32[4] = [10, 20, 30, 40];
let bad: i32 = arr[N];   // N is a const, not folded -> traps at runtime with TrapReason::BoundsCheck (not UB)
```

## Field Access

`struct_val.field`

Plain dot access reads or writes a field on a struct value.

```ember
struct Point {
    x: f32;
    y: f32;
}

fn move_point(p: Point, dx: f32, dy: f32) -> f32 {
    p.x += dx;
    p.y += dy;
    return p.x;
}
```

> **NOTE:** Structs **can** be passed by value across a function call
> boundary (shipped 2026-07-10): ≤8 bytes in one register, >8 bytes via the
> Win64 hidden-pointer by-value path, native by-value args up to 128 bytes.
> The earlier "Structs cannot be passed by value in this version" note in
> this guide is **false** — see `docs/spec/TYPE_SYSTEM.md` §12 +
> `docs/spec/CODEGEN_SPEC.md` §16.

## Method-Call Sugar

`obj.method(args)`

Ember desugars method-call syntax at sema time into an ordinary function call, with the receiver inserted as the first argument:

```ember
obj.method(args)
// is exactly equivalent to:
method(obj, args)
```

This is how native functions and handle types expose behavior (the sugar works on natives, callables, and builtins, not script-defined free functions). For example, a `string` handle's `string_length()` method call:

```ember
let report: string = "build finished";
let len: i64 = report.string_length();
// desugars to: string_length(report)
```

is really a call to the free function `string_length(report)`. There is no hidden `this` pointer or separate method-dispatch mechanism; it is purely a syntactic rewrite resolved at compile time.

## View Syntax (Array to Slice)

`arr[..]`, `x[a..b]`, `x[a..]`, `x[..b]`

`arr[..]` converts a whole fixed-size array (`T[N]`) into a slice (`T[]`) view over the same elements. The
range forms narrow an array or a slice to the elements from `a` up to (not including) `b`; either bound may be
left out (`a` defaults to 0, `b` to the length). The result always has exactly the slice type of the source, so
`s[1..3]` of an `i32[]` is an `i32[]` that borrows the same storage.

The bounds must satisfy `0 <= a <= b <= len`; otherwise the program traps with a bounds error (an array with
literal bounds is checked at compile time instead). `s[2..2]` is a valid empty slice. The base, `a` and `b`
are evaluated in that order, once each. `len(x)`, `x.len()` and `x.len` give the length as an `i64`.

```ember
fn sum_slice(s: i32[]) -> i32 {
    let mut total: i32 = 0;
    let mut i: i64 = 0;
    while (i < s.len) {
        total += s[i];
        i++;
    }
    return total;
}

fn sum_array() -> i32 {
    let values: i32[5] = [1, 2, 3, 4, 5];
    return sum_slice(values[..]) + sum_slice(values[1..3]);   // 15 + 5
}
```


### Evaluation order

Operands of a binary operator and the receiver, callee and arguments of a call are evaluated left to right, once each. An operand that has been evaluated keeps its value when a later operand assigns the same variable: `f(p, (p = q))` passes the old `p` as the first argument and `q` as the second, and `p == (p = q)` compares the old `p` with `q`.

## sizeof and offsetof

`sizeof(type)` and `offsetof(struct_type, field)` are both compile-time constants of type `u64`, folded by the compiler.

```ember
struct Entity {
    id: u64;
    health: f32;
    flags: u32;
}

const ENTITY_SIZE: u64 = sizeof(Entity);
const HEALTH_OFFSET: u64 = offsetof(Entity, health);
```

`offsetof` only works on struct types, and the named field must actually exist on that struct; referencing a nonexistent field is a compile error.

## Operator Overloading

Handle types and struct types can have operators registered against them on the host side (via `TypeBuilder`), covering the arithmetic, comparison, and bitwise operators, plus unary minus and unary `!`. From script code these overloads are used exactly like the built-in operators:

```ember
let a: vec3 = vec3_new(1.0, 2.0, 3.0);
let b: vec3 = vec3_new(4.0, 5.0, 6.0);
let sum: vec3 = a + b;      // resolves to the registered vec3 + vec3 overload
let eq: bool = a == b;      // resolves to the registered vec3 == vec3 overload
```

> **WARNING:** Operator overload resolution is static, decided by sema at compile time from the operand types, never a runtime virtual dispatch. There is no way for two different runtime "kinds" of the same handle type to resolve an operator differently; the overload used is fixed once the types are known at compile time. If no overload is registered for a given operator and pair of operand types, it is a compile error, not a fallback to some default behavior.

## String Concatenation

String literals and string handles both support `+` through the registered `plus` overload on the string type. You can mix literals and handles freely on either side.

```ember
let name: string = "EMBER";
let greeting: string = "Hello, " + name + "!";
let both_literals: string = "foo" + "bar";
```

A bare string literal implicitly converts to a string handle when used where a string handle is expected, such as either side of a `+` against a string, so you never need to manually construct a handle from a literal before concatenating.

## F-String Interpolation

`f"...{expr}..."`

An f-prefixed string literal can contain `{expr}` placeholders. At compile time, an f-string desugars into a chain of formatting calls and evaluates to a `string` handle.

```ember
fn describe(name: string, hp: i32) -> string {
    return f"{name} has {hp} HP remaining";
}

let count: u32 = 3 as u32;
let msg: string = f"retry {count} of {3 as u32}";
```

Any expression valid in that scope can appear inside the braces, including field access, method calls, and arithmetic:

```ember
struct Vec2 {
    x: f32;
    y: f32;
}

fn report_position(p_x: f32, p_y: f32) -> string {
    return f"position: ({p_x}, {p_y})";
}
```

### Format specs: `{value:spec}`

A placeholder can carry a format after a colon: `[<|>][0][width][.digits][type]`.

```ember
let x: f64 = 3.14159;  let n: i64 = 255;  let d: Dir = Dir::East;
f"{x:.2}"      // 3.14        decimals for a float (0 to 12)
f"{n:x}"       // ff          x lower hex, X upper hex, b binary, o octal
f"[{n:>6}]"    // [   255]    width 6; numbers align right, text left, or choose < or >
f"[{n:08}]"    // [00000255]  0 pads an integer with zeros
f"{d:?}"       // East        the variant name of a typed enum (`{d}` still prints the number)
```

The spec turns into calls of the `string` extension's existing formatters, so an f-string without a spec costs exactly what it did. `{n:>}` with an alignment and no width is an error (`{n:>8}`). A spec the compiler does not understand, or one that does not fit the value (`{n:.2}` on an integer, `{n:?}` on a non-enum), is an error that says what to write instead. A ternary's `:` inside the braces is not taken for a spec. Like every f-string, specs need the `string` extension and are not available in console carts.

## See Also

- [Types](10-types.md) for the primitive, struct, array, slice, and handle types that these operators act on.
- [Declarations](20-declarations.md) for `let`, `const`, and `mut`, which control what an lvalue's mutability rules are for assignment and increment/decrement.
- [Gotchas](50-gotchas.md) for common mistakes with the same-type rule, unsigned indexing, and operator overload resolution.
