# ember - type system spec

Detail doc for ../planning/DESIGN.md Section 2. Formalizes the shipped v1 types, Ember
layout, conversions, and ABI limits; future extensions are labeled inline.

## 1. Primitive types

| Type | Width | Align | Notes |
|---|---|---|---|
| `bool` | 1 byte | 1 | Stored as 0/1. Any nonzero read from host memory via a binding is *not* implicitly truthy  -  only script-produced bools are guaranteed 0/1; a `bool` field read from a host struct is the host's responsibility to keep canonical (documented requirement in BINDING_API.md, not enforced by codegen  -  enforcing it would cost a normalize-on-every-read branch we don't want). |
| `i8/i16/i32/i64` | 1/2/4/8 | = width | Two's complement. Signed `+ - *`, unary `-`, `++`/`--` and `+= -= *=` wrap in a release build and trap `IntegerOverflow` under `--debug` (Section 7.1, `CODEGEN_SPEC.md` Section 10). |
| `u8/u16/u32/u64` | 1/2/4/8 | = width | Wraparound always defined, in release and in `--debug`. |
| `f32` | 4 | 4 | IEEE-754 binary32. |
| `f64` | 8 | 8 | IEEE-754 binary64. |
| `void` | 0 |  -  | Return-type only. Not a value type  -  cannot declare a `void` variable/field/param. |

Float literals are `digits . digits` with an optional exponent after the fraction or
after plain digits: `1.5`, `1e9`, `1.5e3`, `2.5E-3`, `6.02e+23` (an exponent may follow a
fraction). A `.` directly before the exponent is also a float: `1.e3` is `1000.0`
(the fraction digits are optional: `1.` is a float unless it is the `..` slice token).

No `char`/`wchar` distinct type in v1 - text is `u8` byte slices (character
literals `'A'` are `IntLit` tokens typed `u8` by default unless the context
wants another integer type, supporting `\n \t \r \\ \' \" \0 \xNN`). String
literals come in two forms: `"..."` (regular form, supporting escapes
`\n \t \r \\ \" \0 \xNN`) and `r"""..."""`
(triple-quoted raw strings — no escape processing, may span lines; the lexer
produces a `RawStringLit` token whose bytes are used verbatim). Both produce a
`slice<u8>` value at the type level (the owned `string` handle is a separate
extension type, see the string extension + §11.7). No arbitrary-width integers, no `usize`/pointer-sized integer
type exposed to script (slices carry length as `i64` explicitly,
avoids "is usize 32 or 64 bit" ambiguity entirely).

## 2. Struct layout

Two layout modes, chosen per struct at declaration:

- **Host-mapped struct** (declared via `TypeBuilder`/`StructBuilder`
  from the native side, BINDING_API.md Section 4): every field has an
  explicit byte offset supplied by the host (`offsetof` in the real
  C++ struct). Script sees exactly the host's layout, including any
  padding - script cannot declare a *new* field on a host-mapped
  struct, only reference the ones registered. Total size is also
  supplied by the host (`sizeof` of the real struct), not computed by
  ember.
- **Script-declared struct** (a `struct Foo { ... }` written directly
  in Ember source, no host backing): by default, fields are **tightly packed in
  declaration order**, with no alignment gaps or trailing padding. Nested
  structs and fixed arrays contribute their recursively resolved Ember size.
  This is Ember layout, not MSVC/C host layout. Native by-value aggregate
  arguments are supported through **128 bytes** (sema rejects a native
  by-value arg whose registered struct size exceeds 128 bytes — enough for
  Mat4 = 64 bytes with room for larger; `reject_large_native_aggregate` in
  `src/sema.cpp`); ≤8 bytes go in one register, >8 bytes use the Win64
  hidden-pointer by-value path. Large aggregate returns use the tested
  hidden-return path.
- **Opt-in C-compatible layout (`@layout(c)`, GA-LANG-17)**: script structs
  annotated with `@layout(c)` compute natural field alignment and trailing
  struct padding per C ABI rules (primitives align to their size; arrays align
  to element alignment; slices and `*T` align to 8; nested `@layout(c)` structs
  contribute their alignment, while default packed structs have alignment 1).
  `sizeof`/`offsetof` (compile-time and runtime), global initializers, and
  value copies reflect the aligned offsets and padded size. Packed remains the
  default; `@layout(packed)` is rejected as redundant. Unknown `@layout(...)`
  names, wrong arity, non-identifier arguments, duplicates, and `@layout` on
  enums/functions/globals are compile errors. Pinned by
  `tests/lang/valid_layout_c.ember`.
- **Nested structs**: allowed, computed recursively with the rule
  above. Direct **by-value self-referential structs** (infinite size) are a
  compile error; indirect recursion is supported via managed GC references
  `*T` (8 bytes, `new`/`delete`/`null`; see `src/sema.cpp`).
- **Empty struct** (`struct Empty {}`): size 0, align 1 - allowed
  (useful as a marker/tag type for annotations or generic-free
  polymorphism substitutes), but a size-0 struct as a *value* passed
  by-value to a native function is documented as UB-free-but-
  implementation-defined (Win64 ABI doesn't define zero-size
  by-value params meaningfully) - sema rejects passing an empty struct
  by value across the native boundary specifically (BINDING_API.md
  Section 6), script-to-script is fine (it's just a zero-size frame slot,
  no call-boundary ambiguity).

## 3. Fixed arrays

`T[N]` where `N` is a compile-time constant: an integer literal or the name of
an integer `const` global declared earlier (§16.9). There are no general
`const` expressions here beyond what §16.9 folds.
- Layout: `N` contiguous elements of `T`, each at `i * sizeof(T)`
  (`sizeof(T)` is the tightly packed Ember size for a script struct).
- `N == 0` is a compile error (a zero-length fixed array has no
  sensible use - if a variable-length empty case is needed, that's
  what slices are for).
- Fixed arrays are always **value types**: assigning a fixed-array
  variable to another copies all `N` elements (memcpy-equivalent, one
  `rep movsb`-style loop or a sequence of plain loads/stores if `N` is
  small and known - codegen picks a fixed unrolled copy for `N <= 8`
  elements-of-machine-word-size-or-less, else emits a compact copy
  loop; see CODEGEN_SPEC.md, this is a lowering detail not a new
  instruction class). Passing a fixed array *by value* to a **script**
  function (direct or recorded fn handle) uses the hidden-pointer aggregate
  ABI across ThinIR (x86-64, ARM64, interpreter), the Win64 tree-walker, and
  WASM (GA-LANG-10 Slices B & C, `CODEGEN_SPEC.md` §16.3) — script semantics
  are pass-by-value and the caller/callee copy as needed. Passing a fixed array
  by value to a **native** function is rejected by sema
  (`reject_fixed_array_native_arg`).
- Indexing a fixed array with a compile-time-constant index is
  bounds-checked at compile time, zero runtime cost
  (CODEGEN_SPEC.md Section 9). Runtime index still bounds-checked at runtime
  against the known-at-compile-time `N` (the `len_reg` in the
  bounds-check sequence is simply the immediate `N`, so this compiles
  to `cmp i_reg, N_imm; jae trap` - one immediate compare, cheaper
  than the slice case which needs an actual length load).
- **Repeat literal** `[v; N]` (typed containers phase 1): `let a: i64[8] = [0; 8];`
  builds a fixed array of `N` copies of `v`. `N` is a positive literal. See
  §12.1 and §16.
- **for-each over a fixed array.** `for (x in arr)` iterates a fixed-array
  variable path directly (no `arr[..]` view needed); it is an index loop over the
  constant `N`, and `x` is a mutable copy of each element. See §13.2 and §16.
- The bounded list `T[..N]` (§16) is the variable-length sibling of this type:
  same storage, plus a `len` word.

## 4. Slices

`slice<T>` (spelled `T[]` in source, e.g. `i32[]`, `Vec3[]`) is a
two-word value: `{ T* ptr; i64 len; }`, always passed and stored as
that pair - never a single pointer. This is the **only** way script
code can reference a variable-length or host-owned range of memory;
there is no separate raw-pointer type (../planning/DESIGN.md Section 5 requirement,
enforced structurally here: the grammar has no pointer-dereference or
pointer-arithmetic syntax at all, so there's nothing to type-check
against - it's not "pointers exist but are checked," pointers as a
script-visible concept simply don't exist).

- **Construction**: a slice value can only be produced by:
  1. A native binding handing one back (return type `slice<T>` from a
     `NativeFn`, or an `iterable`-style TypeBuilder registration  - 
     BINDING_API.md Section 4).
  2. Taking a slice-view of a fixed array (a local, or a global) via
     `arr[..]` syntax (produces `{ &arr[0], N }`) - this is the *only*
     address-of-like operation in the language, and it's restricted to
     view forms of an existing array or slice: the whole-array view
     `arr[..]` and the sub-range views `x[a..b]`, `x[a..]`, `x[..b]`
     (below).
  2a. **Sub-slicing** `x[a..b]`, `x[a..]`, `x[..b]` on a slice or a fixed
     array. The result has *exactly* the source's slice type (`T[]`, with
     the same const/escape rules as `arr[..]`; a fixed array yields
     `T[]`), so it needs no new type and no new rules. Bounds: the
     indices are integers of any width and the rule is
     `0 <= a <= b <= len` (`a` defaults to 0, `b` to `len`); a violation
     traps `BoundsCheck` (a negative index is out of range, not
     wrapped). A zero-length result (`a == b`, including `a == len`) is
     valid. When `x` is a fixed array and every bound is a literal, the
     range is checked at compile time and a bad range is a sema error with
     no runtime check. Evaluation order is the base, then `a`, then `b`;
     all three are evaluated once. The result borrows the base's storage
     and inherits its escape/borrow status: a sub-slice of a stack local
     is stack-derived and obeys the same slice-escape rules as `arr[..]`
     (it cannot be returned, stored in a global or struct that outlives
     the frame, or retained by a native).
  2b. **Length** `len(x)`, `x.len()` and the `.len` pseudo-field give the
     element count as an `i64` for a slice (a load of the length word),
     a fixed array (the compile-time constant `N`) and a string literal
     (its byte length). For a fixed array or string literal it folds in
     constant contexts (global initializers, `static_assert`, array
     indices, `constexpr fn`; array sizes take an integer literal or a named integer const, §16.9); a slice's `.len` is a runtime value and is
     rejected in a global initializer. `.len` is read-only: assigning,
     compound-assigning or `++`/`--` is a sema error. `len` applied to
     anything else (a struct, an `i64` handle) is an error. Shadowing:
     a user `fn len`, a native named `len`, or a callable-typed
     variable named `len` takes over the name `len(...)` in that
     function (the rule is function-wide, not scope-aware); a non-callable
     local or global named `len` does not. The receiver form `x.len()` is
     always the length: a script's own `fn len` (or native) takes over
     only the plain call `len(x)` (a callable-typed local or struct field
     named `len` still keeps `x.len()` out of the rewrite). A struct with a real field
     named `len` keeps `.len` meaning that field.
  3. A field of a host-mapped struct declared with slice type
     (host lays out `{ptr, len}` at a known offset matching this
     exact 16-byte representation - documented ABI requirement on the
     host side, BINDING_API.md Section 4).
- **Lifetime**: a slice is *never* an owning reference. Script cannot
  outlive the memory it points into by construction (a fixed-array
  view's underlying array is either a still-live local in the current
  call chain, or came from a native call whose contract is "valid for
  at least the duration of this call" - v1 does **not** attempt
  static lifetime checking à la Rust borrow-checking; this is
  explicitly a documented trust boundary, not a soundness hole we're
  pretending doesn't exist: BINDING_API.md and SAFETY_AND_SANDBOX.md
  both state that native functions returning slices are trusted to
  return memory that outlives its use, same trust level as any
  AngelScript/the surveyed native-JIT language native binding).
