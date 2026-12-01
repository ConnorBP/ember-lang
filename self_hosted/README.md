# Ember self-host preview

`ember_selfhost_preview.exe` is generated in the build directory from
`emberc.ember` using the normal `ember_bundle` tool. It reads one input path
from standard input, compiles the file with the Ember-written frontend and x64
emitter, then executes its `main` function.

```console
echo examples\program.ember | buildt\ember_selfhost_preview.exe
```

## Safety: trusted input only

The preview is an experiment, not a sandbox. It compiles the input file to
native code and runs it in its own process with **none** of the native
compiler's runtime guards:

- no loop/entry budget (an infinite loop hangs the process),
- no call-depth limit and no stack probe (unbounded recursion crashes it),
- no division checks (`x / 0` or `INT64_MIN / -1` raises a hardware
  divide fault on x64; on arm64 it silently yields a wrong value),
- the bundled `ember_selfhost_preview` is built with FFI permission and the
  bundler's guards off, so the Ember-written lexer/parser themselves also run
  unguarded over the input (and the byte-to-string conversion is quadratic in
  the file size).

A recursing, looping or dividing program can therefore hang or crash the
process running the preview. Only give it files you trust. Use `ember_cli`
(the native compiler) for anything untrusted.

## Supported subset

- scalar types: `i64`, `bool`, `void`, `f32`, `f64`, and `string`
- `let` / `let mut`, `if` / `else`, `while`, C-style `for`, and `return`
- arithmetic, bitwise, comparison, and logical operators
- string concatenation/equality/length and f-string interpolation of scalar
  locals
- flat struct literals, field reads, and whole-struct copies between locals of
  the same struct type (struct-typed PARAMETERS only when the struct has a
  single field: a param owns one 8-byte slot and a call passes one word per
  argument, so a multi-field struct param is rejected with `-401`)
- enums and variant matching
- direct calls with up to four scalar arguments
- multiple functions, forward calls, and recursion
- an input entrypoint shaped as `fn main() -> i64`
- ASCII input files (the preview converts `file_read_bytes` through the current
  IO-extension byte surface)

Arrays, slices, switch, try/catch, lambdas, coroutines and `yield`, for-each,
defer, function handles, cross-module calls, and other full-language features
are outside this preview. The self-hosted sema rejects parsed out-of-subset
syntax with a clear message and a stable `-3xx` result; codegen-level limits
(for example a local that would not fit the reserved stack frame, a frame
over 1 MiB, or a multi-field struct parameter) fail with `-4xx` instead of
generating incorrect code.

`correctness_tests/` is the native-vs-self-hosted differential corpus. On
Apple Silicon it runs as the `self_hosted_correctness` ctest through
`correctness_tests/run_correctness.sh <ember_cli>` (8-bit exit codes); on
Windows `correctness_tests/run_correctness_audit.ps1` covers the same corpus
with full 64-bit results. Four `reject_*.ember` fixtures (`reject_float`,
`reject_match`, `reject_string`, `reject_struct`) predate float/match/string/
struct support and are stale: the POSIX runner reports them as SKIP.
