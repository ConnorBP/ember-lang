# Types

Ember is statically typed. Every value has exactly one type, decided at compile time, and there is no implicit
conversion between unrelated types. This page covers every type category in the language: primitives, structs,
fixed arrays, slices, string literals and the string handle, and the opaque handle types.

For how these types are used in declarations (`fn`, `struct`, `let`, `const`, `global`), see
[Declarations](20-declarations.md). For the actual functions and operators available on the handle types
(`vec2`, `vec3`, `vec4`, `quat`, `mat4`), see [Math and Vectors](../20-api/40-math-vectors.md).

## Primitive Types

Ember has a fixed set of primitive scalar types: one boolean type, eight sized integer types, two floating-point
types, and `void` as a return-type-only marker.

| Type | Size | Signed | Range / Notes |
|---|---|---|---|
| `bool` | 1 byte | n/a | canonical values `0` or `1` |
| `i8` | 1 byte | yes | -128 to 127 |
| `i16` | 2 bytes | yes | -32768 to 32767 |
| `i32` | 4 bytes | yes | -2147483648 to 2147483647 |
| `i64` | 8 bytes | yes | -9223372036854775808 to 9223372036854775807 |
| `u8` | 1 byte | no | 0 to 255 |
| `u16` | 2 bytes | no | 0 to 65535 |
| `u32` | 4 bytes | no | 0 to 4294967295 |
| `u64` | 8 bytes | no | 0 to 18446744073709551615 |
| `f32` | 4 bytes | n/a | IEEE 754 single precision |
| `f64` | 8 bytes | n/a | IEEE 754 double precision |
| `void` | n/a | n/a | valid only as a function return type |

There is no `char` or `wchar` type. Text is represented as `u8` slices, or as the opaque `string` handle type
described below. There is also no `usize` or other pointer-sized integer type, and no raw pointer type at all.
Slices are the only form of indirection in the language.

```ember
let flag: bool = true;
let small: i8 = -12;
let big: u64 = 18446744073709551615;
let ratio: f64 = 3.14159;
```

**Constants take the type they are used with.** An integer expression made only of literals, with unary `-` and `~`
and the operators `+ - * / % & | ^ << >>`, is folded first and then checked against the type it is used with: `let c: i32 =
-1`, `f(-1)` for an `i32` parameter, `a > -1`, `let n: i32 = 6 * 7`, `const K: i32 = -7`, `global g: i8[3] = [-1, 2, -3]`
and `-2147483648` as an `i32` all compile. A value that does not fit is an error that names it, the range and what to write (`300 does not fit u8 (u8 holds 0 to 255);
use a value from 0 to 255, or write (300) as u8 to wrap it on purpose`). It is the same in a comparison (`u8var == 300` can
never be true), and `~0` into a `u8` explains that `~` flips all 64 bits (write `255` or `(~0) as u8`). `let d: i8 = 6 / 2`
folds to 3; a division by zero in such a constant is an error, and a constant shift count of 64 or more is not folded (it is reported as a shift error).
In a ternary the wanted type reaches both arms. A float literal expression takes `f32` where `f32` is wanted
(`let f: f32 = -0.25`). An integer literal still does not become a float, and a named `const K: i64` does not become an `i32`.

A float literal that would become infinity in an `f32` (`let f: f32 = 1e39`) is an error.

A decimal literal above 9223372036854775807 is an error (`9999999999999999999 does not fit i64`) unless it becomes a `u64`
(`let u: u64 = 18446744073709551615;`). Hex patterns such as `0xFFFFFFFFFFFFFFFD` stay legal in any 64-bit integer.

**Number and character literals.** An integer can be written in decimal (`255`), hex (`0xFF`) or binary (`0b1010`). In
any of them a single `_` may sit between two digits to make a long number readable: `1_000_000`, `0xFF_FF`,
`0b1111_0000`, `3.141_592`. A misplaced separator (`1_`, `1__0`, `_1` is a name) is a lex error that says so. A character
literal is one ASCII character in single quotes, `'A'`, and is the number 65 as a `u8`: `let c = 'A';` gives a `u8`,
`if (b == 'A')` compares with a `u8`, and where another integer type is wanted it takes that type (`let n: i64 =
'A';`). The escapes are `'\n'`, `'\t'`, `'\r'`, `'\\'`, `'\''`, `'\"'`, `'\0'` and `'\x41'` (a byte as two hex digits). A
literal that holds no character (`''`), more than one (`'ab'`) or a non-ASCII character is an error; use a string for
text. A plain string takes `\xNN` too: `"A\x42\xff"`. A float literal can be as small as `1.0e-310` (a subnormal).

