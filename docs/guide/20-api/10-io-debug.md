# I/O and Debug

> **NOTE:** `extensions/io/ext_io.cpp` ships console (`print`, `println`,
> `print_i64`, `print_f64`, `read_line`), file/path (`file_read_bytes`,
> `file_write_bytes`, `file_exists`, `path_exists`, `path_basename`,
> `path_dirname`), directory (`dir_open`, `dir_next`, `dir_close`, `dir_create`,
> `dir_exists`), and process (`exec`, `exec_read_bytes`, `spawn`,
> `spawn_detach`, `proc_status`, `proc_wait`) natives. In `ember_cli`, `io` is
> registered with `console_free=true`, so `print*` need no `--ffi`. Other
> calls require their capability bit (`PERM_CONSOLE`, `PERM_FS_READ`,
> `PERM_FS_WRITE`, `PERM_PROCESS`); `--ffi` grants the full `PERM_FFI` alias
> (and `--allow-io` is a deprecated alias that warns on `call_raw` /
> `make_executable`; pass `--allow-native-code` for `PERM_NATIVE_CODE` only).
> `print_f32` and `print_str`
> below are **host-specific** natives.

These are the native functions Ember scripts use to get information out to the host. Printing natives return `void`; `read_line`, file, directory, and process natives return values or handles.

A host may expose additional printing natives on top of these (for example a string-handle printer or a prefixed log helper); see your host's documentation for those.

## Overview

| Function | Signature | Purpose |
|---|---|---|
| `print` | `print(s: string) -> void` | Print a string handle (ungated when `console_free=true`) |
| `println` | `println(s: string) -> void` | Print a string handle + newline (ungated when `console_free=true`) |
| `print_i64` | `print_i64(v: i64) -> void` | Print a 64-bit integer (ungated when `console_free=true`) |
| `print_f64` | `print_f64(v: f64) -> void` | Print a 64-bit float (ungated when `console_free=true`) |
| `read_line` | `read_line() -> string` | Read a line from stdin (`PERM_CONSOLE`) |
| `file_read_bytes` | `file_read_bytes(path: string) -> i64` | Read a file into a byte array handle (`PERM_FS_READ`) |
| `file_write_bytes` | `file_write_bytes(path: string, buf: i64) -> i64` | Write a byte array handle to a file (`PERM_FS_WRITE`) |
| `file_exists` | `file_exists(path: string) -> i64` | 1 if file exists, 0 otherwise (`PERM_FS_READ`) |
| `path_exists` | `path_exists(p: string) -> i64` | 1 if path exists, 0 otherwise (`PERM_FS_READ`) |
| `path_basename` | `path_basename(p: string) -> string` | Basename of a path (`PERM_FS_READ`) |
| `path_dirname` | `path_dirname(p: string) -> string` | Dirname of a path (`PERM_FS_READ`) |
| `dir_*` | `dir_open`/`dir_next`/`dir_close`/`dir_create`/`dir_exists` | Directory iteration (`PERM_FS_READ`) & creation (`dir_create`: `PERM_FS_WRITE`) |
| `exec`/`spawn`/`proc_*` | `exec`, `exec_read_bytes`, `spawn`, `spawn_detach`, `proc_status`, `proc_wait` | Subprocess execution (`PERM_PROCESS`) |

> The `print_f32` and `print_str` entries in the original version of this page
> are **host-specific** natives, not the standard `io` extension — they are not
> registered by `ext_io::register_natives`.

## print_i64

```text
print_i64(v: i64) -> void
```

Prints a 64-bit signed integer to the host's output, formatted as a plain decimal number. No prefix, no newline handling beyond what the host print sink does, no thousands separators.

This is the function you reach for first when debugging a script: cheap, unambiguous, and works on anything that fits in an `i64` (which includes `bool` and pointer-sized values via a cast).

```ember
fn main() -> i64 {
    let mut total: i64 = 0;
    for (let mut i: i64 = 1; i <= 5; i += 1) {
        total += i;
    }
    print_i64(total);  // 15
    return 0;
}
```

## print_f32

```text
print_f32(v: f32) -> void
```

Prints a 32-bit float to the host's output. Formatting matches C's `%g`: the shortest representation that round-trips, switching to exponential notation for very large or very small magnitudes.

```ember
fn main() -> i64 {
    let a: f32 = 1.5;
    let b: f32 = 2.5;
    print_f32(a + b);   // 4
    print_f32(b / a);   // 1.66667
    return 0;
}
```

## print_str

```text
print_str(s: u8[]) -> void
```

Prints a raw `u8[]` byte slice to the host's output, writing exactly the bytes in the slice with no null-termination assumptions and no handle lookup. A string literal passed directly as this argument converts to `u8[]`, because that is what `print_str`'s parameter is declared as; the same literal would convert to a `string` handle instead if passed somewhere a `string` is expected. See [Types](../10-language/10-types.md#string-literals-and-the-string-handle) for the full context-dependent conversion rule.

```ember
fn main() -> i64 {
    print_str("still just a slice, not a string handle");
    return 0;
}
```

`print_str` also works on any `u8[]` you have constructed or sliced yourself, not just literals:

```ember
fn main() -> i64 {
    let letters: u8[5] = [104, 101, 108, 108, 111];
    print_str(letters[..]);  // hello
    return 0;
}
```

> **NOTE:** `print_str` takes a `u8[]` slice (a string literal, or any raw byte buffer). To print a `string` *handle*, the value you get back from `string_from_slice`, f-string interpolation, or the `+` concatenation overload, use your host's string-handle printing native (see [Strings](30-strings.md) for how `string` handles are created and combined). Passing a `string` handle where a `u8[]` is expected, or vice versa, is a compile error, not a runtime one.

## Finding where a program trapped

A release build reports a runtime trap without a position:

```
ember: RUNTIME TRAP: bounds check: index out of range (bounds check)
```

Run with `--debug` and the same trap names the source position, the function,
the operands, and the calling frames. Positions inside an imported file report
that file:

```
ember: RUNTIME TRAP: lib/pick.ember:4:12 in lib_pick: bounds check: index out of range (bounds check) [index 5, length 3]
ember:   called from main.ember:6:13 in main
```

A thrown value shows as `[thrown V]`. At most 8 calling frames are listed.
Release output is unchanged, and release code carries no extra tables.

---

Related pages: [API Overview](00-overview.md), [Strings](30-strings.md), [Assertions](20-assertions.md).
