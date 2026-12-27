# Arrays

The `array_` functions manage a host-owned, dynamically-sized array. This is a separate facility from the language-level array types described in [10-language/10-types.md](../10-language/10-types.md): it is not a fixed array `T[N]` and not a slice `T[]`. There is no syntax sugar for it in the language at all. You allocate it, index it, resize it, and free it (implicitly, on GC/host cleanup) purely through the functions on this page.

> **NOTE:** If you just need a compile-time-sized block of scalars local to a function, use a fixed array `T[N]` instead, see [10-language/10-types.md](../10-language/10-types.md). Reach for `array_` only when the element count is not known until runtime, or needs to grow after creation.

## Bounded Lists `T[..N]` (language-level, no handle)

For pools whose maximum size is known (particles, bullets, enemies), the language has a built-in list type
`T[..N]`. It needs no `array_new`, no allocation and no host, and it lives in a global, a local or a struct
field. The builtins work as functions or methods (`push(c, v)` or `c.push(v)`); they apply only to a
bounded list, so your own `fn push` still works for other types.

| Builtin | Effect | Traps (bounds check) |
|---|---|---|
| `push(c, v)` | append (statement) | list full |
| `pop(c)` | remove and return the last element | list empty |
| `insert(c, i, v)` | insert at `i` (statement) | full, or `i > len` |
| `remove(c, i)` | delete at `i`, keeps order (statement) | `i >= len` |
| `remove_swap(c, i)` | delete at `i`, moves the last element into the hole (statement) | `i >= len` |
| `clear(c)` | set the length to 0 (statement) | never |
| `resize(c, n)` | set the length to `n`; new places are zero (statement) | `n < 0` or `n > cap(c)` |
| `c.len`, `len(c)`, `c.len()` | current length | never |
| `cap(c)` | capacity `N` (compile-time constant) | never |

A particle pool:

```ember
struct Part { x: f32; y: f32; vy: f32; life: i32; }
global parts: Part[..256];

fn emit(x: f32, y: f32) {
    if (parts.len < cap(parts)) { parts.push(Part { x: x, y: y, vy: -1.0, life: 40 }); }
}

@on_tick
fn tick() {
    let mut i: i64 = 0;
    while (i < parts.len) {
        parts[i].y += parts[i].vy;
        parts[i].life -= 1;
        if (parts[i].life <= 0) { parts.remove_swap(i); } else { i += 1; }
    }
}
```