### Widening and Narrowing

Safe widening conversions happen implicitly: `i8` to `i16` to `i32` to `i64`, `u8` to `u16` to `u32` to `u64`, and
`f32` to `f64`. Signed and unsigned families do not implicitly widen into each other. A mismatch message names both
types and what to write (`let type mismatch (u8 = i64); write `x as u8` to convert`).

```ember
let a: i16 = 10;
let b: i64 = a;   // implicit widen, no cast needed
```

A whole number becomes a typed enum with `n as E`. A constant that is no value of `E` is a compile error; any other number is checked
when the cast runs, and a number that is no variant traps (`enum cast: the number is not a value of enum 'E' (its values are 0, 1, 2)`).
`sizeof(E)` is the size of the number behind `E`, and `E::A as i64` and `n as E` with a constant `n` work in `static_assert`. A `const`
or a global that starts as `K as E` is judged when compiling, too. An enum whose values have more than 64 gaps cannot be cast to: pick
the variant with a `match` instead. An untyped
enum has no such cast: declare it as `enum E : i32 { ... }` (inside a `namespace M` write the bare `E`).

```ember
enum Dir : i32 { N = 0, E = 1, S = 2 }
fn dir_of(n: i64) -> Dir { return n as Dir; }   // traps when n is not 0, 1 or 2
```

Narrowing, signed-unsigned conversion, and int-float conversion all require an explicit `as` cast. See
[Expressions and Operators](40-expressions-operators.md) for the full cast rules.

```ember
let x: i64 = 300;
let y: i32 = x as i32;   // explicit narrowing cast required
```

## Structs

A struct is a script-declared aggregate of named fields, laid out using
**Ember's tight-packed layout** — fields are placed in declaration order at
consecutive offsets with **no alignment padding and no trailing padding**
(the offset of each field is the sum of the previous fields' Ember sizes;
`build_struct_layouts` in `src/sema.cpp`). This is **not** MSVC/C layout; a
host that needs a C-layout struct uses an explicit host-mapped struct
(`BINDING_API.md`). Fields are separated by semicolons, not commas.

```ember
struct Vec2i {
    x: i32;
    y: i32;
}
```

Struct rules:

- No self-referential cycles. A struct cannot contain itself, directly or through a chain of other struct fields;
  this is a compile error.
- Empty structs are allowed and have size 0, alignment 1.
- Structs cannot declare methods directly. Any methods you see called with `obj.method(args)` syntax on a struct
  come from host-registered operator overloads, not script-side struct declarations.
- **Structs CAN be passed by value across a function call boundary** (shipped
  2026-07-10). A struct ≤8 bytes is passed in one register; a struct >8 bytes
  uses the Win64 hidden-pointer by-value path (caller allocates, passes a
  pointer in the first arg slot, callee fills it). A native by-value arg is
  rejected only if its registered struct size exceeds **128 bytes**. A fn can
  also `return V3 { ... };` directly (a struct-literal return) and pass a
  struct literal / struct-returning call as a by-value arg. The earlier
  "structs cannot be passed by value in v1" claim in this guide is **false** —
  see `docs/spec/TYPE_SYSTEM.md` §12 + `docs/spec/CODEGEN_SPEC.md` §16.

```ember
struct Rect {
    width: f32;
    height: f32;
}

// Structs pass by value (<=8B in a register, >8B via hidden pointer):
fn area(r: Rect) -> f32 {
    return r.width * r.height;
}
```

Struct values are read and written field by field with `.` access:

```ember
let mut r: Rect = Rect { width: 4.0, height: 2.0 };
let a: f32 = area(r);
```

See [Declarations](20-declarations.md) for full `struct` declaration syntax and field initialization.

## Fixed Arrays

A fixed array type is written `T[N]`, where `N` is a compile-time constant greater than 0: an integer literal or the name of an integer `const` declared earlier (`T[CAP]`). Fixed
arrays are value types.

