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
  unguarded over the input.

A recursing, looping or dividing program can therefore hang or crash the
process running the preview. Only give it files you trust. Use `ember_cli`
(the native compiler) for anything untrusted.

## Supported subset (Win64 x64, Linux SysV x64, and macOS ARM64)

- scalar types: `i64`, `bool`, `void`, `f32`, `f64`, and `string`
- `global` and `const` declarations backed by a stable host RW data arena (`array_data_ptr`) with synthesized `__init_globals` initialization and `const` immutability checking
- `let` / `let mut` / `const`, `if` / `else`, `while`, `do-while`, C-style `for`, `for-each` over slices (`for (x in s)`), `switch`/`case`/`default`, `match`, `defer` (LIFO cleanups across block exit, `return`, `break`, `continue`, and a `throw` out of the same function; unlike the native backends, defers of intermediate or catching frames do not run on a cross-frame throw), `try`/`catch`/`throw` (frame-chained handler stack), `break`, `continue`, and `return`
- arithmetic, bitwise, comparison, logical, unary (`-` int & float, `!`, `~`), compound assignment (`+=`..`>>=`), prefix/postfix `++`/`--`, ternary `?:`, `as` casts, `sizeof`, and `offsetof`
- string concatenation/equality/length and f-string interpolation of scalar locals
- fixed arrays `T[N]`, slices `T[]` (`arr[..]` 16-byte `{ptr, len}` fat pointers, `len(s)`/`.len`, slice params & non-local slice returns with local-escape checking), array literals `[...]`, and unsigned bounds-checked indexing (`a[i]`, `s[i] = v`)
- nested structs and general lvalues (`p.x = v`, `a.b.c`, `arr[i].x`, `s.buf[i]`), pass-by-value multi-field struct parameters, and multi-field struct return values
- enums and variant matching
- direct calls up to 8 arguments (stack spill args on Win64/SysV/ARM64), multiple functions, forward calls, and recursion
- external host native dispatch (`abs_i64`, `min_i64`, `max_i64`, `clamp_i64`, `sqrt_f64`, `sin_f64`, `cos_f64`, `pow_f64`, `floor_f64`, `ceil_f64`, `abs_f64`, `array_*`, and cooperative `coroutine_*`/`yield` helpers) via pre-RX-seal relocation (`cg_ext_fixups` + `cg_link_externals` + `native_symbol_addr`)
- unified 16-byte `{fn_id, env_ptr}` function handles (`&fn`, `&mod::fn`), non-capturing, by-value capturing, and by-reference capturing lambdas (`fn [x, &y](args) -> ret { body }`, including nested captures), and indirect calls (`f(args)`, `(expr)(args)`) via an in-buffer PC-relative dispatch thunk
- cooperative coroutines (`coroutine_start`, `coroutine_next`, `coroutine_done`, and `yield expr;`) backed by Win32 fibers on Windows and `ember_ctx_switch` on Linux x64 / macOS ARM64 via the in-buffer `__coro_trampoline`
- annotations (`@realtime`, `@export`, `@entry`, `@on_tick`, `@plugin`, `@param`, `@preset`, `@sidechain`, custom tags) with full `@realtime` contract enforcement (no string allocation, no `try`/`catch`/`throw`, no `yield`, no allocating natives, no non-`@realtime` callees, and acyclic `@realtime` call graph verification)
- namespaces (`namespace M { ... }`), cross-module `link "mod.ember" as alias;` resolution (both in-memory registry and sibling file loading in `emberc.ember`), qualified calls/handles/globals (`alias::fn()`, `&alias::fn`, `alias::CONST`), `priv` visibility checks, and `static_assert`
- self-hosted ThinIR backend (`self_hosted/thin_ir.ember`, `compile_and_run_ir`): AST-to-ThinIR lowering, constant folding, algebraic simplification, copy propagation, dead-code elimination, structural/frame-span validation, IR text dumping, and 3-ABI native codegen
- an input entrypoint shaped as `fn main() -> i64`
- ASCII input files (converted via balanced divide-and-conquer chunking in `emberc.ember`)

Method-call OOP syntax (`s.foo()`) remains outside Ember's C-style procedural subset and fails closed with `-313`.

`correctness_tests/` is the native-vs-self-hosted differential corpus. On
macOS ARM64 and Linux x64 it runs as the `self_hosted_correctness` ctest through
`correctness_tests/run_correctness.sh <ember_cli>` (60 positive + 20 reject, 0 skipped);
on Windows `correctness_tests/run_correctness_audit.ps1` covers the same corpus
with full 64-bit results. `correctness_tests/run_lang_allowlist.sh` additionally
runs the in-subset `tests/lang/` allowlist (`correctness_tests/lang_allowlist.txt`)
through `ember_selfhost_preview.exe` as the `self_hosted_lang_allowlist` ctest.
