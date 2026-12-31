# Getting Started

This page runs the smallest Ember program, shows what you get on screen, and then a slightly larger program that introduces `let`, `if`, and `while`. Every program here is run by the test suite, so what you read is what happens.

## Hello, World

Every Ember script needs a `main` function that returns `i64`. The command line runner calls `main` and uses the returned value as the exit code of the process; `0` conventionally means success.

```ember
fn main() -> i64 {
    println("Hello, Ember!");
    return 0;
}
```

Save this as `hello.ember` and run it:

```text
$ ember run hello.ember
Hello, Ember!
```

That is all: no flag, nothing to import, nothing else to declare. `main` is found automatically as the entry point, and `println` is a built-in that writes a line to the output.

There are four print functions, and none of them needs a flag:

| Function | Writes |
| --- | --- |
| `print(s)` | a string, no line break |
| `println(s)` | a string, then a line break |
| `print_i64(n)` | a 64-bit integer, no line break |
| `print_f64(x)` | a 64-bit float, no line break |

They combine like this:

```ember
fn main() -> i64 {
    print("answer: ");
    print_i64(42);
    println("");
    print("half: ");
    print_f64(0.5);
    println("");
    return 0;
}
```

```text
$ ember run answer.ember
answer: 42
half: 0.5
```

Printing is free. Things that reach outside the program (reading and writing files, listing folders, starting other programs, reading a line from the keyboard, and running native code) are refused when the program is compiled unless you start it with `--ffi`, for example `ember run tool.ember --ffi` (or `--allow-native-code` when a script only needs raw native code). Only do that for programs you trust.

## Running a Script

```text
ember run hello.ember            # compile and run main
ember run hello.ember --debug    # checked arithmetic, and a trap names file:line:col
ember test dir                   # run every .ember file in dir as a test
```

The exit code of `ember run` is the low 8 bits of the value `main` returns, so `return 3;` ends the process with code 3. A trap (for example an index out of range) ends it with code 70 and a message on standard error.

A program that runs too long or recurses too deep is stopped by a trap. `--budget N` sets the instruction budget of a call (default 100 million; the suffixes K, M and G work, and `0` means no limit), and the trap message ends with `(raise with --budget)`. Calls can nest 512 deep; `--max-depth N` can lower that, never raise it.

Other hosts (a game, an editor panel, the Ember Pocket console) run the same scripts; each decides where printed output goes. Everything else in this guide is about the script side, which is the same everywhere.

## A Slightly Bigger Example

Here is a program that introduces three of the most common statements you will write: `let` for local variables, `if` for branching, and `while` for looping.

```ember
fn main() -> i64 {
    let mut total: i64 = 0;
    let mut i: i64 = 1;

    while (i <= 10) {
        if (i % 2 == 0) {
            total = total + i;
        }
        i = i + 1;
    }

    print_i64(total);
    println("");
    return 0;
}
```

```text
$ ember run evens.ember
30
```

Walking through it:

- `let mut total: i64 = 0;` declares a mutable local variable named `total` with explicit type `i64`, initialized to `0`. Without `mut`, `let` gives you an immutable binding, reassigning it later would be a compile error.
- `let mut i: i64 = 1;` declares the loop counter the same way.
- `while (i <= 10) { ... }` repeats its body as long as the condition holds. The condition must be a `bool` expression; Ember has no "truthy" integers, so `while (i)` is not legal, you always write an explicit comparison like `i <= 10`.
- `if (i % 2 == 0) { ... }` branches on a `bool` expression the same way `while` does. This example has no `else`, but `else` and `else if` chains work exactly as you would expect.
- `total = total + i;` is a plain assignment to the already-declared `total`. Ember also supports compound forms like `total += i;`.
- `i = i + 1;` advances the loop counter by hand, since this is a `while` loop rather than a `for` loop.

Running this script prints `30`, the sum of the even numbers from 1 to 10.

> **NOTE:** `if` and `while` conditions in Ember are always `bool`. There is no implicit conversion from `i64` (or any other type) to `bool`, so a condition like `i % 2 == 0` must use an explicit comparison operator rather than relying on zero/non-zero truthiness.

## Next Steps

- [10-language/10-types.md](10-language/10-types.md) covers Ember's primitive types, structs, arrays, slices, and handle types like `string` in full.
- [30-examples/10-fibonacci.md](30-examples/10-fibonacci.md) walks through a complete example script that combines recursion, `for` loops, `while` loops, and `defer`.