```ember
let mut scores: i32[4] = [10, 20, 30, 40];
let first: i32 = scores[0];
```

An array index can be any integer type, signed or unsigned (`i8`...`i64`, `u8`...`u64`); sema only requires the
index expression to be *some* integer type. Indexing **is bounds-checked at
runtime**: an out-of-range index (including a negative signed index, which
appears as a huge unsigned value under the single unsigned `cmp`/`jae`) traps
via `TrapReason::BoundsCheck` — a recoverable non-local unwind to the host,
not undefined behavior. A compile-time-constant literal index into a fixed array of known size is
checked at **compile time** instead (a named `const` index is checked at
runtime). Keeping indices in range is still good practice (the trap aborts the
call), but the language no longer silently reads/writes past the end.

```ember
let mut buf: u8[16];
let i: u32 = 3 as u32;
buf[i] = 0xFF as u8;
```

### Repeat literals

`[v; N]` builds a fixed array of `N` copies of `v` (`N` is a positive literal):

```ember
let mut grid: i32[16] = [-1; 16];
global lives: u8[8] = [3; 8];
```

### Iterating

`for (x in arr)` walks a fixed array directly. `x` is a copy of each element. `for (i, x in arr)` gives the index too.

## Bounded Lists `T[..N]`

A bounded list is a list with a variable length and a fixed capacity `N`. It lives inline (a local, a
global, a struct field) with no allocation, and it never grows past `N`: pushing onto a full list traps
with a bounds check. It is `{ len: i64; items: T[N] }`, so `sizeof` is `8 + N * sizeof(T)`.

```ember
struct Part { x: i32; y: i32; life: i32; }
global parts: Part[..64];                 // starts empty

fn spawn(x: i32, y: i32) {
    if (parts.len < cap(parts)) { parts.push(Part { x: x, y: y, life: 30 }); }
}
```

Elements are plain data (numbers, `bool`, enums, structs, fixed arrays, other lists); GC pointers (`*T`), slices, handles and callables are rejected.
`len`, `len(c)`, `c.len()` give the length, `cap(c)` the capacity (a compile-time constant), `c[i]` reads
and writes an element (checked against `len`), `c[..]` and `c[a..b]` give a `T[]` slice view, and
`for (p in parts)` iterates the live elements, and `for (i, p in parts)` gives the index of each as well. `resize(parts, n)` sets the length: the places it adds are zero, and a negative `n` or one above `cap(parts)` stops the program with a bounds check. See [Arrays](../20-api/50-arrays.md) for the full
builtin list. `T[..]` (growable, next section) is the list that has no fixed capacity; `map[K]V` (a map, after that) is the same idea for lookups by key.

An index may call a function that changes the list: in `parts[spawn()]` the length is read after `spawn()` has run, so a part
it pushed can be read at once. Two kinds of list are the exception, and there the length is still read first: a list inside a `*T` box,
and a list inside an element of a growable list or a value of a map (the call could make that grow, and the element would move).

An index inside such an element, `rooms[0].items[pick()]`, may call a function as well, as long as nothing that runs in it can make
`rooms` itself longer, or take a key out of it if it is a map. Pushing to another list is fine. Otherwise the compiler refuses the
line, because the write would go to the place where the element had been; compute the index first: `let i = pick(); rooms[0].items[i] = 5;`.

Keep pools in globals: bounded locals count against the 32 KiB frame budget. Declare a list you change
with `let mut`; a `const` list cannot be pushed to.
The frame bytes a `push`, a `for` walk or a map `put` needs are given back when that statement ends, so a function may hold hundreds of them.

## Growable Lists `T[..]`

A bounded list needs a size you pick up front. When you do not know it (a trail that gets longer the longer
you play, a level that loads any number of walls), write `T[..]` with nothing between the dots. It starts
empty and grows when you `push`, as far as the memory allowance of the program allows. Growth is cheap: it
doubles, and once the list has grown to the size it needs it never asks for memory again, so a game that
fills and empties a list every frame allocates nothing after the first few frames.

```ember
struct Vec2 { x: f32; y: f32; }
global trail: Vec2[..];                       // starts empty, no `= [...]` needed

@on_tick
fn tick() {
    push(trail, Vec2 { x: 3.0, y: 4.0 });     // grows when it must
    if (len(trail) > 100) { remove(trail, 0); }
    for (p in trail) { /* draw p */ }
}
```