- **Returning and storing slices.** A slice that points into a frame dies
  with the frame, so sema rejects every way a frame-backed slice could
  outlive it: `return`, a store into a global (or into a field or element of
  one, or through a slice), and passing it to a callee that retains it. The
  legal ways to hand a slice to a caller, or to keep one past the call, are:
  1. **A slice parameter**, returned or forwarded as it came in
     (`fn pick(s: i64[]) -> i64[] { return s; }`). The result is exactly as
     long-lived as the argument, so a caller that passes a view of its own
     stack array cannot return or store the result in turn.
  2. **A slice global** (`global CUR: i64[] = [0];`, then `return CUR;`).
  3. **A view over a global array**: `return TABLE[..];`, or storing it
     (`CUR = TABLE[..];` in a function body). The array lives in the globals
     block, which outlives every frame. The rule is exact: the viewed
     expression must be a by-value fixed array reached from a global name
     through struct fields and fixed-array elements (`PAD.data[..]`,
     `ROWS[i].cells[..]`, `GRID[..][2][..]`), and that name must not be
     shadowed at that point by a local, a parameter or a lambda capture of the
     same name (for a `let` alias, a same-named binding anywhere in the
     function counts, because the alias analysis is flow-insensitive). A
     view of a local fixed array, of a by-value array
     or struct parameter (a copy in the callee's frame), of a local copy of
     a global (`let a = TABLE;`), or of an element reached through a slice
     stays a stack view and is rejected. A `let` alias of a global view
     (`let v = TABLE[..]; return v;`) is accepted, and an alias that may
     also hold a stack view on some path is rejected.
  4. **A slice returned by a native**: host-owned memory, trusted to outlive
     the call (see the trust note above).
  5. **The caller-buffer idiom**: the caller owns the storage and the callee
     fills it (`fn fill(out: i64[]) { out[0] = 1; }` called as
     `let b: i64[3]; fill(b[..]);`).

  A slice array literal (`return [1, 2, 3];`) is NOT in the list: its
  elements live in a temporary in the current frame, so returning it is a
  compile error ("cannot return a slice/view derived from a stack local"),
  and so is storing it in a global. The error text names the idioms above,
  and `../MIGRATING_AUDIT_2026-12.md` section 1 has before/after snippets.
  Array literals are frame temporaries; only views over global arrays changed
  (a global's own storage is not a frame temporary).
- **No views of GC storage.** A view (`B[..]`, `B[a..b]`, `B[a..]`, `B[..b]`) of a
  fixed array `T[N]` or a bounded list `T[..N]` is a compile error when the
  array or list is stored inside a GC object (something reached through `new`).
  The place is "in GC storage" (`gc_storage`) when it is:
  - a dereference `*x`;
  - a field `x.f` where `x` is a `*S` (auto-deref), or where `x` is itself in
    GC storage (`o.arr`, `(*o).arr`, `o.inner.arr`);
  - an element `x[i]` of a fixed array, a list or a view whose base is in GC
    storage (`(*p)[1].arr`, `GRID[i].cells` when `GRID` is in GC storage); an
    element of a slice is never GC storage, because no slice may point into
    the GC heap under this rule;
  - a view `x[..]` of such an array or list, or either arm of a ternary
    (`(c ? *p : a)[..]`).
  Identifiers, calls and literals are not GC storage by themselves, but
  `mk().arr` and `*mk()` are still caught through the field and deref cases.
  Views of slices (`s[1..]`, `h.s[1..]`) are never rejected.

  *Why:* a view is two words and not a GC root, and its pointer is an interior
  pointer the collector does not recognize; `delete` frees the object at once,
  so the view would dangle after `p = null` plus a collection, or after
  `delete p`. *Exemption:* a BOUNDED view (`[..n]`, `[a..]`, `[a..b]`) that is the direct
  base of an index (`p.a[..5][4]`, and the compiler's own lowering of `pop(*q)`,
  which always carries a bound) never outlives the statement and the lowering
  roots the base across it, so it is allowed. The plain full view `p.a[..][i]` is
  NOT exempt (the lowering does not root it): index the array directly
  (`p.a[i]`). `pop(L)[..]`, `L.pop()[..]` and `pop(L).field[..]` are classified
  through the compiler's lowered form, so they are rejected when L is in a GC
  object. An element reached through an exempt indexed view is still GC storage: a
  view of it (`p.rows[..2][1][..]`, `p.parts[1..][0].arr[..]`, `(*q)[0..2][1][1..]`)
  is rejected like any other. Backend note: the ThinIR backends (x64, ARM64, interpreter) keep the
  base `*T` rooted while an index or right-hand side collects; the Win64
  tree-walker does not (it spills an interior address on the native stack), so
  `p.a[f()]` with a collecting `f` is a known tree-walker hole (TODO.md). *Workarounds:* index the array (`(*p)[i]`,
  `p.arr[i]`), or copy it into a local and view the copy (`let a = *p;` or
  `let a = p.arr;`, then `a[..]`). `for (x in *p)` and `for (x in p.arr)`
  are unaffected (they are desugared to per-iteration indexing).
- **Bounds check**: always at runtime on index (Section 3/CODEGEN_SPEC.md Section 9)
  since `len` is a runtime field, never compile-time-known even if
  `ptr` happens to be.
- **Element type restrictions**: `slice<slice<T>>` (nested slice) is
  **disallowed** in v1 - adds no real capability for game-scripting
  use cases yet and complicates the "exactly two machine words" ABI
  story (a slice-of-slices would need the inner slices contiguous,
  which is a host layout decision, not something ember can assume).
  If needed later, it's an additive change (YAGNI).

## 5. References

No standalone reference/pointer type beyond what's embedded in a
slice. A script function parameter that needs "pass this struct by
reference so the callee can mutate it" is expressed as a `slice<T>`
of length 1 (idiomatic pattern, not a separate language feature) - no
new type or syntax needed, matches YAGNI stance and keeps exactly one
memory-indirection concept in the whole language.

## 6. Type compatibility & implicit conversion

- **Numeric widening**: implicit only in the "safe and lossless"
  direction: `i8->i16->i32->i64`, `u8->u16->u32->u64`, `f32->f64`.
  Signed-to-unsigned or unsigned-to-signed of the *same* width is
  **never implicit** (classic bug source) - requires an explicit
  cast expression `x as u32`. Int-to-float and float-to-int are
  **never implicit** either, even widening-looking ones like
  `i32->f64` - always `as`. This is stricter than C on purpose: C's
  implicit-conversion matrix is a well-known footgun source and
  costs nothing to forbid here since `as` is one token.
  - Narrowing (`i64->i32`, `f64->f32`, etc.) is **always** explicit
    (`as`), never implicit, no exceptions.
- **Explicit cast (`as`) semantics**:
  - int narrowing: truncation (bit-pattern truncate, matches C).
  - int widening signed: sign-extend. unsigned: zero-extend.
  - int->float: rounds to nearest, ties to even, with a single rounding
    (also for `i64 as f32` and `u64 as f32`, never a double rounding
    through `f64`). Unsigned sources are accepted: `u8..u32` convert
    their zero-extended value, and a `u64` at or above 2^63 converts as
    the unsigned value (`18446744073709551615 as f64` is 2^64, not -1).
    Every backend (x64, ARM64, the interpreter) and every compile-time
    evaluator agrees (`ember::numconv::int_to_f64` / `int_to_f32`,
    `src/num_convert.hpp`; `tests/lang/valid_math_i2f_*`).
  - `f64 as f32` rounds to nearest, ties to even; a magnitude above
    `f32` MAX becomes `+Inf`/`-Inf`; NaN stays NaN. `f32 as f64` is exact.
    Identical on every backend.
  - **NaN has one bit pattern** for a program, on every backend and every
    machine: `0x7ff8000000000000` as `f64`, `0x7fc00000` as `f32`. The
    processors differ in the NaN they make (x86-64 sets its sign, AArch64
    does not, WebAssembly leaves it open) and the arithmetic is not slowed
    down to hide that; instead every way in which a program could see the
    bits gives the one pattern: `f64_bits`, `f32_bits`, a float as text
    (always `nan`, never `-nan`), and the bytes with which a global starts.
    A sign or a payload put into a NaN with `f64_from_bits` is therefore
    not read back. Two NaN written into globals while the program runs may
    still differ in memory: whoever hashes or compares the globals' bytes
    has to treat every NaN as the same (`ember::numconv::f64_bits` /
    `f32_bits`, `src/num_convert.hpp`; `tests/lang/valid_float_nan_one_pattern.ember`).
  - float->int (`f32` or `f64` source, any plain `i8..i64` or `u8..u64`
    target - float to unsigned is allowed) is **saturating**, the same
    in debug and release, on every backend (x64, ARM64, the interpreter)
    and every compile-time evaluator (`const` and global initializers).
    There is no debug trap for a conversion. The rule, at the TARGET
    width:
    1. truncate toward zero (`-0.999 as i32` is 0, `2.9 as i32` is 2);
    2. NaN becomes 0;
    3. a value above the target's MAX, or `+Inf`, becomes MAX;
    4. a value below the target's MIN, or `-Inf`, becomes MIN (0 for an
       unsigned target, so every negative value and `-0.5` give 0).

    | source               | i8   | i32         | i64                  | u8  | u32        | u64                  |
    |----------------------|------|-------------|----------------------|-----|------------|----------------------|
    | `NaN`                | 0    | 0           | 0                    | 0   | 0          | 0                    |
    | `+Inf`               | 127  | 2147483647  | 9223372036854775807  | 255 | 4294967295 | 18446744073709551615 |
    | `-Inf`               | -128 | -2147483648 | -9223372036854775808 | 0   | 0          | 0                    |
    | `-0.5`, `-0.999`     | 0    | 0           | 0                    | 0   | 0          | 0                    |
    | `-1.0`               | -1   | -1          | -1                   | 0   | 0          | 0                    |
    | `300.7`              | 127  | 300         | 300                  | 255 | 300        | 300                  |
    | `1e30`               | 127  | 2147483647  | 9223372036854775807  | 255 | 4294967295 | 18446744073709551615 |
    | `-1e30`              | -128 | -2147483648 | -9223372036854775808 | 0   | 0          | 0                    |
    | `2^63`               | 127  | 2147483647  | 9223372036854775807  | 255 | 4294967295 | 9223372036854775808  |
    | `2^64`               | 127  | 2147483647  | 9223372036854775807  | 255 | 4294967295 | 18446744073709551615 |

    A narrow target saturates at its own width (`1e30 as i32` is
    2147483647, not the low bits of an `i64` result). `f32` sources
    widen to `f64` exactly first, so one table serves both. The
    reference implementation is `ember::numconv::f64_to_int_sat`
    (`src/num_convert.hpp`); the x64 sequence
    (`src/x64_numconv_emit.hpp`, shared by the ThinIR emitter and the
    legacy tree-walker), the ARM64 `fcvtzs`/`fcvtzu` + clamp sequence and
    the interpreter are all tested against it (`tests/lang/valid_math_f2i_*`,
    run by the `math_semantics_matrix` ctest, and `num_convert_test`).
    A constant expression such as `const X: i32 = 1e30 as i32;` folds to
    the saturated value (it used to be a compile error).
  - bool<->int: `bool as i32` gives 0/1. `x as bool` (int) is
    **disallowed** - no implicit "nonzero is true," must write
    `x != 0` explicitly (removes an entire class of "did they mean
    truthiness or did they mean the C++0-and-nonzero convention"
    ambiguity from the language; zero cost to require it).
- **Struct types**: never implicitly convert to one another, even
  with identical field layouts (nominal typing, not structural)  - 
  matches host-mapped-struct identity expectations (BINDING_API.md).
- **Slice element type**: `slice<T>` and `slice<U>` are never
  compatible even if `T`/`U` have the same size - nominal, no
  "reinterpret slice" operation in v1 (no `bytes-as-T` reinterpret
  cast - if a host binding needs that, it does the reinterpret on the
  native side and hands back a properly-typed slice).

## 7. Operator result types & the index-expression type rule

- Arithmetic (`+ - * / %`) on two operands of the same numeric type
  produces that type. Mixed-type arithmetic (`i32 + i64`, `f32 +
  f64`) is a **compile error**, not an implicit promotion - script
  must cast explicitly. (Differs from C's usual-arithmetic-conversions
  on purpose - same footgun-avoidance rationale as Section 6; game-script
  authors are not expected to reason about C's promotion rules, and
  removing them removes a class of silent-precision-loss bugs.)
- Comparison (`< <= > >= == !=`) requires same-type operands (same
  rule as arithmetic), produces `bool`. Two texts (`u8[]`) compare by their
  bytes: `==`/`!=` through `__ember_text_eq(u8[], u8[])`, and `a < b` (and the
  other three) as `__ember_text_cmp(a, b) < 0`, which gives -1, 0 or 1 by the
  first byte that differs, unsigned, then by the length, and is charged
  `min(len a, len b) / 16` units. Two `string` handles do the same through
  the overloads of the string extension. Two other slices and two lambdas are
  refused: their address is all there would be to compare.
- Logical (`&& || !`) requires `bool` operands, produces `bool`. No
  int-as-bool coercion (Section 6) reinforces this - `if (x)` where `x` is
  `i32` is a **compile error**, must write `if (x != 0)`.
- Bitwise (`& | ^ ~ << >>`) only defined on integer types (any
  width/signedness), same-type-required rule for binary forms.
  Shift semantics (unchanged by the overflow work, and not checked in
  `--debug`): the count is taken modulo 64 for every operand width
  (so an `i32` `1 << n` with a run-time `n` of 33 shifts by 33 and normalizes to 0, it is not masked to 5 bits as in C; a CONSTANT count of the operand's width or more is a compile error) and the result is
  normalized back to the operand's width; `>>` is arithmetic for signed
  and logical for unsigned operands.
  `<<`/`>>` right-hand operand may be any unsigned integer type
  (shift amount doesn't need to match the shifted value's type)  - 
  the one deliberate exception to "same type required," because
  requiring `x << (3 as i64)` for `x: i32` would be pure friction with
  no safety benefit (shift-amount type doesn't affect result type or
  introduce precision loss).
- **Index expression type rule**: `arr[i]` / `slice[i]` requires `i`
  to be an **integer type** (signed or unsigned: `i8/i16/i32/i64` or
  `u8/u16/u32/u64`) — the implementation accepts any integer index (sema
  checks `is_int()`, not `is_unsigned()`; `COMPILER_PIPELINE.md` §4 records
  the relaxation). A non-integer index (float, struct, slice, `bool`) is a
  **compile error**. There is no separate signedness restriction: a signed
  index is accepted as-is, no `arr[i as u64]` cast required. This keeps the
  CODEGEN_SPEC.md Section 9 bounds check a single **unsigned** `cmp`/`jae`: a
  negative signed index (e.g. `-1` as `i64`) reaches codegen as a huge
  unsigned value (two's-complement bit pattern) that is `>= len` under the
  unsigned compare, so the one `jae` bounds trap catches it — the same trap
  that catches an unsigned underflow (`i - 1` where `i == 0`, which wraps to
  a huge positive number at runtime per Section 6). No separate `< 0` check
  is emitted: one unsigned compare handles both the negative-signed and the
  over-large-unsigned cases, which is why codegen never needs a two-check
  `< 0 && < len` sequence. (The earlier spec claim that index expressions
  are constrained to unsigned types only — making "negative index" a type
  error at sema — is **superseded**; signed indices are now accepted and a
  negative signed index is a runtime bounds trap, not a compile error.)
- Operator overloading for struct types (`bin_add` etc. registered via
  `TypeBuilder`, BINDING_API.md Section 3) resolves to a native function call
  - sema resolves the operator to the registered `NativeFn` at
  compile time (same "no runtime dispatch" principle as everything
  else here: overload resolution is a compile-time lookup keyed on
  `(operator, lhs_type, rhs_type)`, producing a direct call exactly
  like any other native call, CODEGEN_SPEC.md Section 8). **Ambiguous or
  missing operator overload** is a compile error with the attempted
  `(op, lhs_type, rhs_type)` triple in the message.

### 7.1 Integer arithmetic: overflow, division, shifts

There is no promotion. Both operands share one type and the operation
is performed, and its result normalized, at that declared width
(`i8 + i8` is an `i8`, never an `i32` that is narrowed later).

| operation | release (default) | `--debug` |
|---|---|---|
| signed `+ - *`, unary `-`, `++`, `--` (prefix and postfix), `+= -= *=` on `i8/i16/i32/i64` | two's-complement wrap | trap `IntegerOverflow` ("signed integer overflow") when the exact result does not fit the operand's declared width |
| the same on `u8/u16/u32/u64` | wraps | wraps (never traps) |
| `<< >>` | see Section 7 (count mod 64) | unchanged, never traps |
| `x / 0`, `x % 0` (any integer width) | trap `DivByZero` | trap `DivByZero` |
| signed `MIN / -1` and `MIN % -1` (`MIN` of the operand width) | trap `DivOverflow` ("signed division overflow") | trap `DivOverflow` |

- `--debug` is a per-compile flag (CLI `--debug`, `// flags: --debug`
  in a `tests/lang` fixture, the embedder's `CodeGenCtx::checked_arith`
  and `SemaLimits::checked_arith`). It also makes runtime traps report
  `file:line:col in fn` (`CodeGenCtx::debug_trap_locs`). It is OFF by default everywhere,
  including `ember test` and the console. A compiled `.em` records
  the mode in its header (`MODULES.md`) and is refused by a host
  running the other mode.
- A decimal integer literal above 9223372036854775807 is an error ("N does not fit i64") unless it takes the type
  `u64` from its context (`let u: u64 = 18446744073709551615`, a `u64` operand, an `as u64` cast). Hex literals are bit patterns
  and are not checked. `-9223372036854775808` stays a valid `i64`.
- (GA-LANG-06) An integer constant expression (literals, unary `-` `~`, binary `+ - * / % & | ^ << >>`) is folded in `i64`
  and checked against the narrow integer type it is used with (let, assignment, argument, return, array element, struct field,
  global/const initialiser, binary operand, both arms of a ternary); it becomes one literal of that type, or the error
  names the value and the type, the range and what to write ("300 does not fit u8 (u8 holds 0 to 255); use a value from
  0 to 255, or write `(300) as u8` to wrap it on purpose"; a bare literal in a comparison or arithmetic operand counts too).
  `/` and `%` fold with any divisor but 0: a constant 0 divisor is the error "division by zero in a constant"
  (`MIN / -1` is not folded and traps at run time). A float literal that rounds to infinity in `f32` is an error. A constant
  shift count of the operand's width or more (`i64 << 64`, `i32 << 32`, `u8 >> 8`; also `<<=` / `>>=`) is an error; a run-time
  count keeps the count-mod-64 rule above. A float literal expression takes `f32` where `f32` is wanted, so the
  arithmetic is `f32` on every backend. An integer literal never becomes a float and a named `const K: i64` never becomes an `i32`.
- A unary minus applied directly to an integer literal is a literal,
  not a negation: `-9223372036854775808` is a valid `i64` literal and
  `-128 as i8` is `i8` MIN, in both modes. `-x` where `x` holds `MIN` is a real
  negation and traps under `--debug`.
- Typed enums with a signed backing (`enum E: i32`) are checked like the backing
  type: `E::Big + E::One`, `a * E::Two` or `-e` whose exact result does not fit
  the backing width traps `IntegerOverflow` under `--debug` (the result is the
  plain signed value of that width). An enum with an unsigned backing wraps like
  `u8..u64`. `--debug` also rejects such a sum in a const or global initializer.
- Division is C99: the quotient truncates toward zero and the remainder
  takes the dividend's sign (`-7 / 2` is `-3`, `-7 % 2` is `-1`,
  `7 % -2` is `1`). `MIN / -1` and `MIN % -1` are the only signed
  cases whose result is not representable (undefined in C, a hardware
  fault on x86 `idiv`); here they trap `DivOverflow` at EVERY signed
  width in EVERY build, so `i8`, `i16` and `i32` no longer wrap to
  `MIN` / `0`. Unsigned division only traps on a zero divisor.
- Compile-time evaluation agrees with run time. The folders (const
  declarations, global initializers, `constexpr`, `static_assert`,
  `assert_eq` elision, the constant folds in lowering and the optimizer
  passes) reject `/ 0`, `% 0` and `MIN / -1` at the operand's width
  with a compile error, and under `--debug` also reject a signed
  `+ - * neg` whose exact result does not fit ("constant expression
  overflows i32 (debug build)"). In an ordinary expression, a fold that
  would overflow in `--debug` is left in place so the run-time check
  traps; in release it wraps like the hardware.

**Release-build behaviour changes of the integer/float semantics batch**
(`fix/p0-correctness-batch-2`; everything not listed here is unchanged in
release, and `--debug` is new):
- `i8`/`i16`/`i32` `MIN / -1` and `MIN % -1` now trap `DivOverflow`
  (they used to wrap to `MIN` and `0`).
- `i64` `MIN / -1` and `MIN % -1` now report `DivOverflow` and the message
  "signed division overflow" (they used to be reported as a divide by zero).
- Float -> int `as` saturates at the target width: x64 `1e30 as i64` is
  `INT64_MAX` (was `INT64_MIN`), `1e30 as i32` is `INT32_MAX` (was 0), `NaN`
  is 0 on every backend, and the interpreter gives `INT64_MAX` (it gave -1).
  A constant such as `const Y: i64 = 1e30 as i64;` now compiles (it was a
  "does not fit" error) and folds to the saturated value.
- Unsigned <-> float casts are accepted (`u32 as f64`, `f64 as u64`, ...);
  sema used to reject them.
- A float literal may carry an exponent after a fraction (`1.5e3`; it was a
  parse error).

## 8. Function signature types & `void` enforcement

- **Parameters (2026-12, as the compiler has it).** A parameter is a mutable local of the callee: `n = n + 1`, `n += 1`, `++n`, `s.x = 4` and
  `a[0] = 5` all compile (no `mut` on a parameter, and `let` does not apply to one). A scalar, a struct or a fixed array arrives as a copy
  in the callee's frame, so the caller's value is never changed by it; a slice parameter holds the caller's pointer and length, so a write
  through it (`v[0] = 6`) changes the caller's elements (sema tracks this for the escape and borrow rules, §4). `let x = p;` copies into a
  binding that cannot be assigned; `let mut` allows it. Nothing here is checked against the intent (there is no "unused assignment to a
  parameter" warning). Unchanged by the 2026-12 language-comfort round.

- A function's type is `(param_types...) -> return_type`. **First-class
  function handles shipped in v1.0** (`../ROADMAP.md` Tier 2 ✓): `&fn_name`
  takes a handle (an i64 = dispatch-table slot index), `handle(args)` calls
  indirectly through the dispatch table, and `fn` is the handle type keyword
  (`Prim::I64` with `is_fn_handle=true`). A handle is produced only by `&fn`
  (or a trusted native like `register_routine`); i64↔fn assignment is forbidden
  either direction, and a runtime bitset-allowlist guard validates the handle
  before dispatch (`SAFETY_AND_SANDBOX.md` §7a; the guard is emitted only when
  the host configures an allowlist). A bare `fn`-typed slot (`fn h` with no
  recorded signature) does not check its callee's signature, which is NOT
  just a type-soundness hole: a caller/callee mismatch on a slice, struct,
  lambda or handle argument or a struct return forges `{ptr,len}` / env /
  hidden-result pointers. Sema therefore limits the bare form (K1): a handle
  may be coerced INTO a bare `fn` only when its recorded signature is
  scalar-safe (at most 4 params, each a plain integer/bool/float, and a plain
  integer/bool/float or void return; never a 16-byte lambda), and a call
  through a bare `fn` may pass at most 4 plain scalar args. (CORRECTED,
  2026-11 audit F1/F4: this section used to call the bare-`fn` hole "a
  type-soundness hole, not a sandbox violation"; it was a sandbox violation,
  see `SAFETY_AND_SANDBOX.md` §7a.) Parameterized
  `fn(Args)->Ret` types carry a recorded signature and are checked at every
  call; a bare `fn` and a recorded `fn(Args)->Ret` are distinct types, and a
  16-byte lambda `{slot, env}` is never interchangeable with an 8-byte handle.
  A handle or lambda (including one inside a struct / array) must be
  explicitly initialized: a zero-filled handle would be slot 0.
- **Function handles and lambdas never cross a module boundary.** An
  intra-module handle is a slot in its own module's dispatch table and a
  lambda env points into its creating frame, so a cross-module call or a
  `&mod::fn` handle whose signature holds a fn handle or lambda (a parameter,
  the return, or a field / element of either) is a compile error, as is a
  handle to or call of a `.em` export with no recorded signature. The bare
  `fn`, lambda-versus-handle and cross-module diagnostics name their fix, and
  `../MIGRATING_AUDIT_2026-12.md` has before/after snippets for them.
- **Names starting with `__` are reserved** for compiler-generated entities
  (`__lambda_N` bodies, the hidden `__env` lambda parameter): a function or
  parameter named `__...` is a compile error.
- Closures
  (lambdas with capture) remain a non-goal for v1 (need GC, `../ROADMAP.md`
  Tier 3). (Callback-style native APIs are also handled via the annotation
  mechanism — `@on_tick`/`@event(...)` — discovered by name from the host
  side, `LIFECYCLE.md`.)
- **Non-void function must return on every path**: sema performs a
  straightforward structured-control-flow reachability check (every
  `if` needs an `else` that also returns, `while`/`for` bodies don't
  count as "always executes" for this analysis since the condition
  might be false immediately, a `return` statement makes its block
  terminate) - if any path falls off the end of a non-void function
  body, compile error "not all paths return a value." This is what
  lets CODEGEN_SPEC.md Section 6's epilogue generation assume the guarantee
  holds, no runtime fallback needed.
- **`void` function with `return expr;`**: compile error (return
  expression on a void function). **`void` function with bare
  `return;`**: fine, early-exit, compiles to the normal per-return
  epilogue (CODEGEN_SPEC.md Section 6) with no value moved into `rax`/`xmm0`.
- **Unreachable code after `return`/`break`/`continue`** in the same
  block: not an error in v1 (a warning would be nice, not required  - 
  YAGNI on a full unreachable-code diagnostic pass; codegen simply
  never emits it since lowering stops at the terminator).

## 9. `auto` - the one type-inference rule

> **Deprecation note (2026-07-10, commit `d852160`):** `auto` is
> **deprecated** (soft - emits a non-fatal sema warning; the program still
> compiles and runs). It is a redundant spelling of `let x = expr;`
> inference (both share the same `is_auto` inference path). The canonical
> forms are `let x = expr;` (inference) and `let x: T = expr;` (explicit).
> `auto` is slated for removal after a grace period - migrate any
> `auto x = e;` to `let x = e;`. See `COMPILER_PIPELINE.md` §2 (which records
> the deprecation in the grammar note) and `../ROADMAP.md` "Slated for
> removal (deprecated)". The inference rule below is preserved for reference
> and because `let`-inference shares it.

`auto` is allowed **only** as a local-variable declaration's type,
and only when the declaration has an initializer: `auto x = expr;`
infers `x`'s type as exactly the type of `expr` (no widening, no
"choose a sensible default," just literally the initializer
expression's already-computed static type). Not allowed for:
function parameters, function return types, struct fields, or a
variable declaration without an initializer. This is deliberately the
smallest possible inference rule - full bidirectional type inference
(Mun/Rust-style) is explicitly out of scope; `auto` here is pure
syntactic sugar to avoid repeating a type name, resolved trivially
during sema's single left-to-right pass with no unification/solver
needed (matches "monomorphic types only so simple," ../planning/DESIGN.md Section 3).

## 10. Annotation argument types

`@event("player_hit")` / `@on_tick` style annotations (../planning/DESIGN.md Section 2)
take a fixed, small argument grammar: zero args, or a comma-separated
list of literal values only (string/int/float/bool literals - no
expressions, no identifiers). Annotations are metadata consumed by
`get_annotations`/`get_annotated_functions` (../planning/DESIGN.md Section 8) at the
sema/introspection level; the annotation's ARGUMENTS carry no type
information (`@event("player_hit")` is just a name the host matches) -
this mirrors the surveyed native-JIT language's `annotation_info` being untyped
name+args (../RESEARCH_NOTES.md), and keeps the annotation feature
declarative metadata, not a second type-checked calling-convention layer.

The annotated FUNCTION's signature is checked, though (TS6). Hosts call
`@entry`, `@on_tick` and `@event(...)` functions through the fixed
zero-argument host thunk, so sema requires each of them to have the shape
`fn() -> void|int|bool`: no parameters; a `void`, `bool` or integer
(including typed-enum) return; not a lambda body or a coroutine (`yield`ing)
body. It is the same rule hosts re-check before every call
(`host_signature_ok(fn, HostThunk::Void)`, `src/lifecycle.hpp`); any other
shape (a slice / struct / handle parameter, a float or aggregate return) is
a compile error, because the thunk would read the parameter from a stray
register or never read the return. Per-call data such as an event's payload
reaches the routine through globals the host writes or natives the routine
calls (`../LIFECYCLE.md` Section 2.1). This is a breaking change for scripts
that declared annotated routines with parameters.

## 11. v1 feature additions (this spec pass)

The small C-style conveniences added in the completeness pass
(`../planning/GAP_ANALYSIS.md` Section 5). Each is cheap and C-expected; semantics here
keep them consistent with the rules above (same-type-required, no
implicit promotion, `--debug`-checked overflow, Section 7.1).

### 11.1 Ternary `?:`

`cond ? a : b` - `cond` must be `bool` (no int-as-bool coercion, Section 6);
`a` and `b` must be the **same type** (the no-implicit-promotion rule
applies here too - `cond ? 1i32 : 2i64` is a compile error, both
arms must be identical type). Result type = that common type.
Right-associative (chains as `cond ? a : (cond2 ? b : c)`), matching
C. **Both arms are always type-checked**; a common C/C++ wart
(short-circuit means only one runs at runtime, so the unused arm's
side effects don't happen) is *not* a type-rule concern - both arms
must typecheck regardless of which executes, identical to `if`/`else`
arms. `cond ? a : b` where one arm is `void` (e.g.
`cond ? return x : return y`) is a **compile error** - ternary
produces a value, use `if`/`else` for void branches.

### 11.2 `++`/`--` (prefix and postfix)

Integer operands only (`i*`/`u*`, any width); applying to `bool`/`f*`/
struct is a compile error (no `++` on a float, matching C - many
footguns removed). `++x` returns the new value; `x++` returns the old
value (postfix needs a temp - lowered to load, increment, store,
yield-old). **Checked overflow under `--debug`** (same flag as arithmetic,
Section 7.1, `CODEGEN_SPEC.md` Section 10) - `x++` on a signed `MAX`
(and `x--` on `MIN`) traps `IntegerOverflow` at the operand's declared
width in debug, wraps in release; unsigned always wraps. Operand must be an lvalue (assignable: local,
field, index) - `++(x + 1)` is a compile error. Acts on the operand
**once** (not twice - relevant only if the lvalue has side effects in
its address computation, e.g. `arr[f()]++` calls `f()` exactly once,
matching the compound-assignment once-evaluation rule, Section 11.6).

### 11.3 Compound assignment (`+=` etc.)

`x += y` typechecks exactly as `x = x + y` would, with the
same-type-required rule (Section 7) applying - `i32 += i64` is a compile
error. **Operand `x` evaluated once**, not twice - important when `x`
is `obj.field` or `arr[i]` with a side-effecting `obj`/`arr`/`i`
subexpression: `arr[f()] += 1` calls `f()` exactly once (load base,
compute index once, load, add, store). Lowered to: load target →
compute `target op value` → store back, with the address of `target`
held in a temp across the value computation. `<<=`/`>>=`/`&=`/`|=`/
`^=`/`%=` follow the same rule with their respective operator
constraints (Section 7: shift-amount may be any unsigned type, bitwise is
integer-only).

### 11.4 `sizeof` / `offsetof`

`sizeof(T)` and `offsetof(T, field_name)` are **compile-time
constants** of type `u64`, folded to literals at sema (usable as array
sizes where an integer literal is required, in `switch` case-label
positions, and in other compile-time-constant contexts).
`sizeof` works on any type (primitives, structs, arrays, slices  -  
slice `sizeof` is 16, the two-word `{ptr,len}` representation,
TYPE_SYSTEM.md Section 4). `offsetof` works only on struct types
(script-declared or host-mapped) and the field must exist (sema
rejects unknown field names). These never emit code - they're folded
to literals at sema using the struct-layout pass results (Section 2 / sema
pass 1, COMPILER_PIPELINE.md Section 4).

### 11.5 `const`

- `const x: T = expr;` - an **immutable local** (or global, when at
  module scope: `global const x: T = expr;`, or `const x: T = expr;` at
  module scope). Assignment after declaration is a compile error (sema-only
  enforcement, zero runtime cost - storage is identical to `let`, just with
  write-after-init rejected). `expr` is typechecked normally (implicit
  conversions per Section 6 apply).
- **Deep constness for direct writes (GA-SAFE-01a).** A `const` aggregate, local
  or global, is deeply immutable for every direct write: any assignment target
  (`=`, a compound assignment, `++`/`--`) that is a chain of struct fields and
  fixed-array elements rooted at a `const` binding is a compile error
  (`cannot modify 'c.a[...].x': 'c' is const (const aggregates are deeply
  immutable)`), so `c.f = 1`, `c.a[1].x = 2`, `c.n += 1`, `c.n++` and `C[0] = 7`
  inside a lambda body are all rejected. The chain **stops** (the write is
  allowed) at a slice element (`h.data[0] = 5` where `data: i64[]` writes the
  slice's backing storage, not the const object), at a GC-ref base and at a
  dereference. A lambda cannot capture a local aggregate at all in v1, so a local
  const aggregate cannot be written through a capture. Only the `const` keyword
  makes a binding deeply immutable: a non-`mut` `let` aggregate (`let a: i64[4]`)
  keeps its current behaviour (elements writable; GA-SAFE-10, undecided).
- **Const views (GA-SAFE-01b).** `C[..]` of a const aggregate has the ordinary
  slice type `T[]` (there is no separate read-only slice type); sema tracks where
  the view goes instead. A *const view* is `C[..]` whose base chain roots at a
  `const` binding, a local initialized or assigned from one, an alias of such a
  local, or a ternary of these.
  - **Error:** a write through a const-view local (`s[i] = v`, `s[i] += v`,
    `s[i]++`, `s[i].f = v`; same text as the direct-write error), and passing a
    const view to a script fn parameter the callee provably writes through
    (`'fill' writes through parameter 1; 'C' is const`). "Writes through" is
    computed per fn as a fixpoint over the call graph: an element store, compound
    assignment or `++`/`--` through the param or an alias of it, or passing it on to
    a callee that writes; recursion converges.
  - **Warning (never changes compile success):** passing a const view to a
    parameter that *may* be written (the param reaches a native, fn handle, lambda,
    indirect or cross-module call, or escapes by being stored to a global / field,
    returned or handed to a borrowing callee): `'<callee>' may write through
    parameter <n>; '<name>' is const (cannot be proven read-only)`; and returning a
    const view or storing it to a global or field: `const data escapes as a mutable
    slice`.
  - Read-only helpers (`fn sum(s: i64[]) -> i64`) keep accepting const views with no
    diagnostic, which is why the check is interprocedural rather than a read-only
    `const T[]` type (that would need new syntax and would reject natives that read
    a slice).
  - **Flow-insensitive:** the taint of a slice local is computed over the whole
    function body before any write or call is checked, so a view bound at the end of a
    loop body and written at the start of the next iteration (`while (..) { v[0] = 7;
    v = C[..]; }`, or `wr(v)` in place of the write) is an error like the straight-line
    case. A local name declared more than once in one function (shadowing) is left
    out of that pre-pass so an unrelated variable is not blamed; for such a name the
    taint starts where the view is bound, as before.
  - **Sub-slices and in-place views:** a sub-slice of const storage (`C[1..]`,
    `C[..2]`) or of a local holding a const view (`v[1..]`, `C[..][1..]`) is itself a
    const view, and indexing a view expression in place (`C[..][0] = 5`,
    `C[1..][0] = 5`) is a write through a const view: both follow the rules above.
  - **Struct and array literals:** a const view placed in a struct literal field or an
    array literal element (`V { v: C[..], n: 1 }`, `[v, v]`) gets the `const data
    escapes as a mutable slice` warning; when bound to a local aggregate (or assigned
    into one's field or element), later writes through that field or element
    (`a.v[0] = 1`, `xs[0][0] = 1`) and calls to writing callees (`wr(a.v)`) are
    also tracked and rejected.
  - **Borrowed call returns and lambda captures:** a const view passed to a
    borrowed parameter of a call that returns that parameter (`id(C[..])`) keeps
    its const-view taint on the return value, and a by-value lambda capture
    inherits the taint (including local-aggregate field/element taint) of the
    enclosing local it captures.
  - **Not tracked** (no error, no warning): flow-insensitive pre-pass tracking for
    shadowed names declared more than once in one function (straight-line shadowing
    after binding is tracked as above), and writes inside natives (assumed possible,
    not proven).
- A module-scope `const` is baked into the globals block at load, so its
  initializer must fold. Sema folds it after type checking, in dependency
  order, so a const may name other consts (forward references, namespaces
  and imports included). Each value is computed at the const's declared
  width. The folder covers `+ - * / %`, bit ops, shifts, comparisons,
  `&&`/`||`, casts, a constant ternary, `sizeof`/`offsetof` and `constexpr`
  calls with constant arguments. A cycle, a mutable global, a call that is
  not constexpr, a division by zero or a signed `MIN / -1` at the const's width (in `--debug` also a
  signed `+ - * neg` that overflows the const's width), a float-to-integer
  cast (never an error now: it saturates, Section 6), a non-constant ternary condition, an aggregate or
  opaque-handle const initialized by naming another value, or any other
  non-constant initializer is a sema error (a top-level `string` const takes a
  string literal; a non-empty one inside a struct or array const is
  rejected). A non-const `global` initializer that names a `const` aggregate
  (`global g: i64[2] = Z;`, a struct-literal field `Out { inner: CI }`, or a field or
  index chain such as `Z[1]` / `S.f` / `T[0].f`) bakes that const's folded value,
  recursively, exactly as if the literal were written in place. A plain `global`
  whose initializer cannot fold at all (a call, another mutable global) still
  starts at zero, but `ember_cli` now warns about it, and `--strict-globals` makes
  it a sema error.
  A const-aggregate chain inside arithmetic or a computed index (`S.x + S.y`,
  `Z[K - 2]`, `[Z[0], Z[1] * 2]`) is not folded for globals: the global starts at
  zero with that warning (or errors under `--strict-globals`), even though every
  operand is a const. Only a bare const name or a pure field / literal-index
  chain folds. `const B: T = A` (a const naming a const aggregate) remains a sema
  error while `global g: T = A` bakes.

**`constexpr fn` — compile-time function evaluation (shipped 2026-07-11).**
A function declared `constexpr fn name(...) -> i64 { ... }` **can** be
const-evaluated at sema time when called with all-constant args. A bounded
tree-walking interpreter (`eval_constexpr_fn` in `src/sema.cpp`) evaluates
the call, and a constexpr-call pre-pass (`lower_constexpr_calls_expr`) rewrites
the call site to an `IntLit` carrying the folded result **before** `check_expr`
runs — so codegen, the const-folder, the `switch` case-value check, the
`static_assert` check, and the globals/enum initializer evaluators all see an
ordinary integer literal (no call instruction is emitted for the folded call).
**Bounds:** max 100000 loop iterations per loop, max 256 recursion depth
(nested constexpr calls). **i64 integer fns only** in this increment
(float/bool/struct return fns skip constexpr eval and fall back to a normal
runtime call). A constexpr fn called with a non-constant (runtime) arg also
falls back to a normal runtime call — `constexpr` marks a fn as one that
**can** be const-evaluated, not one that **must** be. The `constexpr` modifier
is only valid on a function declaration (`constexpr fn`); `priv` and
`constexpr` may appear in either order before `fn`. See `COMPILER_PIPELINE.md`
§1/§2a/§4 for the grammar + sema passes. Pinned by `constexpr_test` (ctest) +
the `valid_constexpr*` / `invalid_constexpr_not_fn` lang tests.

**`static_assert(cond, "msg")` — compile-time assertion (shipped 2026-07-11).**
`static_assert(cond, "msg");` folds `cond` at sema (cond may be a literal
integer/bool expression or a `constexpr fn` call — the constexpr-call pre-pass
folds those first). A **false** result is a **compile error** carrying `msg`; a
**true** result is **elided** (no runtime code is emitted). A non-constant
condition is a compile error ("static_assert condition must be a compile-time
constant"). Usable at top level (a `static_assert_decl` on `Program`) and
inside a function body (`StaticAssertStmt`); both positions share the identical
`check_static_assert` verdict. See `COMPILER_PIPELINE.md` §1/§2a/§4. Pinned by
`static_assert_test` (ctest) + the `valid_static_assert*` /
`sema_invalid_static_assert_*` lang tests.

What folds at sema without `constexpr`: `sizeof`/`offsetof`
(§11.4) fold to `u64` literals; array sizes must be integer literals or named integer consts (§3, §16.9);
`switch` case labels must be `try_eval_const_i64`-foldable integer expressions
(§11.6); enum variant explicit values fold via `try_eval_const_i64` or a
`constexpr fn` call (§15). The earlier spec claim that `constexpr` is a
reserved keyword with no support is **superseded** — `constexpr fn` evaluation
shipped (the `constexpr` keyword now has parser + sema support, scoped to
function declarations).

### 11.6 `do-while` / `switch` / `defer` (semantics, grammar in
COMPILER_PIPELINE.md Section 2)

- `do { ... } while (cond);` - body runs at least once, condition
  checked at the bottom. Same bool-operand rule as `if`/`while` (`cond`
  must be `bool`). Budget check placed at the back-edge to the top of
  the body, same as `while` (SAFETY_AND_SANDBOX.md Section 3).
- `switch (e) { case L: ...; break; ... }` - `e` integer-typed, `L`
  compile-time-constant integer literals (foldable via `try_eval_const_i64`,
  or a `constexpr fn` call folded by the constexpr-call pre-pass — §11.5), unique within the switch, in-range for
  `e`'s type. **No fallthrough**: each case must end in
  `break` or `return` (sema rejects falling off a case
  body - eliminates the entire C-fallthrough footgun class at the
  grammar level, ../planning/GAP_ANALYSIS.md Section 5). `default` optional. Lowering
  and jump-table vs cascade decision in CODEGEN_SPEC.md Section 12.
- `defer expr;` - lexical-block-exit **LIFO**; deferred expressions run in
  reverse declaration/reach order on block fallthrough, `break`, `continue`,
  `return`, ordinary function return, and `throw` (GA-LANG-01 unwind pads).
  A defer inside a loop body runs on every reached iteration (reset-on-entry);
  runtime **traps** (`longjmp` unwind) still bypass defers. Because `defer`
  parses a single expression (`parse_expr()`), a block `{ ... }` is a parse
  error. Because growable-container mutations are statement-level sema rewrites
  (`check_block` on `ExprStmt`s) rather than expression rewrites, `defer`
  accepts calls, ordinary assignments, and element writes (`xs[i] = v` for an
  existing index), while refusing `m[k] = v`, `ys = xs` (container copy), and
  statement-only list/map calls (`push`, `insert`, `remove`, `remove_swap`,
  `clear`, `reserve`). See `CODEGEN_SPEC.md` Section 13 for the full emission
  contract.

### 11.7 String interpolation `f"...{expr}..."`

The parser wraps every literal/hole segment in the internal
`__fstring_to_string` sentinel. During sema that sentinel is replaced by a
real registered string conversion: `string_from_slice` for literal `u8[]`
segments, `string_from_i64`, `string_from_f32`, `string_from_f64`, or
`string_from_bool` for scalar holes, and `string_identity` for an existing
string handle. Segments are combined through the string extension's `+`
overload. `__fstring_to_string` is an internal lowering marker, not a native;
there is no `__fmt` API. The result is the host-owned opaque `string` handle.

## 12. First-class struct / aggregate pass (2026-07-10)

Four features shipped together to remove the biggest ergonomic blocker to
writing real ember programs (the Win64 hidden-pointer struct ABI restrictions
that forced every struct through a named local, plus the missing array-literal
and aggregate-global surface). Each is a real codegen change to the struct
ABI / globals surface, not a parser tweak; each is pinned by a non-circular
regression (would fail with the fix reverted) and documented in
`CODEGEN_SPEC.md` §16. This section formalizes the type-system half; the
codegen half is in `CODEGEN_SPEC.md` §16.

### 12.1 Array literals `[a, b, c]`

An `ArrayLit` is a first-class expression: `let arr: i64[3] = [10, 20, 30];`
(fixed array) and `let s: i64[] = [1, 2, 3];` (slice — the literal allocates a
backing store and yields `{ptr, len}`). It is checked against the **declared
target type** (`expected`), exactly as a struct literal is checked against its
declared struct type:

- **Declared-type required (no inference).** A bare `let x = [1, 2, 3];` with
  no annotation is a **compile error** ("needs an explicit type annotation").
  v1 does not infer the element type or the array/slice kind from the literal —
  the target type must be present. This matches the no-bidirectional-inference
  stance of §9 (`auto` is the one inference rule, and `auto` here would infer
  the initializer's type, which for an ArrayLit is the *baked* type after sema,
  so `let x: i64[3] = [1,2,3]` is the canonical form; a future refinement could
  let `auto x = [1,2,3]` infer from element types, but that is additive, not
  required for the feature to be useful).
- **Fixed-array construction** (`T[N]`): requires **exactly N** elements. A
  count mismatch (`let arr: i64[3] = [1, 2]`) is a compile error
  ("array literal has 2 elements, expected 3"). `N == 0` fixed-array literals
  are unreachable here (a zero-length fixed array is itself a §3 compile error);
  the empty literal is handled by the slice rule below.
- **Slice construction** (`T[]`): accepts **any count** `>= 0`. The literal
  allocates a backing store of `count` elements and yields the two-word slice
  `{&backing[0], count}`. An **empty slice literal `[]` is a compile error**
  ("empty array literal needs an explicit type annotation") — without a
  declared element type there is nothing to type-check the (absent) elements
  against, and v1 does not infer the element type from an empty literal. A
  zero-length slice must instead be produced by a native or by slicing a
  zero-length fixed array (§4). (A future refinement could allow `let s: i64[]
  = []` once the declared `T[]` is recognized as carrying the element type `T`
  with no elements to check; additive, not required.)
- **Element type checking.** Each element is checked against the declared
  element type via the ordinary value-check path, so the existing int-literal
  coercion applies: `let arr: i32[3] = [1, 2, 3]` adapts the `i32`-typed int
  literals into the `i32` slots, and `let s: f32[] = [1.0, 2.0]` is fine. A
  type mismatch (`let arr: i64[3] = [1, 2, 3.0]` — float element in an int
  array) is a compile error.
- **Where an ArrayLit may appear.** Fixed arrays `T[N]` can be passed and
  returned by value in script calls (direct and recorded fn handles) across
  ThinIR (x86-64, ARM64, interpreter), the Win64 tree-walker, and WASM
  (GA-LANG-10 Slices B & C). Accordingly, an **inline fixed-array literal**
  `[a, b, c]` is valid not only as a `let` initializer, but also directly as a
  script call argument (`sum4([1, 2, 3, 4])`) and in a `return` statement
  (`return [x, y];`). A discarded call returning a fixed array (`mk();`) and
  direct **repeat literals** `[v; N]` in call-arg or `return` position remain
  sema errors; native calls still reject fixed-array by-value arguments
  (`reject_fixed_array_native_arg`). A **slice** ArrayLit is fine as a call
  argument (it yields the two-word `{ptr, len}` ABI), but it may NOT be
  returned: its elements live in a temporary in the current frame, so
  `fn mk() -> i64[] { return [1, 2]; }` is a compile error ("cannot return a
  slice/view derived from a stack local"), the same escape rule as a view over
  a local fixed array (returning it would hand the caller a dangling pointer
  into a dead frame). Copy the elements into caller-owned storage instead, or
  keep them in a global array and return a view of that (section 4, "Returning
  and storing slices"). Pinned by `tests/lang/valid_fixed_array_by_value.ember`
  and `tests/lang/valid_fix2_sema_fixed_array_*.ember`.
- **Disambiguation with the index/view operator.** `[` at **primary** position
  constructs an ArrayLit; the existing `[` in the postfix position is the
  index/view operator and only fires *after* a primary is parsed. So `arr[0]`
  still indexes, `[1, 2, 3]` at an expression start constructs a literal, and
  `[1, 2, 3][0]` is an ArrayLit primary followed by a postfix index. `[i]` at
  primary position is a 1-element ArrayLit (not an index) — the intended
  disambiguation. An unclosed `[1, 2, 3;` produces a clean "expected `]`" parse
  error.

- **Repeat literals `[v; N]`** (2026-12). `v` is checked against the element
  type and `N` must be a positive integer literal or the name of an integer const (§16.9). The literal is allowed in
  `let` and global initializers, nested inside other array literals and (in
  global initializers) inside struct literals. A zero value (`[0; N]`, `[false; N]`,
  an all-zero struct) is the same as a no-initializer declaration. Limits: no
  repeat literals for slice targets (`let s: i64[] = [0; 4]` is an error), and a
  local repeat literal cannot hold fn handles or lambdas (a handle cannot be
  copied by a store loop). A non-constant `v` in a local is evaluated once and
  copied. See §16.
- **Nested array literals in global initializers.** A fixed-array literal may
  appear in a nested position of a global initializer (`global g: i64[2][2] =
  [[1, 2], [3, 4]];`, a struct-literal field of array type). Array literals are
  still not allowed in the fields of a *local* struct literal.

### 12.2 Aggregate globals (struct / array / slice)

**Global names are unique across namespaces.** Sema, every host's globals
layout and the load-time initializer key a global by its BARE name (`Ns::g` is
only an alias of that entry), so two globals that share a bare name in
different namespaces would collapse onto one slot. `namespace a { global x:
i64 = 1; }` plus `namespace b { global x: i64 = 2; }` in one module is a
compile error ("globals in different namespaces must still have distinct
names") until the pipeline keys globals by qualified name.

**Zero-default globals (GA-LANG-16 item 0, 2026-12).** A `global` of any type may
omit its initializer: `global n: i64;`, `global p: P;`, `global buf: u8[432];`,
`global q: Part[..64];`. The value starts as all-zero bytes: `0`, `false`,
`0.0`, a null reference, an empty slice, an empty bounded list, the zero value
of every field of a struct. A hot swap keeps, adds, or (if the type changed)
resets such a global like any other, and the console Reset zeroes it again.
Exceptions: a `const` still needs an initializer; a fn-handle or lambda typed
global has no useful zero value and needs one; a **typed enum** global starts at
the raw value `0`, which need not be a declared variant (initialize it if
that matters).

A `struct`, fixed-`array`, or `slice` typed global now type-checks,
initializes, loads, and stores. This lifts the audit-M11 rejection that
limited globals to scalar initializers and required aggregates to be
initialized in a fn (`v3_up()`, `make_config()`).

- **Typed global-table layout.** The globals block is no longer a flat array of
  8-byte scalar slots; the per-global table carries an **offset and size** per
  global, with **8-byte alignment** for every slot. A scalar global occupies 8
  bytes at its offset (unchanged from v1). A **slice** global occupies **16
  bytes** — the two-word `{ptr, len}` representation of §4 — at its offset. A
  **struct** global occupies its tightly-packed Ember size (§2) at its offset
  (script-declared struct: packed field order; host-mapped struct: the host's
  supplied `sizeof`). A **fixed-array** global occupies `N * sizeof(T)` at its
  offset. Global load/store addresses the slot at `[globals_base + offset]`
  (the typed per-global offset), not the old `[globals_base + i*8]` flat-index
  form. (See `CODEGEN_SPEC.md` §16 for the codegen details; this section covers
  the type-system / layout contract.)
- **Const-initializer-folding rule.** A global's initializer is evaluated at
  **load time** by the host's `eval_global_initializers`, which folds the
  initializer into the typed globals block. A **struct** global initializer is
  folded field-by-field; a **fixed-array** global initializer element-by-element;
  a **slice** global initializer materializes the backing store and folds
  `{ptr, len}`. The folding rule is: an initializer that names a `const` aggregate
  (or a field/index chain into one) bakes that const's folded value; a **non-const**
  field/element initializer (one that is not a literal, a const, or a
  `try_eval_const_i64`-foldable expression) folds to **zero** for that field/element,
  and the rest fold normally. Sema warns about such an initializer (an error under
  `--strict-globals`). Concretely,
  `global cfg : Config = Config { name_id: 42, scale: 0.0f };` bakes `name_id
  = 42` and `scale = 0.0f` into the struct global's slot; a field whose
  initializer is a call or a runtime expression folds to zero. This is the
  same const-fold restriction the v1 scalar-globals path already enforced
  (a const-foldable initializer is a literal or a `try_eval_const_i64`-foldable
  expression — literals, `sizeof`/`offsetof`, and integer arithmetic on other
  foldable values; a `constexpr fn` call also folds via the constexpr-call
  pre-pass, §11.5), extended to aggregate
  fields/elements. A handle-typed global (e.g. a sync `spsc` handle) still
  needs a call initializer for the type-check and still starts at 0 until
  `@entry` reassigns it (the aggregate-globals pass did not add a handle
  literal — see `../../demo/concurrency/NOTES.md` K4 for that adjacent, still-open
  shape).
- **`.em` round-trip behavior.** A struct or fixed-array global round-trips
  through `.em` serialize → load → run identically: the typed globals block is
  serialized with its per-global offsets/sizes, the const-folded initializer is
  baked into the block, and the loaded module's globals block is laid out at
  the same offsets so a `[globals_base + offset]` load/store in the loaded code
  reads the same field. A **slice** global's 16-byte `{ptr, len}` carries a
  **relative pointer** into the module's own rodata/globals backing; on `.em`
  load the loader **relocates** that relative pointer to the loaded module's
  own backing store (the `EmReloc` kind for a slice-global's ptr field), so a
  slice global's `ptr` is valid in the loaded process. This is the slice `.em`
  relocation path. **Gap note:** if c3 flagged any slice-`.em`-relocation edge
  as a gap, it is recorded in `aggregate_global_test` as probe [8] (slice global
  `.em` round-trip with relative-ptr relocation) — that probe is green, so the
  relocation is verified; no open gap was flagged for the slice `.em` path in
  c3's final report. (A future host that loads a `.em` into a process whose
  address space differs from the serializer's would still need the standard
  relative-ptr relocation the loader already performs; no further gap.)
- **By-value use of an aggregate global.** A struct global may be passed by
  value as an arg (`useit(cfg)`) and returned by value (`getit().name_id`),
  copying from `[globals_base + offset]` — the same struct-by-value machinery
  c1 relaxed for local struct args/returns, now reading from the typed global
  slot instead of a local frame slot. This is the c1↔c3 interaction: c1 made a
  general-expr struct arg work (materializing a temp); c3 made a struct global
  readable as that arg's source. Pinned by `aggregate_global_test` probes [4]
  (struct global by-value arg) and [5] (struct global by-value return).

## 13. `match` + `for-each` type rules (2026-07-11)

Two Tier 1 control-flow features shipped 2026-07-11 whose type rules belong
in the type-system spec (the grammar is in `COMPILER_PIPELINE.md` §2/§2a, the
lowering is in `CODEGEN_SPEC.md` §17/§18).

### 13.1 `match` subject + pattern type rules

`match (expr) { pattern => body, ... _ => default }` — pattern matching with
no-fallthrough arms (unlike `switch`). The type rules:

- **Subject type.** The subject `expr` must be an **integer or `bool`** type
  (`is_int() || is_bool()`). Any other subject type (float, struct, slice,
  string handle) is a **compile error** ("match subject must be an integer or
  bool"). This is narrower than `switch`'s rule only in that `match` and
  `switch` share the same integer-or-bool constraint — neither accepts floats
  or aggregates as a scrutinee in v1. (Struct destructure patterns are a later
  refinement; v1 patterns are literals + `_` only.)
- **Pattern type.** Each non-wildcard pattern must be a **constant** — an
  `IntLit`, a `BoolLit`, or the name of a `const` with a whole-number value, which
  sema replaces by that value (anything else: "match pattern must be a literal
  constant (...) or the name of a const that is a whole number; a variable or an
  expression is not allowed here"; a const of another enum type is a type
  mismatch). `switch` cases follow the same rule. The pattern's type must **match the
  subject**: either the same type, or both integer (an `i32` pattern against
  an `i64` subject is accepted since both are `is_int()`; a `bool` pattern
  against an `i64` subject is a type mismatch). A type mismatch is a compile
  error ("match pattern type mismatch (match on T, pattern is U)").
- **Wildcard.** The `_` wildcard arm matches any subject value. At most one
  `_` arm is allowed (a second is a compile error, "match has more than one
  `_` wildcard arm"). The wildcard is the default/fall-through arm.
- **Exhaustiveness.** `match` does **not** guarantee exhaustiveness in v1 — a
  match with no wildcard and no matching arm falls through to the exit (no-op).
  A non-exhaustive match is not a compile error (unlike a non-void function
  missing a return path). The wildcard is the way to guarantee exhaustiveness.
  **Warning (GA-LANG-07 stage 1).** A `match` or `switch` on a typed enum or a
  `bool` with no `_` / `default` arm that leaves variants uncovered produces a
  *warning* (never an error; compile success and test results are unchanged) at
  the statement's line: `match on enum 'Color' is not exhaustive: missing
  variant(s) Green, Blue; add the arm(s) or a '_' arm`, `match on bool is not
  exhaustive: missing false; add the arm or a '_' arm`, and for `switch`: `switch
  on enum 'Color' has no default and does not cover variant(s) Green, Blue; add
  the case(s) or a default`. A variant is covered when an arm without a guard
  has its value; a guarded arm covers nothing. Untyped enums are not checked;
  integer subjects are checked only when an arm uses `|` or `..=` (see the
  paragraph on or-patterns and range patterns below).
- **No fallthrough.** Each arm is a separate branch; there is no `break` and no
  fallthrough-to-next-arm (the body jumps to the match exit). An arm body may
  be a block (`{ ... }`) or a single statement (`expr;` / `return ...;` / etc.).
- **Return-path coverage.** A `match` whose arms all return ends the function
  for the return-path check (§8) only when it cannot fall through: it has an
  unguarded `_` arm, or its unguarded arms cover every variant of a typed enum,
  both `bool` values, or (with `|` / `..=` items) every value of the integer
  type. Any other `match` may fall through, so the function still needs a
  trailing `return`. If an enum value outside its variants reaches such a
  match at run time, the function traps with `missing return in function 'f'`.

**Or-patterns and range patterns (GA-LANG-07 stage 2).** An arm (or a `switch`
case) may list several items separated by `|`; an item is a literal, a typed-enum
variant, or an inclusive range `lo..=hi` of literals (integer subjects only; a
negative end is written `-5..=-1`). The items are tested in source order and any hit takes
the arm (then its guard, if any). Each item is checked like a single pattern (literal
constant, type matches the subject); `lo` greater than `hi` is an error ("this range
is empty"); `lo..hi` is a parse error that says to write `..=`. An item that earlier
unguarded arms already handle completely can never match: an error when the arm uses
`|` or `..=`, a warning for a plain repeated literal (older programs compile
unchanged). When no unguarded `_`/`default` arm exists and the arms use `|` or `..=`
on an integer subject, the union of the unguarded items is compared with the range of
the subject's type: a gap is a warning naming it (`match on i64 does not handle 10 and
above; add a '_' arm`), and a full cover (a `u8` with `0..=127` and `128..=255`) makes
the match exhaustive for the all-returning rule of §8 (a `switch` too). A literal or
range end outside the range of the subject's type can never match and is an error for
`match` as for `switch` ("pattern 300 can never match: the match value is u8 (it holds 0
to 255)"; "case 300 can never match: the switch value is u8 ..."). Lowering:
single value = one Cmp; a range = `Cmp Ge lo` then `Cmp Le hi` (unsigned compares on an
unsigned subject), identical on the ThinIR interpreter, x64, arm64, WebAssembly (all from
ThinIR) and the x64 tree-walker. Arms with a single value keep their exact old code.

### 13.2 `for-each` iterable + element type rules

`for (x in slice) { body }` — iterates a slice, binding each element to `x`.
The type rules:

- **Iterable type (the `iterable()` hook).** Two iterable kinds are accepted:
  - a **slice** `T[]` (`is_slice == true`); or
  - an **array<T> handle** — an opaque `i64` from the array extension
    (`extensions/array/`) that sema has **proven** comes from `array_new`
    (an inline `array_new(esz, n)` call, or a `let` whose initializer is one,
    including a bare `let b = a;` alias of a tagged handle). A plain `i64`
    that isn't a provable array handle is a **compile error** ("for-each
    iterable must be a slice or array handle") — so `for (x in 42)` stays an
    error. Iterating a fixed array or bounded list directly is covered by the
    fixed-array bullet below.
  - a **fixed array** `T[N]` or a **bounded list** `T[..N]` (§16) that is a
    variable path (`for (x in arr)`, `for (x in pool.parts)`). The loop is
    desugared in sema into an index loop; a list re-reads `len` every iteration,
    so the body may `push`/`pop` it; `x` is a mutable copy of the element. A
    non-path iterable of these types (a call result, a literal) is an error
    ("needs a variable path"). The `arr[..]` view is no longer needed.
  Any other iterable type (struct, bool, float, a non-array-handle integer) is
  a compile error. The general `iterable()` hook for further collection types
  (map, host collections) is documented in `../ROADMAP.md`; only the slice and
  array cases are implemented now.
- **Element variable type.** For a slice, `x` gets the slice's **element
  type** (`T` from `T[]`). For an array handle, `x` gets the **inferred
  element type** — `u8`/`f32`/`i64` from the `array_new` `elem_size` (1→u8,
  4→f32, 8→i64). In both cases `x` is declared in a fresh per-iteration scope
  (the loop body's scope, with `x` declared before the body is checked). `x`
  is immutable per iteration (reassigning it is allowed but overwritten on the
  next iteration — it is a regular local, not a `const`).
- **Loop variable scoping.** `x` is in scope only inside the loop body
  (pushed/popped scope per `for-each`); it is not visible after the loop.
  `break`/`continue` inside the body target the for-each (break exits, continue
  runs the index increment + budget charge then re-tests).

## 14. `map<K,V>` extension API (2026-07-11)

The `map` extension (`extensions/map/`, `ember_ext_map`) ships a `map<K,V>`
host-store type — an **opaque i64 handle** backed by a host-side
`std::unordered_map<int64_t,int64_t>`. It is a Tier 0 standard addon
(`../ROADMAP.md` Tier 0), registered via `register_natives` the same way as
the other addon extensions (`extensions/README.md`). The handle is a 1-indexed
slot into a process-wide vector of maps (same pattern as `ext_array`/
`ext_string`). All ops are bounds-checked + exception-safe (an invalid handle
returns 0 / is a no-op, not a crash).

**v1 key/value convention.** `K` and `V` are both **`i64`** in v1 (the
opaque-handle convention). Typed keys/values are a v2 concern. A host that
needs string keys hashes them to `i64` first (the host's responsibility, not
the extension's). This keeps the extension a pure `NativeSig` addon with no
type-system change — `map` is not a script-visible generic type, it is an
i64 handle with a documented host-side representation.

**API** (all natives take the handle as the first i64 arg, return i64):

| Native | Signature | Behavior |
|---|---|---|
| `map_new` | `() -> i64` | Allocate a fresh empty map; returns its handle (1-indexed). |
| `map_set` | `(i64 h, i64 k, i64 v) -> i64` | Insert/overwrite `k -> v`. Returns 0 (void convention). |
| `map_get` | `(i64 h, i64 k) -> i64` | Look up `k`; returns the stored value, or **0 if missing** (a missing key and a stored 0 value are indistinguishable — use `map_contains` first if 0 is a meaningful value). |
| `map_contains` | `(i64 h, i64 k) -> i64` | Returns 1 if `k` is present, 0 otherwise. |
| `map_length` | `(i64 h) -> i64` | Returns the number of entries. |
| `map_remove` | `(i64 h, i64 k) -> i64` | Removes `k` if present; returns 0 (void convention). |
| `map_clear` | `(i64 h) -> i64` | Removes all entries; returns 0 (void convention). |

**Bounds behavior.** An **invalid handle** (0, or a handle not in the store)
is a no-op for every op: `map_set`/`map_remove`/`map_clear` return 0;
`map_get` returns 0; `map_contains` returns 0; `map_length` returns 0. A
**missing key**: `map_get` returns 0 (not a trap); `map_remove` is a no-op;
`map_contains` returns 0. There is no OOB trap — the only failure mode is the
0-return for an invalid handle or missing key.

**No operator overloads.** `map` has no `OpOverloadTable` entries (like
`ext_array`/`ext_sync`/`ext_lifecycle`, it is a method-call-native extension).
`map` values are passed and returned as plain i64 handles; the host owns the
storage. See `extensions/map/ext_map.hpp` for the C++ contract +
`examples/ext_map_test.cpp` for the ctest coverage (registration smoke +
happy-path set/get/contains/length/remove/clear + bounds: invalid handle,
missing key).

## 15. Enums — untyped + typed (2026-07-11)

ember has two enum forms. Both are C-style named-constant declarations; they
differ in whether the enum name is a real type.

### 13.3 `for (i in a..b)` / `a..=b` (GA-LANG-16)

`for (i in lo..hi) body` is desugared by the parser, before sema, to
`{ let __tc$fNh = hi; for (let mut i = lo; i < __tc$fNh; i += 1) body }`
(`..=` uses `<=`). A literal `hi` is used in place (no hoisted let). The loop is a plain
`ForStmt`, so every back end emits exactly the code of the C-style loop (the hoist is
outside the loop). Sema rules: both ends must be integers (a typed enum counts); an
untyped integer literal on one end takes the other end's type (`LetStmt::adopt_from`);
two literals give i64; `i` is flagged (`LetStmt::range_var`) and any assignment, compound
assignment, `++` or `--` on it is an error that names the C-style loop as the way out; an
inclusive range whose literal end is the largest value of the counter type is an error
(`k in ..=255` on a `u8` would wrap). A non-literal inclusive end is hoisted with a hidden
flag so that an end equal to the type's maximum still ends after that value:
`{ let m = hi; let mut d = false; for (let mut i = lo; !d && i <= m; (d = (i == m)) ? i : (i += 1)) body }`
(this costs a few more units per round than the plain loop; a loop with a literal end is unchanged). `for (x in slice)` is unchanged.


### 13.4 `assert(cond[, "text"])` (GA-LANG-08)

A statement. Sema (`tc_rewrite_assert`, before the statement is checked) rewrites a call of
`assert` with no user-defined `assert` in scope into `if (cond) {} else { ThrowStmt{assert_trap} }`.
The condition must be `bool` ("assert needs a bool condition (got T); write a comparison"), the optional
second argument a string literal, else an error. The trap statement lowers to a `Trap` terminator with
`TrapReason::AssertFailed` (ordinal after `OutOfMemory`), the assert's line:col and an interned detail
`assertion failed[: text]` (`ThinTerm::trap_text`, not serialized: a loaded `.em` keeps the reason and
loses the text). The interpreter, x64, arm64 and WebAssembly emitters and the x64 tree-walker all emit
it; it is not catchable by try/catch, runs no defers, and is allowed in `@realtime` code. Debug builds
(`--debug`, the console) add `file:line:col in fn` through the usual trap-location tables.

### 13.5 Struct field defaults (GA-LANG-16)

`struct P { x: i64 = 3; }` — a `FieldDecl` may carry a `DefaultValue` (bare int / float / bool / string
literal, a leading `-` allowed on numbers; the parser rejects anything else). Sema checks the kind against the
field type at declaration ("default for field 'x' of 'P' does not match its type"). `fill_struct_defaults`
appends a synthesized literal for each omitted defaulted field to a `StructLit` (and a braced `new`) before its
fields are checked, so adaptation (`i32`, `f32`) and every back end see a complete ordinary literal. A field
without a default must still be written. `let p: P;` and a global without an initializer stay zero-filled.

### 15.1 Untyped enums (shipped v1.0)

`enum E { A, B, C }` declares named constants. Variants are **i32 values**,
auto-incrementing from 0 (or from the last explicit `= constexpr_int_expr` /
`= constexpr_fn_call`); an explicit value sets the next base. `E::A` is an
`EnumAccessExpr` that sema rewrites **in place** to an `IntLit` carrying the
variant's i32 value (sign-extended into the `IntLit`'s i64 storage field), so
by the time `check_expr` runs there are no `EnumAccessExpr` nodes left —
codegen, the const-folder, the switch case-value check, and the globals
initializer evaluator all see an ordinary integer literal. **An untyped enum
name is not a type** — `let x: Color = ...` (for an untyped `Color`) is a clean
sema error. Duplicate variant names / duplicate explicit values within one
enum are errors (stricter than C). See `COMPILER_PIPELINE.md` §2a/§4.

### 15.2 Typed enums (`enum E : T`) (shipped 2026-07-11)

`enum E : T { ... }` (e.g. `enum Color : i32 { Red, Green, Blue }`) makes the
enum name a **real type** backed by the integer `T` (`T` must be an integer
primitive). The typed-enum registration runs in sema Pass 1.4
(`register_typed_enums`, before `resolve_type`): it records `E -> T`'s prim in
`typed_enum_backing` and interns the enum type in `typed_enum_types`. The type
is distinct from its backing integer: `Type::same` distinguishes `Color` from
`i32`, so a `Color`-typed slot and an `i32`-typed slot are not interchangeable.

- **Variant literals carry the enum type.** `Color::Red` lowers to an `IntLit`
  whose type is `Color` (not plain `i32`) — `EnumAccessExpr` looks up
  `typed_enum_types` and stamps the `IntLit` with the enum type when present.
  So `let c: Color = Color::Red;` type-checks (the literal is `Color`-typed).
- **enum→int implicit widening is allowed.** A typed-enum value widens to its
  backing integer, and on to `i64`, via a synthesized `CastExpr` — so
  `return c;` from an `i64` fn works (codegen sign-extends the i32 backing
  value). A typed enum also satisfies `is_int()` for `match`/`switch` subject
  and index-position checks.
- **int→enum is not implicit.** A raw integer literal `let c: Color = 5;` is a
  **sema error** ("let type mismatch (Color = i64)") — `adapt_int_lit`
  refuses to re-type a raw literal to a typed-enum type, and
  `can_implicitly_convert(Color, i64)` is false (only enum→int widens). A typed-enum
  value comes from a `Color::Variant`, another `Color` binding, or the explicit
  checked cast in the next bullet.
- **`n as E` (2026-12): a whole number to a typed enum, checked.** The operand is any plain integer type (not another enum,
  not a float or bool). A constant operand that is the same number on every back end (the exact fold `try_eval_const_index_exact`:
  literals and arithmetic whose every step stays inside its type) and is no value of `E` is a
  compile error naming the values (`5 is not a value of enum 'Dir' (its values are 0, 1, 2); write a variant such as 'Dir::N'`). Any
  other operand, a constant expression that may wrap at a narrow width included (`((200 as u8) + (100 as u8)) as E` is 44, not 300),
  sets `CastExpr::enum_check` and the sorted, merged ranges of E's values (`enum_ranges`); every back end tests the number
  against them (ThinIR: `Cmp` + branch to a `Trap` terminator in `thin_lower.cpp`, which the interpreter, the x64 and arm64 emitters and
  the WebAssembly emitter already handle; the x64 tree walker `codegen.cpp` does the same compare chain) and traps with reason `bounds
  check` and the text `enum cast: the number is not a value of enum 'E' (its values are ...)`. The number itself is not in the text (a
  trap carries only a fixed text on every back end; naming the number needs a trap operand in each emitter, open). The ranges are cut
  to what the operand type can hold first, so a `u64` with the top bit set or an `i8` -1 never matches a variant by wrapping; a value
  of a `u64`-backed enum above `i64`'s largest is reached from a `u64` only (`enum_cast_test_ranges` in `ast.hpp`, shared by both
  lowerings). The compile-time evaluators (a `const` or a global's start value, a `constexpr` call, `static_assert`) judge a cast
  that carries `enum_check` with `enum_cast_value_ok`: `const D: Dir = K as Dir;` with `K` no value of `Dir` is a compile error
  (`const 'D' initializer casts 9 to enum 'Dir', and that is not a value of the enum`). Limits: an enum with more than 64 separate
  runs of values cannot be the target of a run-time cast, and one program may ask for at most 20000 such range tests in all (each
  cast is a compare chain over the runs, so a short script could otherwise buy gigabytes of code). The cast
  to an untyped enum, from a float, bool or another enum says how to write it (`go through a whole number: x as i64 as E`). Within
  `static_assert`, `sizeof(E)` (the backing type's size) and `E::A as i64` fold.
- **Comparison.** A typed-enum value may be compared to an integer literal
  (the enum widens to int for the compare); two typed-enum values of the same
  enum compare as their backing integers.
- **Enum-from-constexpr-expr.** A variant's explicit value may be a `constexpr
  fn` call: `X = base()` where `base` is a `constexpr fn`. `resolve_enums`
  folds the call to an `IntLit` via the constexpr-call pre-pass
  (`lower_constexpr_calls_expr`, §11.5) **before** the `try_eval_const_i64`
  const-check, so `X = base()` resolves to the folded constant. The constexpr
  fn remains callable at runtime too (it is a normal fn that **can** be
  const-evaluated, not one that **must** be).

Untyped enums (§15.1) are unchanged (backward compat). Pinned by
`typed_enum_test` (ctest) + `tests/lang/{valid_typed_enum,
valid_typed_enum_match,valid_enum_from_constexpr,sema_invalid_int_to_enum}.ember`.
See `COMPILER_PIPELINE.md` §2a (grammar) + §4 (sema passes) and `ROADMAP.md`
Tier 1 (Typed enums entry).

### 15.3 POD payload enums / tagged unions and payload errors (GA-LANG-13, PR #221)

An enum with at least one struct-style variant declares a **POD payload enum**
(tagged union), optionally with an explicit integer backing type for the tag:

```ember
enum Shape {
    Circle { r: f32 },
    Rect { w: f32, h: f32 },
    Empty,
}
enum Packet : u8 { Bytes { data: u8[4] }, Ping }
```

- **Layout:** tag of the backing integer type (`i32` by default, or any of
  `i8/i16/i32/i64/u8/u16/u32/u64`) followed immediately by a packed payload
  region `u8[max_payload]` sized to the largest variant (no alignment padding).
- **Construction & matching:** variants are constructed via
  `E::Variant { f: v, ... }` (or `E::Empty` for unit variants) and inspected
  via exhaustive `match` (with optional guards; guarded arms do not satisfy
  exhaustiveness). Direct field access, explicit discriminants, arithmetic,
  comparisons, and casts on payload enums are sema errors.
- **POD restriction:** payload enums cannot contain GC references (`*T`,
  directly or nested), cannot be recursive, and cannot contain lambdas.
- **Throwing and catching (Slice 2, GA-LANG-15):** POD payload enums may be
  thrown (`throw Err::Code { v: 7 };`) and caught (`catch (e: Err) { ... }`)
  up to `context_t::MAX_THROWN_PAYLOAD_BYTES` (256 bytes). Pending `defer`s
  unwind across frames before the matching `catch` runs; duplicate `catch`
  clauses for the same enum are rejected. Uncaught throws raise
  `UnhandledThrow`. Pinned by `tests/lang/valid_payload_enum.ember`,
  `tests/lang/valid_payload_error_{basic,max_size,propagate_defer}.ember`, and
  `tests/lang/runtime_trap_payload_error_uncaught.ember`.

## 16. Bounded lists `T[..N]`, zero-default globals and repeat literals (typed containers phase 1, 2026-12)

Design: `../planning/plan_TYPED_CONTAINERS.md`. Phase 1 adds the bounded list
`T[..N]` (a fixed-capacity, variable-length list), zero-default globals of every
type (§12.2) and the repeat literal `[v; N]` (§12.1). Growable lists `T[..]` are §17.
Maps `map[K]V` are §18. User
generics remain a non-goal: `T[..N]` is a compiler-known closed type, not a
generic.

### 16.1 Representation and element types

- Layout: the packed struct `{ len: i64; items: T[N] }`. `len` is at offset 0,
  the elements at offset 8, so `sizeof(T[..N]) == 8 + N * sizeof(T)`. The type
  is an ordinary named-struct type internally (the compiler synthesizes the
  layout once per spelling), which is why every backend, the `.em` globals image
  and the console hot swap handle it without new instructions.
- **All-zero bytes are the empty list**, so a no-initializer declaration, a
  zeroed local or a zeroed globals image is a valid empty list.
- `N` must be a positive integer literal or the name of an integer `const` (§16.9); `T[..0]` is an error. The capacity
  is a compile-time constant, `cap(c)`.
- Element types are plain data only: integers, floats, `bool`, enums, structs
  of plain data (including structs that contain lists), fixed arrays and other
  bounded lists. Rejected: GC pointers/boxes (`*T`), slices, handles, fn handles
  and lambdas (callables), and any element type that would make the list
  recursive.
- Invariant `0 <= len <= N`. Source code cannot write `len` (not even
  `c.len = 0`, `c.len += 1`, `c.len++`) and cannot name the element array; the
  backing field is not part of the language (`offsetof`, `.items` are errors).

### 16.2 Declaring and initializing

```
global pool: Part[..64];                                  // no initializer: empty
global seeded: Part[..4] = [Part { x: 1, y: 2, life: 3 }]; // baked at load time
global nums: i64[..8] = [];                               // explicit empty
fn f() {
    let mut a: i64[..4];                  // empty, zeroed on every execution
    let mut b: i64[..4] = [1, 2, 3];      // len 3
    let mut c: i64[..4] = [0; 3];         // repeat literal: len 3
}
struct World { parts: Part[..32]; n: i64; }   // list as a struct field
```

A literal with more elements than `N` is a compile error. Global initializers
are baked into the globals image, so a global list needs no run-time code and
its zero state is pinned by fixtures. A list literal is accepted in `let` and
global initializers (including nested inside a global struct-literal field);
to refill a list later use `clear` and `push`.

### 16.3 Builtins

Builtins are **type-directed**: they apply only when argument 1 is a bounded
list, so a user function named `push`, `pop`, `len`, `cap`, `clear`, ... keeps
working for every other argument type. Argument 1 must be a variable path
(`c`, `w.pools[i].parts`, `p.parts`): a call result or other impure expression
is an error. Both spellings work: `push(c, v)` and `c.push(v)`. Evaluation
order: index expressions in the path, then the index argument, then the value.

| Builtin | Kind | Effect | Traps |
|---|---|---|---|
| `push(c, v)` | statement | append `v` | `len == N` (bounds check) |
| `pop(c)` | expression or statement | remove and return the last element | `len == 0` (bounds check) |
| `insert(c, i, v)` | statement | insert at `i`, shifting the tail up | `len == N` or `i > len` or `i < 0` |
| `remove(c, i)` | statement | delete at `i`, shifting the tail down; returns nothing | `i >= len` or `i < 0` |
| `remove_swap(c, i)` | statement | delete at `i` by moving the last element into the hole (O(1)); returns nothing | `i >= len` or `i < 0` |
| `clear(c)` | statement | set `len = 0`; element bytes are kept | none |
| `c.len`, `len(c)`, `c.len()` | expression | current length (an `i64`) | none |
| `cap(c)`, `c.cap()` | expression | capacity `N`, a compile-time constant | none |

Notes: the index argument may be any integer type (it is range-checked as an
unsigned value, so a negative signed index traps). All traps are the existing
"bounds check" trap. `push`, `insert`, `remove`, `remove_swap` and `clear` are
statements; using them as an expression, or in `defer`, is an error. `return
pop(c)` and `f(pop(c))` with a **struct** element are rejected like `return
a[i]`; assign to a local first (`let e = pop(c); return e;`). Likewise for
`f(c[i])` with a struct element: copy it to a local first.

### 16.4 Indexing and views

- `c[i]` reads and writes element `i`; it is checked against `len`, not against
  `N` (so `c[len]` traps even when there is spare capacity). `c[i]` may be a
  compound-assignment or `++`/`--` target.
- `c[..]` and `c[a..b]` produce `T[]` slice views of the live elements and
  follow the slice escape rules of §4 (a view cannot be returned, stored in a
  global, or kept past the list's frame). The upper bound is checked against
  `len`. **No views of a list that lives inside a GC object** (the rule
  in §4, "No views of GC storage", which also covers fixed arrays): index it
  instead (the view could outlive the object).
- **Lists are not passed or returned by value.** Pass a view (`f(c[..])`).
  Structs that contain a list are passable and returned by value like any
  struct; they copy `len` plus all `N` slots.

### 16.5 for-each

**Index calls.** `c[f()]` where the index runs script code reads `len` after the index was worked out: it is written as the view
`c.items[f()..c.len][0]` (a view takes base, lower bound, upper bound in that order; the lower bound traps when negative or above `len`,
element 0 traps when it equals `len`). A list inside a GC box keeps the old order, because the call could drop the box the length
would be read through; so does a list inside an element of a growable list or a value of a map, because the call could grow that and
move the element (the new order would read the new length and write the block the element left). A stop of the rewritten form
keeps the plain text "index out of range": the numbers of the view are not the index and length the author wrote.

`for (x in c)` over a bounded list or a fixed array variable path is desugared
in sema into an index loop (§13.2). For a list the loop **re-reads `len` on
every iteration** (the body may push or pop, and a pop that shrinks the list
ends the loop). Index subexpressions of the path (`w.pools[k].parts`) are
evaluated once. `break`, `continue`, `defer` and coroutine yields work as in a
hand-written loop. `x` is a mutable copy of the element.

### 16.6 Safety and cost

`len` lives in memory that is not private to the compiler: the `.em` globals
image, host writes (console or extension code) and data races between
coroutines or threads can all forge it. So every element access makes **two**
checks on one loaded `len` value: `len <=u N` (the stored length is sane) and
`i <u len` (the index is in range). Cost, exact claim: **two compare-and-branch
checks per element access (`len <= N`, then `i < len`); a fixed array costs
one.** The index check uses the same unsigned compare as a fixed array, so a
negative index traps. A `c[..][i]` access through a fixed array view uses a
fast path that does the same two checks on one `hi` value without building the
slice; measured `--dump` bytes for `a[..n][i]` (no passes / full passes): 924 /
732 before the fast path, 646 / 544 after. The ThinIR and every backend are
unchanged; no new instruction, trap reason or context field exists.

**Frame budget.** Bounded locals count against the 32 KiB frame budget like
fixed arrays do, so put big pools in `global` declarations. The list builtins
and literals are desugared into plain code. A statement on a list or a map (a
`push`, `insert`, `pop` or `remove` call, `xs[i] = v`, `m[k] = v`, `ys = xs`, a
`for` walk) keeps its temporaries only while it runs: the next statement, and a
sibling block, reuses the same frame bytes (section 17.6). The temporary copy of
a struct-valued list-literal element in a `let` still lives to the end of the
function, so a function with very many such `let`s of a large element can still
exceed the budget; the error names the bounded-list operation. Split such a
function, or move the sites into helpers.

**Mutability.** Declare a list you mutate with `let mut`. Writes to a `const`
list (`c[i] = v`, `push`, `pop`, `insert`, `remove`, `remove_swap`, `clear`) and
passing a view of one to a callee that writes are compile errors under the deep
const rule (§11.5). Locals that are not `const` are not otherwise
mutability-checked for element stores yet.

### 16.7 Console hot swap and Reset

A hot swap keeps a list global only when its type **and element layout** are
unchanged: a changed capacity, a changed element struct (even through a
nested field) resets that global to empty and reports it in `ec_stat(9)`. The
console Reset restores the baked initializer: a no-initializer list is empty
again, a seeded list is back to its literal.

### 16.8 Limits (phase 1)

- A `const` list is not folded into another global's initializer: a global
  initializer that reads `L.len` or `L[i]` of a const list warns and starts at
  zero.
- No repeat literals for slice targets.
- No array literals in the fields of a *local* struct literal (they work in
  global initializers).
- A local repeat literal cannot hold fn handles or lambdas.
- `sizeof(T[..N])` is a plain run-time-foldable expression; `static_assert`
  with `sizeof` is not accepted on this base (a pre-existing limit).
- `T[..]` (growable) is §17; `map[K]V` is §18.

### 16.9 Named-const sizes

`T[NAME]`, `T[..NAME]` and `[v; NAME]` accept the name of an integer `const` global, optionally
namespaced (`ns::CAP`; a bare name inside `namespace ns` tries `ns::NAME` first). The const must
be declared before the use in the source text; a forward reference, a non-const global, a
non-integer const or an initializer that is not a foldable integer expression (literals, unary
minus, `+ - * / % << >> & |`, integer casts and earlier integer consts) is a parse error, as is a
value that is zero, negative or above `u32` max. The initializer is evaluated in the const's own declared
integer type, so a size always equals the const's run-time value: untyped literals adopt the other
operand's type, casts apply their width, and an intermediate or final value that does not fit its
type (`const B: u8 = A + 2` with `A = 255`, or an `i8` intermediate) makes the name a non-integer
const (parse error) instead of wrapping. Inside a namespace a size name must not be declared later
in that namespace while an outer const of the same name exists; that is a forward reference and
a parse error, never a silent bind to the outer const. The parser replaces the name by its number, so
the type, the synthesized list struct name and the layout are identical to the literal form.
Editing the const changes the type, so console hot swap resets a global of that type.

## 17. Growable lists `T[..]` (typed containers phase 2, 2026-12)

Design: `../planning/plan_TYPED_CONTAINERS.md` §4.2 to §4.14. A growable list has no fixed capacity.
It is a compiler-known closed type like `T[..N]` (§16), not a generic.

### 17.1 Representation

- A list is a **fixed place** of 16 bytes in the globals block: `{ ptr: u64, len: i64 }`, the same layout as a slice
  (K2: absolute 64-bit pair). Internally the type is `struct { s: Core[1] }` with `Core = struct { v: T[] }`, so every
  operation is an ordinary index, field or view of the phase-1 machinery plus one of seven natives
  (`__ember_list_push`, `_insert`, `_pop`, `_remove`, `_remove_swap`, `_set_len`, `_reserve`; shape
  `(u8[] place[, i64]) -> i64`). A refusal returns -1 and raises a pending trap, so the bounds check that follows the
  call stops the program on every back end.
- The memory belongs to a **`ListStore`** owned by the module (host side) and is freed only with the module. A block
  that a growth replaces is **kept** until then, so a view taken before the growth still points at valid, old memory.
  This is what makes views safe without a barrier: no script can read, write or free memory that is not its own.
- The store checks at every operation that the place is one of the module's list places and that the pair stored there
  is the pair it last published. A host that zeroes the block (console Reset) makes every list empty; any other change
  is refused with a trap.
- The element type is plain data: numbers, `bool`, enums, structs, fixed arrays and bounded lists of those. Rejected:
  `*T`, slices, handles, callables, `string`, and a list in a list.

### 17.2 Where a list may be declared

- A **global** `global xs: T[..];` (no initializer; `= []` is accepted; `const` and any other initializer are errors).
  Fill it in `@entry`.
- A **field of a global struct**, in an array element of a global, to any depth. Not a field of a GC object, and not a
  local struct or a struct passed by value (a struct that holds a list cannot be copied: `a = b` for such a struct
  is an error).
- A **local** `let xs: T[..];`, `let xs: T[..] = [];`, `= [a, b]` or `= other_list` (a copy). The local is a
  reference to a hidden global of the module that the declaration empties, so a list used every tick allocates nothing
  once it has grown. A function that contains one may not run again before it ends: it is refused when it can reach
  itself through direct calls, an indirect or lambda call or `coroutine_next`/`thread_join`, and when it yields.
- **Parameter** `l: T[..]`: a **reference** to the caller's list (internally the one-element slice of the list's core,
  printed `T[..]`). The argument is the list itself by name (`xs`, `world.walls`), never a view or a copy. A reference
  cannot be stored, returned, captured, assigned or passed through a function handle.
- A function cannot return a list.

### 17.3 Operations, order of evaluation, costs

`len`, `l.len`, `push`, `pop`, `insert`, `remove`, `remove_swap`, `clear`, `l[i]`, `l[..]`, `l[a..b]`, `for (x in l)`,
`reserve(l, n)`, `resize(l, n)`, `for (i, x in l)`; no `cap`. `ys = xs` copies the elements (the target keeps its memory); `xs = [a, b]` replaces them.
In a statement the value is worked out first, then the index, then the element is looked up; an index that calls a
script function is an error (the list could move while it runs: compute it into a local first).

An index (or the bound of a view) **inside** an element, `l[0].items[f()]`, may call a script function: the element is found first, then `f` runs. It is
an error when `f` can move the elements of `l`: through `push`, `insert`, `reserve`, `resize`, a copy into it or a new key (the block moves), or by
taking a key out of a map (the values behind it move up). This is decided after all functions have been checked, over everything the call can reach
(`tc_check_moving_elements`): direct calls; a call through a local that only ever holds `&f` or a lambda runs just those; any other call through a handle
or a lambda can run every function of that number of parameters whose handle is taken;
for `coroutine_start`, `coroutine_next`, `thread_spawn` and `thread_join` every function whose handle is taken. A list is known by its type and by the
global it lives in; a reference parameter stands for the lists that the calls hand it, and what is reached through a view counts as any list of its type
that lies inside a struct or an array (a list that is a variable by itself is never behind a view).

**Phase 4 forms (2026-12).** `for (i, x in l)` is the same loop as `for (x in l)` with `i` (an `i64`, a copy) declared first and `x` second; it is
also accepted on a bounded list and a fixed array named by a variable path, and is an error on a slice or an expression
(a loop with two variables walks a map or a list that is named by a path). `resize(l, n)` is a statement: for a growable list it is the
store's `set_len` (negative `n`: a bounds trap naming the list; growth zeroes the new places and is charged like `reserve` plus the zeroed bytes
and takes the memory from the quota); for a bounded list it checks `n` with one index into `items` (`items[n - 1]`, or `items[n]` when `n` is 0: a negative `n` or one above the capacity is a bounds-check trap; `n` is any whole number type, a float is refused like a float index),
zeroes the places from the old length up and sets the length. `keys(m)`/`values(m)` are not values: they are accepted only as the
right side of `ys = keys(m);` or `let ys: K[..] = keys(m);` (the same for `values` and the value type), and lower to the length of the map,
`reserve` and `clear` (assignment only), and a loop of `push` of the unchecked key (value) view in the order of the map. Maps with text keys
or text values are refused (a list of texts does not exist yet). A program's own `keys`, `values` or `resize` (a function, a native or a
variable, also a function of the namespace the call is in) keeps its meaning for every call: these words came with phase 4, and an
older program may already have them.

Growth doubles from 8 elements; `reserve` on a list without memory gives exactly `n`; `clear` keeps the memory.
Costs (budget units, same on every back end): `l[i]` 9, `len` 8, `push` 25, `pop` 16, `insert` about 30,
`remove`/`remove_swap`/`clear`/`reserve` 20, one `for` round about 26; a growth also charges the moved bytes
(`len * sizeof(T) / 16`).

### 17.4 Limits and traps

The lists of a module share one quota: 16 MiB on the console, 256 MiB elsewhere (`--mem-limit`). An operation that would
exceed it changes nothing and traps with the list's name. Every trap text names the list and the numbers
(`pop: the list 'xs' is empty`, `insert: index 3 is outside the list 'xs' (2 elements)`).

### 17.5 Hosts

The console, `ember run`, the compile-state path and the conformance runners provide the store. A host that does not
register the natives rejects a program with a list ("growable lists are not available here"); `emit-em` refuses a
program with a list; `bundle` and `link` do. Hot swap (console): a global of the same list type keeps its elements (the new module
adopts the old blocks); a struct that holds a list starts over. On the WebAssembly back end the self-contained form
refuses lists (`aggregate_slot`) and the imported-memory form runs them with host natives that behave the same.

### 17.6 Frame bytes of list and map statements (2026-12)

Every statement on a list or a map is written by the compiler as a block of plain code with hidden `let`s (the
frozen index, the walk's counter, the element value, the key as a text), and the code of a walk or a `put` makes its
own value homes in the frame. These temporaries are dead when the statement ends. The lowering therefore gives them
back: a **statement scope** is the extent of that block, and

- a scope holds its own slots **plus the largest of its nested scopes**: a walk inside the body of a walk, a list copy in
  a loop body or a `put` inside a walk starts after the slots the outer statement holds and never on them;
- sibling statements, and the statements one after the other in a block, start at the same place;
- only memory the lowering writes and reads itself is given back (hidden `let`s, slice and address homes, the homes of
  intermediate values). A user variable, a string or array literal buffer, a lambda environment and anything a view may
  point into is never shared;
- the layout is only used when a check over every definition and use of every value shows that no value leaves the
  scope it was made in; otherwise the function is lowered again with every temporary on its own bytes (the layout of
  before). It is also not used when an IR pass manager, an inliner or GC roots are in use (a pass may move or reuse a
  value across statements); `ember run --passes ...` and `emit-wasm` with its default passes keep the old, larger frames. The console shares on every
  back end (it lowers a cart once, without passes, for the interpreter, the native JIT and its WebAssembly route).

Measured with `list_frame_test` (the frame of `main`, x64 lowering): 78 text walks 33,264 bytes before, 1,728 after;
78 number walks 22,016 before, 960 after; 78 `push` 8,160 before, 144 after; 78 `ys = xs` 32,592 before, 320 after.
400 text walks were refused (`stack frame ... exceeds the 131072-byte limit`) and lower in 6,880 bytes. What each extra
statement still costs is its string literals (decrypt buffers) and the walk variable of a text map (16 bytes). The
tree-walking compiler of the Windows command line (`codegen.cpp`) sizes its frame before it compiles and does not share:
its frames are as before, which is always safe.

## 18. Maps `map[K]V` (typed containers phase 3, 2026-12)

Design: `../planning/plan_TYPED_CONTAINERS.md` §4.2 to §4.14. A map is a growable place like a list (§17): a fixed place in the
globals block, memory owned by the module's `ListStore`, freed with the module. It is a compiler-known closed type, not a generic.

### 18.1 Representation

- The place is **32 bytes**: two slice pairs, the keys `{ptr, len}` then the values `{ptr, len}` (both always of the same length).
  Internally the type is `struct { s: Core[1] }` with `Core = struct { k: K[]; v: V[] }`; the parser names it `map[K]V`
  (no user struct name can start with `map[`; every predicate in `typed_containers.hpp` asks for the map name first, so
  `map[u32]Part[..8]` is a map to bounded lists, never a bounded list).
- Keys and values lie in two **dense arrays in insertion order**. The store keeps a hash index (`uint32` slots, a power of two of at
  least twice the capacity, linear probing, no tombstones, rebuilt in index order on growth and on `remove`). The index answers
  "where is this key" and is **never walked**: iteration reads the key array, so the order and the work are the same on every machine.
  The hash is splitmix64's finalizer, with no seed and no address in it.
- Every operation is an ordinary index of the values slice plus one of four natives `__ember_map_find` (silent), `_at` (traps
  with the message), `_put` (finds or adds), `_remove`; shape `(u8[] place, i64 key) -> i64`; `clear` and `reserve` go through the
  list natives `_set_len` (0) and `_reserve`, which take a map place too. A refusal returns -1 and raises a pending trap; the
  bounds check after the call stops the program on every back end. A list native on a map place (and the other way round) is refused.
  The key is passed as an `i64` (a cast, a bool as 0 or 1); the store keeps the low `sizeof(K)` bytes.

### 18.2 Types and rules

- **Keys:** integers, `bool`, typed enums (`a map key must be an integer, bool or enum (got f32)`).
  **Values:** the element rule of §17.1 (plain data; no list or map inside a map).
  In `map[K]V` every suffix after `V` belongs to `V`: `map[u32]i64[4]` maps to arrays.
- Where a map may be declared, parameters (`m: map[K]V` is a reference to the caller's map), copies (`ys = xs;` copies keys and
  values in order; `let c: map[K]V = xs;`), locals (a hidden global that the declaration empties) and every refusal are the rules of §17.2.
  A map starts empty; a literal initializer (`[]` included) is an error.
- **Order:** `for (k in m)` gives the keys in the order they were **first put in**. Writing a known key keeps its place;
  `remove` keeps the order of the others; a key removed and put in again goes to the end. The length is re-read every round and
  changing the map while walking it never traps (a key added in the body is visited; a removed one makes the next move into its place).
- No views: `m[..]` is an error (`a map cannot be viewed as a slice`).

### 18.3 Operations and costs

| Operation | Meaning | Traps | Units (statement incl.) |
|---|---|---|---|
| `m[k]` | the value; the key must be there | unknown key: `the map 'loot' has no key 17: test with has(loot, k) or read with get(loot, k, d)` | 22 for `s += m[k]` |
| `m[k] = v;` | adds the key when new (value first, then the key) | quota | 32 |
| `m[k] += v`, `m[k].f = v` | the key must be there | as `m[k]` | 22 |
| `has(m, k)` | `bool` | | 21 in an `if` |
| `get(m, k, d)` | the value, or `d` (worked out only when the key is missing) | | 38 (the key is looked up twice) |
| `remove(m, k)` | statement; an unknown key is no error; O(n), keeps the order | | 22 for a miss |
| `len(m)`, `clear(m)`, `reserve(m, n)`, `for (k in m)` | as for lists | | 10, 18, |
| `for (k, v in m)` | the key, then a copy of its value (a text: a `u8[]` view into the letters, as for a key) | | one round about 40 |
| `ys = keys(m)`, `ys = values(m)` | copy the keys (values) in order into the list `ys`; see §17.3 | quota | `reserve` + `push` per entry |

Work charged on top (budget units, before anything changes): a lookup `probes / 4`; a growth `moved bytes / 16 + entries / 2 + rebuild probes / 4`; `remove`
`shifted bytes / 16 + index slots / 16 + rebuild probes / 4` (the index table is filled again from the keys; without collisions that is about one probe per entry); clearing a map with entries `index slots / 4`. Keys chosen to collide therefore cost what they take
(`tests/list_safety/budget_map_collide.ember`: 30,000 colliding keys end with `budget exceeded`).
A map holds at most 2^28 entries; growth doubles from 8 (`reserve` on an empty map gives exactly `n`); the quota is the lists' quota
(16 MiB on the console).

`m[k] = v` is a statement (`write a map entry as a statement on its own line`); a key that calls a script function in a read is an
error (compute it into a local first), as are `m[k] op= f()` and `get(m, f(), d)`.

### 18.4 Hosts

As §17.5: the console, `ember run` and the conformance runners provide the store; a host without the natives rejects a program with a
map ("maps are not available here"); `emit-em`, `bundle` and `link` refuse. Hot swap: a map global of the same type and the same
key and value sizes keeps its entries. The self-contained WebAssembly form refuses maps (`aggregate_slot`); the imported-memory form
runs them with the JavaScript twin of the store (`tests/backend_conf/run_wasm.cjs`), the same result, trap and units.

### 18.5 Words as keys `map[string]V` (2026-12, plan_MAP_STRING_KEYS.md)

- **Type.** The key type `string` makes a map whose keys are texts (`u8[]`). The place is **48 bytes**, three pairs: the entries `k`,
  the values `v` and the letters `b`. `Core = struct { k: map$key[]; v: V[]; b: u8[] }` with the compiler's `map$key = { a: u32; e: u32; h: u64 }`
  (start and end of the letters in `b`, and the 64-bit hash). **The map owns its letters**, in blocks of the module's store that count
  against the 16 MiB (256 MiB for `ember run`); it never holds a string handle. A key is raw bytes of at most **255**: a longer literal is a
  compile error, `m[k] = v` with a longer key traps, `has`, `get` and `remove` find nothing. Case counts; `""` and a byte 0 are keys.
- **Hash.** `h = n; for each 8 bytes w (little end first, the last zero-filled): h = mix(h ^ w)`; `n = 0` gives `mix(h)`; `mix` is the
  splitmix64 finalizer of §18.1. No seed. The index stores `h`, so a rebuild never reads letters.
- **Natives.** `__ember_map_find_text`, `_at_text`, `_put_text`, `_remove_text` `(u8[] place, u8[] key) -> i64`, `__ember_map_found(u8[] place)`
  (the entry the last find or put found), `__ember_text_eq(u8[], u8[]) -> bool`. `m[k]` is `C.v[at_text(R, k)]`; `m[k] = v` is `put_text`
  then the store into `C.v`; `has` is `find_text >= 0`; `get` is `find_text >= 0 ? C.v[found(R)] : d`. A number native on a text map (and the
  other way round) is refused. Two `u8[]` compare by their letters through `__ember_text_eq` and, for an order, `__ember_text_cmp` (section 7).
- **Price.** A lookup is charged `(4 * slots probed + bytes hashed + bytes compared) / 16` units; the letters are compared only when
  hash and length are equal, so many keys with one hash cost what they cost to walk, and the lookup stops at the budget. Storing `n`
  letters costs `n / 16`; a move of the letters costs `live / 16 + entries / 2`. All of it is charged before anything changes.
- **Letters.** `remove` leaves the letters and counts them dead; `clear` resets the block. A full block compacts into a second block when the
  live letters fit in half of it, else a block of twice the size is made and the old ones are kept until the store goes (a key view from
  `for (k in m)` is `C.b[C.k[i].a .. C.k[i].e]` and stays valid memory). The length published for `b` is the used length, dead letters included.
- **The walk.** `k` is a view of the map's letters: it may go down into calls and locals, but not into a return, a global or a field, and
  writing through it is refused (`a key or a text of a map`). Order as §18.2.
- **Hosts.** As §18.4; the JavaScript twin has the third pair, the hash, the letters and the same charges, and the globals hash covers
  the letters. Not built: a `string` handle as a key.

### 18.6 Texts as values `map[K]string` (2026-12, plan_MAP_STRING_KEYS.md 2.5)

- **Type.** The value type `string` (any key type, `map[string]string` too) makes a map whose values are texts. The place is 48 bytes as in
  §18.5 (place bit 2 for the values, bit 1 for the keys; both may be set). `Core = struct { k: K[]; v: map$text[]; b: u8[] }` with the
  compiler's `map$text = { a: u32; e: u32 }` (start and end in `b`; `{0, 0}` is the empty text, the value of a new entry). The letters of the
  keys and of the values share `b`. **The map owns them**; it never holds a string handle. No length limit but the memory (2^31 - 1).
- **Natives.** `__ember_map_set_text(u8[] place, u8[] text) -> i64`: the entry the last find, at or put of the place named (`__ember_map_found`,
  now valid on every map; number-key natives set it as well) takes a copy of the text. A new text is always written at the end of `b`;
  the old letters count dead (`blive`) and stay where they lie, so a text read before keeps its letters until the block is compacted twice. A
  full block compacts into the second block when the live letters (keys and values, in entry order) fit in half of it, else a block of twice
  the size is made and the old ones are kept (§18.5). `clear` keeps `b` as it is (a copy of a map into itself reads the letters it clears) and
  counts them all dead. Replacing, removing and clearing give the letters back for reuse; a refusal (memory, budget) puts the old value back for
  an existing key, while a new key whose text is refused remains in the map with the empty text `{0, 0}` (`console_headless_test`).
- **Spelling.** `m[k]` is `C.b[C.v[at(R, k)].a .. C.v[found(R)].e]` (a view of the map's letters, evaluated base, lo, hi); `get(m, k, d)` is
  `find(R, k) >= 0 ? C.b[C.v[found(R)].a .. C.v[found(R)].e] : d`; `m[k] = t;` is `let v: u8[] = t; let n = put(R, k); set_text(R, v)`;
  a copy `ys = xs` / `let c: map[K]string = xs` writes each entry as the text it names in the source's letters (read through views taken before the clear),
  never the `{a, e}` of them. The text of the source may be the map's own (`m[a] = m[b]`): the copy is made after the room is, from the old
  block, which stays intact. `has`, `remove`, `len`, `clear`, `reserve` and the walk are as for any map.
- **Rules of the view.** `m[k]` and `get` of a text map are `u8[]` views with the rules of the key of a walk (§18.5): they may go into locals and
  calls, not into a return, a global, a field of a global, or a function that retains its parameter; writing through them is refused
  (`a key or a text of a map`, also for natives with `slice_written`). `m[k] op= x` and `m[k][i] = c` are errors. A string handle is not a text
  of a map (`u8[] = string`).
- **Price.** The copy of `n` letters costs `n / 16` units before anything changes; a move of the letters costs `live / 16 + entries / 2`.
- **Hosts.** As §18.4. The ThinIR interpreter and the JIT take the natives as they are (four words, an integer back); the console's
  signature check is the one of the text natives of §18.5. The tree-walker needs nothing of its own: sema swaps the view in before lowering.

### 13.6 f-string format specs (GA-LANG-16)

`f"{expr:spec}"`: the parser splits the spec off at the first top-level `:` (not `::`, not claimed by a `?`
of a ternary) and passes it as a second string-literal argument of `__fstring_to_string`. Only that
two-argument form is touched by `Checker::check_fstring_spec`, which rewrites the call into the existing
string natives (`string_format_i64`, `string_format_f64`, `string_pad_left/right`, `string_to_upper`) or
`string_from_enum` (variant-name table baked in as a string literal). One-argument f-strings take the
old path, so programs without a spec compile to the same code. An alignment (`<` or `>`) with no width (`{n:>}`) is an error: the width is what the alignment is for.