`pop` and the other builtins need a variable path as the list (`parts`, `world.pools[k].list`), not a call
result. Pass a list to a function as a view: `f(c[..])`. Each element access costs two compare-and-branch
checks (`len <= N`, then `i < len`); a fixed array costs one. See
[Types](../10-language/10-types.md#bounded-lists-tn) for the type itself.


## Growable Lists `T[..]` (language-level, no handle)

`global xs: T[..];` is the list without a fixed capacity. It has the bounded-list builtins (`push pop insert
remove remove_swap clear len`, `xs[i]`, `xs[..]`, `for (x in xs)`, `for (i, x in xs)`), `reserve(xs, n)`, which makes room for
`n` elements at once (no `cap`), and `resize(xs, n)`, which sets the length (new places are zero). `ys = keys(m);` and `ys = values(m);` copy the keys or values of a map into a list. A function that takes `l: T[..]` works on the caller's list. `ys = xs;`
copies. Memory is shared by all lists of the program (16 MiB console, 256 MiB elsewhere) and every refusal
(full, empty, out of range) stops the program with a message naming the list. See
[Types](../10-language/10-types.md#growable-lists-t).

## Maps `map[K]V` (language-level, no handle)

`global m: map[u32]Loot;` finds values by an integer, `bool` or enum key. `m[k] = v;` adds or changes, `m[k]` reads (the key must
be there), `has(m, k)`, `get(m, k, d)`, `remove(m, k)`, `len(m)`, `clear(m)`, `reserve(m, n)`, `for (k in m)` and `for (k, v in m)` (keys in the order they were
first added). The memory is shared with the growable lists of the program. This is separate from the `map_*` extension natives below
the handle section, which stay as they are. See [Types](../10-language/10-types.md#maps-mapkv).

## Why a Separate Handle Type

A fixed array `T[N]` is a value type: its size is baked in at compile time, and it lives inline wherever it is declared (a local, a struct field). A slice `T[]` is a two-word view (pointer plus length) over some existing memory, it cannot grow, and it cannot exist without something backing it.

Neither of those can express "an array whose length is decided at runtime and may change later." The `array_` handle fills that gap. Like `string`, `vec2`, and the other handle types, an array handle is an opaque `i64` naming a host-owned buffer. The script never sees or manipulates its bytes directly, only through the accessor functions below.

## Handle Lifetime

`array_new` returns an `i64` handle. Treat it exactly like any other handle type (`string`, `vec3`, and so on): store it in a `let` or `auto` binding, pass it around by value, and let the host manage the backing memory. There is no explicit free function; the host reclaims the buffer when the handle is no longer reachable.

## Function Reference

| Function | Signature | Description |
|---|---|---|
| `array_new` | `(elem_size: i64, count: i64) -> i64` | Allocates a new array handle with `count` elements of `elem_size` bytes each. |
| `array_length` | `(h: i64) -> i64` | Returns the current element count of the array. |
| `array_resize` | `(h: i64, new_count: i64) -> void` | Resizes the array to `new_count` elements. Newly added elements are zero-filled. |
| `array_set_u8` | `(h: i64, i: i64, v: i64) -> void` | Writes a `u8` element at index `i`. |
| `array_get_u8` | `(h: i64, i: i64) -> i64` | Reads a `u8` element at index `i`. |
| `array_set_f32` | `(h: i64, i: i64, v: f32) -> void` | Writes an `f32` element at index `i`. |
| `array_get_f32` | `(h: i64, i: i64) -> f32` | Reads an `f32` element at index `i`. |
| `array_set_i64` | `(h: i64, i: i64, v: i64) -> void` | Writes an `i64` element at index `i`. |
| `array_get_i64` | `(h: i64, i: i64) -> i64` | Reads an `i64` element at index `i`. |
| `array_push_u8` | `(h: i64, v: i64) -> void` | Appends a `u8` element, growing the array by one. |
| `array_push_f32` | `(h: i64, v: f32) -> void` | Appends an `f32` element, growing the array by one. |
| `array_push_i64` | `(h: i64, v: i64) -> void` | Appends an `i64` element, growing the array by one. |
| `array_pop_u8` | `(h: i64) -> i64` | Removes and returns the last `u8` element. |
| `array_pop_f32` | `(h: i64) -> f32` | Removes and returns the last `f32` element. |
| `array_pop_i64` | `(h: i64) -> i64` | Removes and returns the last `i64` element. |
| `array_clear` | `(h: i64) -> void` | Removes all elements (length → 0). |
| `array_remove` | `(h: i64, i: i64) -> void` | Removes the element at index `i`, shifting later elements down. |

## Choosing `elem_size`

`array_new` takes `elem_size` in bytes, and it is up to you to pass a value consistent with the accessor family you intend to use afterward: `1` for `array_set_u8`/`array_get_u8`, `4` for `array_set_f32`/`array_get_f32` or `array_set_i64`/`array_get_i64` truncated forms, `8` for full-width `array_set_i64`/`array_get_i64`. Mixing accessor families on the same handle (say, writing with `array_set_i64` into an array created with `elem_size = 1`) is not checked by the language and will corrupt or misread adjacent elements. Pick one element type per handle and stay with its matching accessor pair.

## Indexing

The index parameter `i` on every `array_` accessor is a plain `i64`. Slice and fixed-array indexing (`arr[i]`) accepts any integer type for `i`, signed or unsigned, since sema only requires *some* integer type there too. Out-of-range indices on the `array_` handle are a host-side concern (the extension's own bounds handling); `arr[i]` on a slice or fixed array **is bounds-checked at runtime** (a `TrapReason::BoundsCheck` trap, not UB — see `docs/spec/CODEGEN_SPEC.md` §9). Keep `i` within `[0, array_length(h))` (or the array/slice's own length) yourself for the `array_` handle accessors.

## Basic Usage

Allocate an array of four `i64` elements, fill it, and read it back:

```ember
fn sum_array(h: i64) -> i64 {
    let count: i64 = array_length(h);
    let mut total: i64 = 0;
    for (let mut i: i64 = 0; i < count; i += 1) {
        total += array_get_i64(h, i);
    }
    return total;
}

fn build_and_sum() -> i64 {
    let h: i64 = array_new(8, 4);
    array_set_i64(h, 0, 10);
    array_set_i64(h, 1, 20);
    array_set_i64(h, 2, 30);
    array_set_i64(h, 3, 40);
    return sum_array(h);
}
```

`build_and_sum` returns `100`.

## Growing an Array

`array_resize` changes the element count in place; existing elements below the new count are preserved, and any newly added slots are zero-filled. `array_push_u8` is a convenience for the common case of appending single bytes one at a time without computing the new length yourself:

```ember
fn build_byte_buffer() -> i64 {
    let h: i64 = array_new(1, 0);
    array_push_u8(h, 1);
    array_push_u8(h, 2);
    array_push_u8(h, 3);
    return array_length(h);
}
```

`build_byte_buffer` returns `3`.

## Relationship to Fixed Arrays and Slices

| Aspect | `T[N]` fixed array | `T[]` slice | `array_` handle |
|---|---|---|---|
| Kind | value type | view (pointer + length) | opaque `i64` handle |
| Size known at | compile time | runtime, but never grows | runtime, resizable |
| Indexing | `arr[i]`, any integer index | `slice[i]`, any integer index | `array_get_*(h, i)`, `i64` index |
| Backing storage | inline (stack/struct) | somewhere else, borrowed | host-owned, managed for you |

See [10-language/10-types.md](../10-language/10-types.md) for the full treatment of fixed arrays, slices, and the `arr[..]` conversion between them. The `array_` handle family does not participate in that conversion, it is a wholly separate mechanism for cases where compile-time sizing is not an option.