The same builtins as for a bounded list work on it (`len`, `push`, `pop`, `insert`, `remove`, `remove_swap`,
`clear`, `l[i]`, `l[..]`, `for (x in l)`), plus `reserve(l, n)` to make room for `n` elements at once and `resize(l, n)` to set the length: a longer list gets
zero elements at the end (also where an element used to be), a shorter one loses its last elements, and a negative `n` stops the
program like a bad index. The memory comes from the same allowance as `push`.
There is no `cap`: a growable list has no fixed capacity to ask for.

`for (i, x in l)` gives the index and a copy of the element: `for (i, p in trail) { /* draw p at step i */ }`.

A map's keys or values can be copied into a list, in the order of the map, with `keys(m)` and `values(m)`. They are
written as the right side of a `=` or a `let` whose list has the type of the keys (or values), and nowhere else:

```ember
let ks: Kind[..] = keys(loot);     // the keys, in the order they were first added
let vs: i64[..] = values(loot);    // the values, in the same order
ks = keys(loot);                   // replaces the elements of ks
```

The list is a copy: later changes to the map do not show in it. Texts are not elements of a list yet, so `keys` of a
`map[string]V` and `values` of a `map[K]string` are refused with a message that points to `for (k, v in m)`.

A few things work differently from a bounded list, and each has a message that tells you what to write instead:

- **Where it lives.** A growable list is declared as a global, as a field of a global struct, or as a local
  of a function. It cannot be returned from a function, and a list cannot hold another list. Its elements are
  plain data (numbers, `bool`, enums, structs, fixed arrays, bounded lists; not strings).
- **A function takes the list itself.** `fn add(l: Vec2[..], x: f32)` receives *your* list, not a copy:
  `add(trail, 1.0)` pushes onto `trail`. A function cannot keep the list it was given, return it, or pass
  it through a function handle. A struct that holds a list cannot be passed by value either; pass the list.
- **`=` copies.** `ys = xs;` makes `ys` the same length and contents as `xs`, and later changes to one do not
  show in the other. `xs = [a, b];` replaces the contents.
- **A view of it** (`l[..]`) shows the list as it is right now. After a `push` that makes the list grow, the
  view you took earlier still shows the old elements (it is safe to read, and it does not follow the list).
  A view lives for the call or block it was taken in: you cannot return it or store it in a global.
- **A local list** is emptied every time its `let` runs. A function that can run again before it ends
  (it calls itself, directly or through a function handle) or that yields cannot declare one: declare the
  list in the caller and pass it in.
- **No runaway memory.** All lists of a program share one allowance: 16 MiB on the console, 256 MiB with
  `ember run` (change it with `--mem-limit`). A `push` that would go over it stops the program with a
  message that names the list. A `pop` of an empty list, or an `insert` or `remove` at a place that is not
  there, stops it the same way, with the list's name and the numbers. `l[i]` with `i` outside `0..len`
  stops it at that line with `index 10 is outside the list 'nums' (7 elements)` (so `l[len(l)] = v` does not add: use `push`).
- **Not everywhere.** A growable list needs a host that provides the list memory: the console (on a device
  and in the browser) and `ember run` do; a `.em` file, `bundle` and `link` do not, and refuse with a message.

## Maps `map[K]V`

A map finds a value by a key: loot by item kind, a sparse level by its cell number, scores by player. Write
`map[K]V`, with an integer, `bool`, enum or `string` type as the key (words as keys: see below) and plain data as the value
(numbers, `bool`, enums, structs, arrays, bounded lists, or a text, `string`: see "Texts as values" below; not lists or maps). It
starts empty and grows when you add keys.

```ember
enum Kind : u8 { Coin, Gem, Key }
global loot: map[Kind]i64;

@on_tick
fn tick() {
    loot[Kind::Coin] = 3;                          // adds the key, or changes its value
    loot[Kind::Coin] += 2;                         // the key must be there
    if (has(loot, Kind::Gem)) { /* ... */ }
    let gems = get(loot, Kind::Gem, 0);            // the value, or 0 when there is no such key
    remove(loot, Kind::Key);                       // no error when the key is not there
    for (k in loot) { /* k is a Kind, in the order you first added them */ }
}
```

