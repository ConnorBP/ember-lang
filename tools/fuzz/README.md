# The differential fuzzer (GA-COMP-06)

A generator of random valid Ember programs and a driver that runs each one on every back end and compares what happened.
The point: a miscompile, a back-end difference or a pass that changes a result shows up as a small program, not as a wrong
frame in a game a year later. It is also the evidence for compiling community carts on the web
(`docs/planning/plan_WASM_BACKEND.md`, step J1f).

| File | What |
|---|---|
| `gen.py` | The generator. `gen.py --seed S [--size N] [--feature a,b]` prints a program; the same seed gives the same text. Programs are type-correct by construction (every expression is built for a wanted type), use integers of every width, floats, structs (nested, with array fields), fixed arrays, slices, enums, `match` (integer, enum, bool, struct with a guard), lambdas, `for`/`while`/for-each loops, calls, namespaces, constants and globals. `main` folds everything into one `i64`. A program may trap on purpose (divide by zero, bounds, `MIN / -1`). Features: `ints floats structs arrays slices enums match lambdas loops calls ns globals subslice natives`, and only on request `charge` and `floatbits` (`--feature +floatbits` is the default set and this one: every float goes into the result with its exact bits, by `f64_bits` and `f32_bits`, and NaN are made in many ways, also where a global starts), `texts` (comparisons of texts), `defer`, `blists` (bounded lists, and variables without a start). Lambdas are in one program of five (the WebAssembly emitter refuses them). |
| `fuzz.py` | The driver. `run` (many seeds, 3 jobs, prints the seeds, shrinks one program per kind of difference into `--out`), `file` (one program, every back end's line), `shrink`. |
| `wasm_worker.cjs` | A long-lived node helper of `fuzz.py` (the wasm module is run under node, in the carts' imported-memory form). |
| `run_fuzz_ci.sh` | The CI tests: `fixed` (1000 seeds, then 500 of the second row: `texts,defer,blists` with everything but lambdas), `bits` (300 seeds with `+floatbits`; its control is a host whose `f64_bits` shows another NaN), `controls` (a fault in each back end must be seen; an empty run and a missing build must fail; the same seed gives the same program), `shrink`. `hot`, `far` and their controls. ctest names `diff_fuzz_fixed`, `diff_fuzz_bits`, `diff_fuzz_controls`, `diff_fuzz_shrink`, label `backend_conf`: only the `backend-conf` job runs them. |
| `../../.github/workflows/fuzz-nightly.yml` | The long run: every night and by hand (Actions, "fuzz-nightly", inputs seed, minutes, features), x64 and the AArch64 JIT under qemu. |

## What is compared

For each program, with the pass settings `none`, `default` (the wasm recipe) and the full recipe:

1. **Back ends at one pass setting**: the ThinIR interpreter, the native JIT at its code generation levels 0, 1 and 2 (lines `jit`, `jit1`, `jit2`; the handhelds run level 2), the WebAssembly module and (with `--a64`) the AArch64 JIT
   under qemu. The whole line must be equal: result bits or trap (reason, **line:column**, operands), the **budget units**, and a
   hash of the globals.
2. **Pass settings**: result or trap reason and the globals must not change between `none` and the others (a changed place alone
   is reported as its own kind, `loc`).
3. **The tree-walker** (`math_matrix_runner --backend tw`, x86-64 only): result or trap reason equal to the interpreter's. Not when the
   interpreter ran out of budget: the tree-walker's runner has twenty times as much and goes on.

4. **A lower call-depth limit** (3, 5, 8 or 12, by the program's hash), the same on every back end, the wasm module taking it from its host:
   a stack overflow must happen in the same call everywhere.
5. **Checked arithmetic** (`--debug`: a signed overflow traps), on the interpreter, the JIT and the tree-walker; the wasm emitter refuses it,
   so it is not compared there.

A program the WebAssembly emitter refuses is compared on the other back ends only and counted ("wasm refused"). The tree-walker's runner has
no math natives, so programs that call one (about half) are not run on it. A float stored in a global, an array or a slice goes through
`cn64`/`cn32` (a NaN becomes 0.0): the sign bit of a NaN is not defined by WebAssembly (V8 and the x86 JIT differ in it), so the globals hash
would differ with no program able to tell.

## Settings of the JIT

`fuzz.py` compares the back ends at one setting of the code generator. `jit_fuzz.py` compares the settings with each other: levels 0, 1 and 2,
each without and with register allocation, the option list `regs`, the tree-walking generator, four pass recipes, checked arithmetic and a
call depth of four, all against the interpreter (`jit_runner.cpp`: one process for a batch of programs; x64, or AArch64 with `--emulator`;
`--wasm` compares the WebAssembly module as well). Its programs are smaller and aim at one thing each:

| Generator | What | Judge besides the interpreter |
|---|---|---|
| `gen_loop.py` | loops over a few variables and parameters of every width: what a register allocator, skipped loads and fused stores meet | |
| `gen_agg.py` | structs, fixed arrays and payload enums as arguments, results, choices, assignments, thrown and matched | a model in Python (`// model: N`) |
| `gen_gc.py` | pointers in variables, globals, structs by value and arguments whose neighbours collect, `delete` | a model: the result or `// model-trap: TEXT` |
| `gen.py` | the programs of `fuzz.py` | |

`ctest -R jit_fuzz` runs `jit_fuzz.py fixed` (fixed seeds; it also fails when register allocation changed too few functions, so a run that
tests nothing does not pass) and `jit_fuzz.py controls`: `jit_runner_mut` has four faults built into the x64 emitter (`JIT_MUT` in
`src/thin_emit.cpp`), and each must be found within a fixed number of programs.

`tests/em_memory` is the fuzzer of the memory check for loaded modules (`src/thin_ir_memory.cpp`).

## Use

```
cmake --build build -j3 --target ember_cli backend_conf_runner math_matrix_runner
python3 tools/fuzz/fuzz.py run --build build --seed 1 --count 5000 --jobs 3 --out /tmp/fz_out      # 3 jobs: the limit on a shared machine
python3 tools/fuzz/gen.py --seed 1234 > p.ember                                                     # the program of one seed
python3 tools/fuzz/fuzz.py file --build build p.ember                                               # every back end's line
python3 tools/fuzz/fuzz.py shrink --build build --out small.ember p.ember
# the AArch64 JIT, slower (about 1 program a second):
python3 tools/fuzz/fuzz.py run --build build --a64 "qemu-aarch64 -cpu cortex-a35 -L /usr/aarch64-linux-gnu -E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib build_a64/backend_conf_runner" --seed 1 --count 200
ctest -R diff_fuzz            # the three CI tests
# every setting of the JIT, 20 minutes; then one seed by itself
python3 tools/fuzz/jit_fuzz.py run --build build --seed 50000 --minutes 20 --wasm --out /tmp/jf_out
python3 tools/fuzz/gen_agg.py --seed 50017 > p.ember && build/jit_runner p.ember

ctest -R diff_fuzz            # the CI tests
```

## Programs in the shape of inner loops (`--feature hot`)

`gen_hot.py` makes other programs than `gen.py`: what the decoder of the interpreter (`src/thin_interp_bc.hpp`) puts together. Elements of global, local and
list arrays with indexes in range, one past the end, negative and so large that index times size wraps round; loops whose limits lie in locals, globals
and constants or change on the way; compares joined with `&&` and `||`; values that are read before and after something writes their place. Nothing of it
is refused by the WebAssembly emitter, so every program is compared on all three back ends. With `--interp-fault N` the decoder has a deliberate fault
(`interp_bc::BcFault`) that must be found; without it every decoded function is audited on the way (`--interp-audit` of `backend_conf_runner`).
Random ThinIR, which holds what no program of the language can, is in `tests/interp_bytecode_test.cpp`.

## Programs with large structs (`--feature far`)

`gen.py` makes structs of a few dozen bytes, so no access behind a computed address has an offset above 255 there. `gen_far.py` puts pads of up to 5,000
bytes between the fields, so that they stand on both sides of every limit an instruction has for its offset (127, 255, 4,095, 8,190), at odd places too:
numbers of every width, slices, texts, handles, small structs with a slice of their own, arrays, lambdas now and then; as globals, locals, elements,
parameters, results, elements of bounded lists. Every field and the bytes of the pad behind it go into the checksum: a back end that writes beside the
place AND reads from there agrees with itself, and only what it wrote over shows it. A program whose globals hold addresses says so in its first lines and
is compared without the hash of their raw bytes. ctest `diff_fuzz_far`, and `diff_fuzz_far_controls`: an emitter that is wrong only at offsets above 255
(fault 27 of the WebAssembly emitter) must be found. The console's growable lists and maps of such structs are in `tests/hostile/gen_hostile.py --only far`.

Exit 0: no difference. 1: a difference (the shrunk programs are in `--out` as `diff_<seed>_<hash>.ember` with a `.txt` next to them).
2: the harness failed (too few programs compared, too many rejected by the front end, a missing tool).
`FUZZ_PERTURB=wasm|jit|jit1|jit2|tw|passes|a64` makes the driver flip a bit on that back end (the control).

## Reading a difference

`diff_*.ember.txt` names the kind: `backend:interp~wasm:value` (the interpreter and the wasm module gave different results at one
pass setting), `passes:none~full:reason`, `tw:result`. Run the shrunk program through `fuzz.py file` to see every line. The pass list
that triggers it is found by bisecting `--passes` on `backend_conf_runner` (`CONF_DUMP_IR=1` prints the IR). A repaired difference
gets a fixture in `tests/lang` (the backend-conf corpus runs it on every back end), not a seed.

## Findings

`TODO.md` ("J1f") lists what the fuzzer found, what was repaired (each with a fixture in `tests/lang`) and what is open.
