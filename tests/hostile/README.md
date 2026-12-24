# Hostile programs (docs/planning/plan_ARM_SPEED.md, section 4.3)

Level 2 of the JIT generator may only become the default when nasty programs give the same result on the interpreter, level 0 and level 2.
This folder holds the tools for that.

| File | What |
|---|---|
| `gen_hostile.py` | Makes valid but nasty Ember programs from a seed (`--seed S --count N [--only scenario,...]`). Same seed and index, same program. |
| `hostile_run.cpp` | Runs many programs in one process: the interpreter, then JIT level 0 and 2 (`--modes i,0,2`, or `i/forward,index` for option words). Compares the whole transcript: load result, units of every tick, the globals `H0`..`H3`, log lines, the trap (message, line, column), picture and saves. `--verbose` prints both transcripts of a difference, `--stats`, `--digests`, `--transcripts`, `--strict`, `--min-jit P`. A program may start with `//@budget N`, `//@setup N`, `//@depth N`. |
| `run_hostile.sh` | The fixed set (seed 101: 1,500 programs natively; seed 102: 150 programs on the AArch64 JIT under qemu, the same 150 natively, their interpreter transcripts must agree) and `--long SECONDS SEED HOST [ARM]` for a long run. This is the CI job `hostile-programs`. |
| `games_random.py` | Every bundled game on a random input script for N ticks (60,000 by hand): the interpreter against the JIT at a level, summary line, a picture hash every 100 ticks, audio summary and traps. |

ctest: `hostile_programs_gen` + `hostile_programs` (400 programs natively, 60 under an emulator).

A trap ends a program (as in `console_run`), so a scenario's inputs come from tables indexed by the tick: the first ticks are in range, a later tick
brings the edge that traps. What the program did before the trap shows in the globals and in the units of every tick.

Scenarios: `index divshift float spill ctrl recur frame args trapexpr throw budget rand cond alias copy narrow native list`.
A difference: run the program alone with `hostile_run --verbose --modes i,0,2 FILE`, then `--modes i/forward/operands/cmpbr/index/layout/framesp` to find
the option, then cut the program down by hand (remove scenarios with `--only`, then lines).

Not covered: garbage-collected objects (`new`, `*T`), strings and f-strings, vec/mat handles, enums and `match`, imports, hot reload, natives with struct
arguments, music and shader natives, threads and coroutines, and the per-call interpreter fallback (private stacks).