`m[k]` reads a value and traps when the key is missing, with a message that names the map and the key
(`the map 'loot' has no key 17: test with has(loot, k) or read with get(loot, k, d)`). `m[k] = v;` adds the key when it
is new, and is written as a statement on its own line. `len(m)`, `clear(m)` and `reserve(m, n)` work as for lists.

A map is a place of the program, like a growable list: declare it as a global, a field of a global struct, or a local;
a parameter `m: map[u32]i64` is *your* map, not a copy; `ys = xs;` copies the entries; a function cannot return a
map; a local map is emptied every time its `let` runs and is refused in a function that can run again before it ends.
The memory is shared with the lists of the program (16 MiB on the console) and a map that grows past it stops the
program with a message that names it.

`for (k in m)` visits the keys in the order they were **first added**: changing the value of a key keeps its place,
`remove` keeps the order of the others, and a key that is removed and added again goes to the end. The order is the
same on every device and on the web. A map has no view (`m[..]` is an error): walk the keys, or read with `m[k]`.

Compared with a list: a map costs a few more budget units per access (about 17 for `m[k]`, 27 for `m[k] = v`) because it
looks the key up; a list index is a plain array access. Use a list when the key is just a counter.
`remove(m, k)` moves the entries behind `k` up and costs more the larger the map is (about a third of a unit per
entry): to empty a map use `clear(m)`, not a loop of removes.

`for (k, v in m)` gives the key and a copy of its value in one line, in the same order and with the same rules for changes inside the loop
(`v` is a copy: writing to it does not change the map; write `m[k] = ...` for that). For texts, `k` and `v` are views that
stay valid for the round. `keys(m)` and `values(m)` copy the keys or the values into a list (see "Growable Lists"). `map[u32]i64[3]` is a map of
arrays; for several maps, put the map in a struct and make an array of that struct.

### Words as keys: `map[string]V`

Write `string` as the key type to find values by name: prices by item name, scores by player. A key is a text,
`u8[]` (a literal such as `"ROPE"`, a view `buf[..]` of a text you built, or the `k` of a walk), and the map **keeps its own
copy of the letters**, so the text you passed can change or go away at once. A key has at most 255 bytes, case counts, and
`""` is a key.

```ember
global price: map[string]i64;
global owned: map[string]i64;

fn setup() {
    price["LANTERN"] = 12;
    price["ROPE"] = 5;
    for (k in price) { owned[k] = 0; }          // a name taken from one map is a key of the other
}
fn buy(name: u8[]) -> bool {
    if (!has(price, name) || owned[name] > 9) { return false; }
    owned[name] += 1;
    return true;
}
```

`console/examples/inventory.ember` is this shop as a cart (a list you pick from with UP and DOWN, A buys, B sells back).
`m[k]`, `m[k] = v`, `has`, `get`, `remove`, `len`, `clear` and the walk work as for number keys, in the same insertion order on
every device; a missing key stops with the key in the message (`the map 'price' has no key "ROPE2"`). In a walk, `k` is a
text that stays valid in its round (you may pass it down or copy it into your own buffer, not return it or keep it in a
global, and you cannot write through it). Two texts compare by their letters, with `==` and `!=` and, as in a dictionary, with `<`, `<=`, `>` and `>=`. A lookup costs about one budget unit
per 16 bytes of the key plus a few for the probing, however long or alike the keys are; the letters count against the 16 MiB of the lists
and maps. Not here: `.em` files and `emit-wasm` (as for every list and map), and a `string` handle as a key (put it into a `u8[..N]` first).

### Texts as values: `map[K]string`

Write `string` as the value type to keep a text for each key: what each person says, the name of each level, a line of a
story. The key may be a number (`map[u32]string`) or a word (`map[string]string`). The map **keeps its own copy of every text you
put in**, so the text you passed (a literal, a view `buf[..]` of a buffer you built, or the text of another map) can change or go
away at once, and a new text may be longer or shorter than the old one.

