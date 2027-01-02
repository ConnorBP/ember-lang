# Hostile programs (docs/planning/plan_ARM_SPEED.md, section 4.3)

Level 2 of the JIT generator may only become the default when nasty programs give the same result on the interpreter, level 0 and level 2.
This folder holds the tools for that.

| File | What |
|---|---|
| `gen_hostile.py` | Makes valid but nasty Ember programs from a seed (`--seed S --count N [--only scenario,...]`). Same seed and index, same program. |
| `hostile_run.cpp` | Runs many programs in one process: the interpreter, then JIT level 0 and 2 (`--modes i,0,2`, or `i/forward,index` for option words). Compares the whole transcript: load result, units of every tick, the globals `H0`..`H3`, log lines, the trap (message, line, column), picture and saves. `--verbose` prints both transcripts of a difference, `--stats`, `--digests`, `--transcripts`, `--strict`, `--min-jit P`. A program may start with `//@budget N`, `//@setup N`, `//@depth N`. |
| `gen_limits.py` | Four fixed programs beyond the reach of the short forms of an instruction: globals up to 524 KB away, more than 4,095 functions, frames up to the limit, branches over thousands of instructions. ctest `hostile_programs_limits`. |
| `run_hostile.sh` | The fixed set (seed 101: 1,500 programs natively; seed 102: 150 programs on the AArch64 JIT under qemu, the same 150 natively, their interpreter transcripts must agree) and `--long SECONDS SEED HOST [ARM]` for a long run. This is the CI job `hostile-programs`. |
| `gen_scope.py` | Programs that crowd list and map statements into few functions (nested walks, leaving them by `break`, `continue`, `return`, defers, views held while the store grows, struct and array values, references, a trap on a late tick), for the statement scopes of `src/thin_lower.hpp`. `hostile_run` takes a control in front of a mode: `ns:` (no sharing), `poison:` (the bytes of a closed scope are written over; units left out), `retry:` (the second lowering), `fault1:` (the deliberate fault). ctest `hostile_scopes` compares `i,ns:i,0,ns:0,2,ns:2,poison:i,poison:2,retry:0` and needs functions that really shared (`--need-shared`); `hostile_scopes_fault` must fail. `--past-trap` keeps ticking after a trap. |
| `gen_scope_lang.py` | The same idea for `ember test DIR`, with what the console has not: a coroutine that yields inside nested walks while its caller walks, pushes and puts, and lambdas that walk. Each program carries the checksum of a model in this script and returns 77 when it agrees. By hand: `gen_scope_lang.py --seed S --count N --out DIR`, then `ember test DIR` (also with `EMBER_JIT_LEVEL=1` and `2`). |
| `games_random.py` | Every bundled game on a random input script for N ticks (60,000 by hand): the interpreter against the JIT at a level, summary line, a picture hash every 100 ticks, audio summary and traps. |

ctest: `hostile_programs_gen` + `hostile_programs` (400 programs natively, 60 under an emulator).

A trap ends a program (as in `console_run`), so a scenario's inputs come from tables indexed by the tick: the first ticks are in range, a later tick
brings the edge that traps. What the program did before the trap shows in the globals and in the units of every tick.

Scenarios: `index divshift float spill ctrl recur frame args trapexpr throw budget rand cond alias copy narrow native list match misc trydeep`, `tval` (maps whose values are texts; asked for by `--only tval`, never in a random handful, so the programs of the older seeds stay as they were) and `handles` (calls through function handles and lambdas with matching layouts: integers, a slice, a struct over 16 bytes, a float, a struct return; asked for by `--only handles`, likewise: the JIT checks the layout of every indirect call, so a false trap shows as a difference) and `far` (fields far inside the elements of an array, on both sides of every limit of an address form, in global and local arrays and behind slices, with a checksum over every field after the changes; asked for by `--only far`). A quarter of the
programs are "calm": no trapping input, all 24 ticks run (state over many ticks).
A difference: run the program alone with `hostile_run --verbose --modes i,0,2 FILE`, then `--modes i/forward/operands/cmpbr/index/layout/framesp/cold/norm/divc/intidx/direct/nodepth` to
find the option (every mode after `i` is compared with `i`), then cut the program down by hand (`--only scenario` in the generator, then lines).
Hostile_run also fails a run whose requested level is not the level that ran (`MODE MISMATCH`), so an ignored level cannot pass as equal.

`found/` holds the programs of differences found. KNOWN-1 (`found/trap_terminator_message.ember`, the message of the trap at the end of a `match`) is repaired in `src/`; the file stays as a regression test.

Not covered: garbage-collected objects (the console has no heap), strings and f-strings (not on the console), vec/mat handles, imports, hot reload, natives with
struct arguments, music and shader natives, threads and coroutines, the per-call interpreter fallback (private stacks), call depth limit 0 (the console ignores it),
and the made-up functions with stack places outside the frame (`emit_places`, `tests/emit_places_test.cpp`, which needs no console).

Also not covered: frames so big that a value's home is out of the short frame offsets' reach (`ldur` +-255): they are read through x10, and the carts (`cart_cmp.sh`) are the guard for that today.
