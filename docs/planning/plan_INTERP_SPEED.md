# The interpreter gets faster (2027-01)

Games run on the ThinIR interpreter (`src/thin_interp.cpp`) in a browser until their compiled version is ready; shared links and community games stay on
it; on a browser without WebAssembly there is nothing else. This document says what was measured, what was built, how it was shown that nothing but the
time has changed, and what is left.

## 1. What was found before anything was built

`tools/perf/interp_stats.py` plays every bundled cart (900 ticks, `tools/perf/input.txt`) on a counting build (`-DEMBER_INTERP_STATS=1`,
`src/thin_interp_stats.hpp`) and adds up which instructions run, in pairs and in threes. Every cart has the same weight. The web module runs the same instructions:
`tools/perf/interp_stats_web.cjs` plays the same 900 ticks in a counting build of it, and every count, pair and triple of all 29 carts is equal.

The ten most frequent of 627 million instructions, before (names in mixed case are ThinIR operations that ran on their slow general handler):

| instruction | share, mean of the carts | most |
|---|---|---|
| LOAD_FRAME_INT | 17.73 % | 29.5 % (room_404) |
| Cmp | 8.42 % | 15.7 % (mosskeep) |
| ConstInt | 8.30 % | 15.1 % (lantern_wall) |
| CONST_INT_IMM32 | 5.71 % | 32.2 % (hello) |
| BR | 5.53 % | 8.7 % (mosskeep) |
| STORE_FRAME_INT | 4.80 % | 9.0 % (ridge_run) |
| DepthCheck | 4.79 % | 24.6 % (hello) |
| CallNative | 3.92 % | 24.6 % (hello) |
| LoadGlobal | 3.47 % | 9.9 % (iron_crater) |
| LoadFrame | 3.22 % | 6.9 % (updraft) |

Four things stood out, and only the last one had been expected:

1. **43 % of all instructions ran on the slow handlers; about 26 % by mistake.** These have a fast form (`Cmp`, `ConstInt`, `LoadGlobal`, `Add`, ...); the
   others (calls, array addresses, conversions) never had one. A repair of 30 December switched the register table off for every function in
   which something "addresses the home of a register", and every function that loads through an address seemed to: in such a load `meta.frame_off` is the
   home of its own result and not a place. Making the test exact gave 1.3 to 1.5 times.
2. **A walk over all blocks of a function at every call** (its fingerprint, to see that it was not edited): 5 to 23 % of the time. And every native was
   looked up by its name at every call.
3. **In the JavaScript fallback the loop was never compiled to fast code.** V8 leaves every function of more than 61,440 bytes of its bytecode out, and
   the loop, with the traps and the calls folded into it, was over that. Nothing but a factor of seven shows it.
4. Four of ten instructions only carried operands (locals, constants, globals, loads from an address), and an `if` was four instructions: compare, the constant 0,
   compare with it, branch.

## 2. What was built

`src/thin_interp_bc.hpp` describes it where it is; in short:

- **One address space for operands.** Frame, registers and constants of a call lie in one block, an operand is a distance from the frame's top. An
  instruction reads a local, a constant or a register alike and writes its result where it is stored. Loads and stores of locals vanish.
- **The decoder shows what the handlers used to check.** Every read comes after a write of the same kind on every path, or the function runs on the general
  ("canonical") handlers as before, with a tag for every register. All 3,218 functions that the carts run are decoded; damaged or hand-made code is not.
- **Calls.** What a call site found out (the native's function and shape, the slots of a callee's parameters) is kept as a plan. A host that no longer changes a
  module holds an `InterpEpoch`: then a function and a native are looked at once and not once in every run. The console and Ember Window do.
- **No `try` and no destructor on the way of a call** (`InterpRun`): a trap is given its place, and everything left behind is put right, where the run ends.
  In the JavaScript fallback each such call went through a function of its own.
- **The loop is small** (`EMBER_OWN_FN`, `EMBER_FAR`): what is rare is a function outside it. `tools/perf/fallback_loop_size.cjs`
  looks at the built module, in `tools/build_console_web.sh --fallback` and in the web gate.

Fused instructions, chosen by the counts; "share" is of the instructions that run now, and each stands for as many as it says:

| instruction | stands for | share |
|---|---|---|
| compare and branch (`BEQ` `BNE` `BLT` `BLE`, unsigned, floats) | compare, constant 0, compare, branch | 12.7 % |
| compare with a global and branch (`BNEG` `BEQG` `BLTG` `BGEG`) | the same and the load | 5.2 % |
| `ELG`, `ELGW`: an element of a global array | bounds check, address, load | 4.5 % |
| `ELR`, `ELRW`: an element of a list or a slice | the same | 2.2 % |
| `MADD`: a * b + c | two | 2.3 % |
| `FORLT`, `FORLTG`: the end of a loop | step, budget check, (load,) compare, branch, jump | 2.2 % |
| the depth check inside a call; arguments fetched from frame, constants and globals by the call | one and one for each argument | 13.7 % |

Tried and taken out again, each under 1 % on the whole: the end of a loop with `<=` (0.3 %), `g < x` and `x <= g` with a global (0.3 %). Not built, because the counts do not ask for it:
elements of local arrays with the check inside (under 0.1 %), arithmetic with a global operand (at most 1.2 % each), two-way element stores.
The checked address alone (`ELGA`, `ELRA`, 0.7 % together) stays because the decoder passes through it on the way to the others.

The ten most frequent now, of 213 million:

| instruction | share, mean of the carts | most |
|---|---|---|
| CALLN | 11.11 % | 63.0 % (hello) |
| ADD | 10.33 % | 22.1 % (blaze_maze) |
| LDG | 8.28 % | 15.4 % (lantern_wall) |
| BUDGET | 5.53 % | 9.9 % (steamworks) |
| BLE | 4.50 % | 11.0 % (tidewatch) |
| MOV | 4.12 % | 10.7 % (kiln_stack) |
| SUB | 4.01 % | 12.1 % (room_404) |
| ELG | 3.53 % | 13.4 % (ember_pinball) |
| JMP | 3.30 % | 6.6 % (ember_pong) |
| BEQ | 3.19 % | 16.4 % (hello) |

## 3. What has not changed, and how that is known

- **Units.** The budget checks stay where the lowering put them, and the charge at a function's entry is counted on the ThinIR. A fused loop end does
  step, check, compare in the old order.
- **Results, traps, places.** An instruction that stands for several operations holds at most one that can trap, and the map from instruction to source
  names that one. Traps carry the same texts and operands.
- **Hostile programs.** An index is compared as an unsigned 64-bit number with the length before it is multiplied; lengths of lists are read where the
  lowering reads them, never kept over a call or a store. Registers of decoded functions are not cleared, and it is shown for each function that none is read before it is written.
  A function costs at most a few passes over its operations to decode; the number of blocks times registers that are followed is bounded, above it the function stays on the general handlers.

| proof | what it compares | result |
|---|---|---|
@PROOFS@

The controls: ten deliberate faults of the decoder (`interp_bc::BcFault`: a value read after its place was written, a branch with the wrong sense, a length one
too large, a lost budget check, ...). Each must be seen by a hand-made function, and each that the language can show by the random programs too.

**What the tests found while it was built**, all repaired. The random ThinIR: two registers that share a home while both are alive; a register that is read as a
float and as a whole number; a branch on a float; a pair of registers whose neighbour is used alone. The language's own tests: the address of a field that
does not start at its aggregate; a slot that a catch block writes.

## 4. Numbers

@NUMBERS@

## 5. Open

@OPEN@