```ember
global says: map[string]string;
global lines: map[u32]string;

fn setup() {
    says["MIRA"] = "HELLO, TRAVELLER.";
    lines[0] = "THE BRIDGE IS OUT.";
}
fn tell(who: u8[]) {
    says[who] = lines[0];                     // a text of one map goes into the letters of the other
    if (len(says[who]) > 10) { text(says[who]); }
    text(get(says, "OSK", "..."));            // get gives the default (a text too) when the key is not there
}
```

`says[k]` and `get(says, k, d)` give a `u8[]` that looks into the map's letters, **with the rules of the key of a walk**: use it in its
round (measure it, compare it, draw it, hand it to a function that only reads it, copy it into a buffer of your own), but do not
return it, keep it in a global, a field, a struct or array literal, or write through it (`says[k][0] = 'x'` and `blob_load(says[k], ...)` are refused; so is `S{t: k}` and `let a = [k]`: copy the letters into a `u8[..N]` first). A text of a map is a `u8[]`, not a `string` handle: a variable or parameter that takes it is written `u8[]`. After
you put new texts into the same map, read the text again: a text you hold keeps its letters while other keys are added, and the letters are
reused only after the map has made room twice, or after `clear` and new texts; it never reads memory that is not the map's. There is no
`says[k] += "x"`: write the whole text again. `m[a] = m[b]` works in the same map, `ys = xs` and `let c: map[u32]string = xs` copy the texts, a helper
`fn say(who: u8[], what: u8[]) { says[who] = what; }` may be given any text (the map copies it), and a missing
key stops with its name (`the map 'lines' has no key 2`).

A text has no length limit but the memory: the letters count against the 16 MiB of the lists and maps (256 MiB for `ember run`), and
copying `n` bytes costs `n / 16` budget units. Writing the same entry again and again is fine: the letters of the replaced text are free,
and the map moves its live letters into a second block when the first is full, so 100,000 rewrites of one entry take the memory of one
text, not a hundred thousand. Letters of replaced and removed values are reclaimed on compaction, and total held bytes stay under
`16 * peak_live + 4 KiB` (verified by `list_store_test`). `console/examples/dialogue.ember` is a village that says what the story gives it.

**Saving one.** Nothing saves a map by itself, with number keys neither: pack it into bytes and hand them to `blob_save`
(each entry here is one length byte, the letters, and the value in 8 bytes).

```ember
global bag: map[string]i64;
global out: u8[..4096];
global raw: u8[4096];

fn save_bag() {
    clear(out);
    for (k in bag) {
        push(out, len(k) as u8);
        for (c in k) { push(out, c); }
        for (let mut i: i64 = 0; i < 8; i += 1) { push(out, ((bag[k] >> (i * 8)) & 255) as u8); }
    }
    blob_save(out[..], 0 + 16 * len(out));
}
fn load_bag() -> bool {
    let n: i64 = blob_load(raw[..], 0);
    clear(bag);
    let mut p: i64 = 0;
    while (p < n) {
        let kl: i64 = raw[p] as i64;
        if (p + 1 + kl + 8 > n) { clear(bag); return false; }      // a damaged save: start empty
        let mut v: i64 = 0;
        for (let mut i: i64 = 0; i < 8; i += 1) { v = v | ((raw[p + 1 + kl + i] as i64) << (i * 8)); }
        bag[raw[p + 1 .. p + 1 + kl]] = v;                          // the map copies the letters out of `raw`
        p += 1 + kl + 8;
    }
    return true;
}
```

## Slices

A slice type is written `T[]`. A slice is a two-word value: a pointer and a length. There is no slice-of-slice
type, and no raw pointer type exists independently of slices; slices are the only indirection Ember has.

Slices are created from fixed arrays with the view conversion syntax `arr[..]`. A slice (or an array) can be
narrowed to a sub-range with `s[a..b]`, `s[a..]` and `s[..b]`; see Sub-Slices below.

```ember
let mut buf: u8[16];
let view: u8[] = buf[..];
```

The length of a slice is `s.len` (also written `len(s)` or `s.len()`). It is an `i64`, read-only, and works the
same on fixed arrays (a compile-time constant) and string literals. `s.len()` always means the length, also when your script
has its own `fn len`; only the plain call `len(s)` goes to your function.

Like fixed arrays, slice indexing accepts any integer index type and is
**bounds-checked at runtime** (a slice's length is a runtime field, so the
check is always a runtime `cmp idx, len; jae .trap`).

```ember
fn sum_all(values: u32[]) -> u64 {
    let mut total: u64 = 0;
    let mut i: i64 = 0;
    while (i < values.len) {
        total += values[i] as u64;
        i += 1;
    }
    return total;
}
```

### Sub-Slices

`s[a..b]` is the slice of elements `a` up to but not including `b`; `s[a..]` runs to the end and `s[..b]` starts at
the beginning. The result has exactly the type of the source (`u32[]` here) and borrows the same storage, so
writes through it are visible in the original and the stack-escape rules for slices apply to it unchanged. The
indices must satisfy `0 <= a <= b <= len`, otherwise the program traps with a bounds error; an empty range such as
`s[2..2]` is fine. Operands are evaluated in the order base, `a`, `b`.

```ember
fn main() -> i64 {
    let mut buf: u32[6];
    let mut k: i64 = 0;
    while (k < buf.len) { buf[k] = (k + 1) as u32; k += 1; }
    let all: u32[] = buf[..];
    let mid = all[1..4];      // 2, 3, 4
    let tail = all[2..];      // 3, 4, 5, 6
    let head = all[..2];      // 1, 2
    return len(mid) + tail.len + head.len();   // 3 + 4 + 2 = 9
}
```

A view cannot be taken of an array or list that lives inside a GC object (something made with `new`, reached
through a `*T`): `(*p)[..]` and `p.arr[..]` are compile errors, because the view would not keep the object alive.
Index it directly (`(*p)[i]`), or copy it into a local first and view the copy:

```ember
let a = *p;          // a local copy of the boxed array
total(a[..]);        // fine: a view of a frame-local array
```

A bounded view that is indexed at once (`p.a[..5][4]`) is allowed; the plain `p.a[..][i]` is not (write `p.a[i]`). `pop(list)[..]` on a list inside a GC object is rejected like any other view. Views of slices are never restricted.

A user function, native or callable variable named `len` takes over the name `len(...)` in its function; `.len`
on a struct that has a real `len` field means that field.

Slices of `u8` are also the type that plain string literals convert into when a `u8[]`-typed context expects one.
See below.

## String Literals and the String Handle

Ember has two distinct string-related types: a plain string literal that can act as a `u8` slice, and the opaque
`string` handle type backed by host-owned memory.

A string literal is written `"..."`, or with interpolation as an f-string: `f"...{expr}..."`. A bare string
literal implicitly converts to whichever type the surrounding context expects:

- to `u8[]` when a byte slice is expected
- to the `string` handle (an opaque `i64`) when the target is string-typed: a `let` with an explicit `string`
  type, a `string`-typed function parameter, or either side of a `+` expression against a `string`

There is no need to manually wrap a literal in a conversion call; the compiler resolves this at each use site
based on the expected type.

```ember
let mut name: string = "EMBER";        // literal converts to a string handle
let bytes: u8[] = "raw bytes";         // same literal syntax, converts to u8[] here instead

let greeting: string = "Hello, " + name;   // literal + string handle, uses the string + overload

let user_id: i32 = 42;
let report: string = f"user {user_id} ready";  // f-string desugars to a string handle
```

### Multi-Line Strings: Continuation vs. Raw Strings

A plain `"..."` (or f-string) literal is single-line by design: an un-escaped newline inside one is a compile
error, not something that silently spans the literal across lines. This is deliberate - it means a stray or
missing closing quote fails immediately, at the exact line the mistake is on, instead of the literal silently
swallowing every line after it (including the rest of the file) as "content" until it happens to find some
later `"` to close on.

If a plain string needs to continue onto the next source line, end that line with a backslash: this is shorthand
for an explicit `\n` - it inserts a real newline into the value, just spelled as a trailing backslash plus an
actual source line break instead of the two characters `\` `n`.

```ember
let s: string = "first line \
second line continues here";   // value: "first line \nsecond line continues here"
```

For multi-line text where writing a `\` at the end of every single line would be tedious - or for text that needs
literal backslashes without doubling them, like a Windows path - use a raw string instead: `r"""..."""`. Everything
between the triple quotes is taken completely literally, including newlines and backslashes; there is no escape
processing at all inside one (so `r"""C:\Users\name"""` needs no `\\` doubling), and it closes only at the next
literal `"""`.

```ember
let block: string = r"""Hello there
today is Tuesday.
New line.
""";
```

The `string` type itself is one of the opaque handle types; see the next section for what that means, and see
[Strings](../20-api/30-strings.md) for the full function and operator reference (`string_*` functions, `str_compare`,
`str_length`, and the `+` / `==` overloads).

## Opaque Handle Types

Ember has a family of handle types that are all, under the hood, an opaque `i64` referring to host-owned memory:
`vec2`, `vec3`, `vec4`, `quat`, `mat4`, `string`, and the generic array handle.

Key properties shared by every handle type:

- A handle is a plain `i64` value as far as the ABI is concerned, but the script cannot read or write its bytes
  directly. All access goes through registered accessor functions, methods, or operator overloads.
- The script never manages a handle's lifetime; the host owns the underlying memory.
- Operators on handle types (`+`, `-`, `==`, indexing, and so on) are resolved statically at compile time by sema
  based on the operand types. There is no runtime virtual dispatch. If no matching overload is registered for a
  given type pair, it is a compile error.
- Method-call syntax on a handle, `obj.method(args)`, desugars at sema time to `method(obj, args)`, with the
  receiver becoming the first argument.

```ember
let a: vec3 = vec3_new(1.0, 2.0, 3.0);
let b: vec3 = vec3_new(0.0, 1.0, 0.0);
let c: vec3 = a + b;              // operator overload resolved at compile time
let x: f32 = a.vec3_x();          // desugars to vec3_x(a)
```

> **NOTE:** This page only describes the handle types as *types*: what they are, how they behave under the type
> system, and how they relate to structs, primitives, and each other. The actual constructor, accessor, and
> operator functions for `vec2`, `vec3`, `vec4`, `quat`, and `mat4` are documented in
> [Math and Vectors](../20-api/40-math-vectors.md). The array handle functions live in
> [Arrays](../20-api/50-arrays.md), and the `string` handle functions live in [Strings](../20-api/30-strings.md).

### The array handle

The array handle is a generic opaque `i64` representing a host-owned, dynamically sized array. It is distinct
from the fixed array type `T[N]` and the slice type `T[]`: those are script-visible value types with direct
indexing, while the array handle is manipulated exclusively through host-registered `array_*` functions and
carries its element size (in bytes) rather than an element type known to the compiler. There is no `array<T>`
generic syntax in the language; the handle is just an `i64` like every other handle type.

```ember
let list: i64 = array_new(8, 1);        // elem_size=8 bytes (i64-sized elements), 1 initial element
array_set_i64(list, 0, 10);
let v: i64 = array_get_i64(list, 0);
```

Exact constructor and accessor names are listed in [Arrays](../20-api/50-arrays.md).

## Type Summary

| Category | Examples | Value or Handle | Indirection |
|---|---|---|---|
| Boolean | `bool` | value | none |
| Integer | `i8`...`i64`, `u8`...`u64` | value | none |
| Floating point | `f32`, `f64` | value | none |
| Struct | script-declared `struct Name { ... }` | value | none (tight-packed; passable by value — ≤8B in a register, >8B via hidden pointer) |
| Fixed array | `T[N]` | value | none (contiguous inline storage) |
| Bounded list | `T[..N]` | value (`len` + `N` inline slots) | none (inline, never grows past `N`) |
| Growable list | `T[..]` | a fixed place (`ptr` + `len`) in the globals block | module-owned, freed with the module, 16 MiB on the console |
| Map | `map[K]V` | a fixed place (keys and values, `ptr` + `len` each) in the globals block | module-owned like a growable list, insertion-ordered keys |
| Slice | `T[]` | value (pointer + length) | one level, the only indirection in Ember |
| String literal | `"..."`, `f"...{}..."` | converts to slice or handle by context | n/a |
| String handle | `string` | opaque handle | host-owned |
| Vector/matrix handles | `vec2`, `vec3`, `vec4`, `quat`, `mat4` | opaque handle | host-owned |
| Array handle | generic array handle | opaque handle | host-owned |

---

Continue to [Declarations](20-declarations.md) for how these types appear in `fn`, `struct`, `let`, `mut`, and
`const` declarations, or jump straight to [Math and Vectors](../20-api/40-math-vectors.md) for the vector and
matrix handle API.
