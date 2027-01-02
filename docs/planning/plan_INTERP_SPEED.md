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
  ("canonical") handlers as before, with a tag for every register. Which functions that are is in 2.1.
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

### 2.1 Functions that are not decoded

A function that stays on the general handlers as a whole runs 40 to 50 times slower than its decoded twin in the WebAssembly module, and 1.5 to 2.4 times slower than before the
rewrite, because these handlers now have a function call of their own each. The first version left two kinds of ordinary functions there; a review found
the first, looking for more of them found the second:

1. **A struct whose size is no multiple of eight, passed by value, and the call's result used.** The lowering puts every place it gives out after that struct at
   an odd offset, also the home of the result; the call belongs to a general handler, which writes the result there, and a decoded instruction reads whole
   slots only. Now the register stays in the table and is fetched from its home after that handler. Two things must hold: nothing else uses the home, and no
   general handler reads the register after a decoded instruction wrote it (it would look in the home). `place()`, `can_fetch`, `take_results`.
2. **A small struct with a narrow last field, behind a condition with `&&` or `||`.** The load of a narrow field takes eight bytes and keeps the low ones. It
   counted as a use of all eight, and so of the home that lies behind the field. Now it counts as a use of the field (`find_places`).

Functions that are not decoded, of all functions and not only of those that run:

| what | functions | before | now |
|---|---|---|---|
| 29 bundled and 3 market carts | 7,237 | 7 (all in Cairnlight) | 0 |
| language tests, corpus of the back ends, examples | 4,566 | 28 | 0 |
| the programs of the review and of its generators | 13,660 | 289 | 0 |
| the last two with the tracing collector on (`use_gc_env`; neither the console nor Ember Window) | 18,226 | 887 | 639 |

On a small cart of the first kind a tick in the WebAssembly module took 3.1 ms before the rewrite, 5.3 after it, and takes 0.11 now.

What is left, by the decoder's own words (`interp_canonical_reason`):

- *A register with and without a home*, with the collector on: a function that loads a lambda from its slot. The general handler makes the slot itself the home of
  both words, and the second word is loaded once more by itself. No host that plays games does this.
- *A type that depends on the path, a read that a path reaches before any write, two homes for one register, a home for two widths, a narrow home that others write, a
  branch on a float, a pair in two places, a jump out of the function*: only random and damaged ThinIR, never the lowering's.
- *Too many registers read across blocks* (more than 2^26 for blocks times registers) and *the flow of registers does not settle*: a bound for hostile programs.

`console_run --interp-audit` and `backend_conf_runner --interp-audit` print how many functions are left and why. `console_cart_interp` wants none in any cart (with a small
cart of the first kind, `tools/perf/struct_arg.ember`), `backend_conf_corpus` none in the language tests (`--max-canonical 0`, with `imported/odd_homes.ember`).
Their controls switch the two repairs off (`BF_NoFetch`, `BF_WideLoad`): then such functions must be counted.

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
| `tools/perf/interp_same.sh`, `tools/perf/test_cart_interp.sh` | 32 carts, 900 ticks each: units, picture and sound of every tick against the old interpreter and against the machine code; the audit of every function | equal |
| `backend_conf_corpus` | 839 scripts of the language, 336 of them on interpreter, JIT and WebAssembly: results, traps with place and operands, units, globals | equal; the six known remarks about the JIT are the same as before |
| `diff_fuzz_*`, `tools/fuzz/gen_hot.py` | random programs on three back ends, with low limits for calls and units too; the second kind is inner loops over elements of arrays and lists with indexes in, at and far outside the bounds | 3,948 programs of the first kind and 2,496 of the second in the last run: no difference |
| `hostile_*` and further seeds | programs that try to break out: 4,571, interpreter against JIT | equal |
| `interp_bytecode` | random ThinIR, also what the lowering never makes, decoded against the general handlers; the audit of the decoded code with 17 spoilt functions as its control | 30,000 programs with registers that hold rubbish until they are written, 20,000 of them under the address and undefined-behaviour sanitizers: none differs; also as WebAssembly, as JavaScript and on ARM64 |
| `console_abi_test.cjs`, `cairnlight_test.cjs --hashes`, `scoreboards_test.cjs` and others of the web gate | both web modules against the pictures on record | pass |
| 40 ctests that run the interpreter or the console core (collector, traps, recursion, hostile programs, console with interpreter and JIT) | | 39 pass; `backend_conf_mutants` (faults of the WebAssembly emitter) was cut off on the full machine and is left to the CI |

| every budget and every depth of calls (after 2.1) | 237 programs that held a function which was not decoded before and 170 others, at every budget up to their whole cost: result, units, trap with place, operands and callers, globals, against the interpreter of before the rewrite | 3,705,402 runs of each, also with an epoch held: equal, but for the start bytes of a NaN in the globals of 13 programs, which the joined language repairs changed on purpose |

The controls: twelve deliberate faults of the decoder (`interp_bc::BcFault`: a value read after its place was written, a branch with the wrong sense, a length one
too large, a lost budget check, ...). Each must be seen by a hand-made function, and each that the language can show by the random programs too.

**What the tests found while it was built**, all repaired. The random ThinIR: two registers that share a home while both are alive; a register that is read as a
float and as a whole number; a branch on a float; a pair of registers whose neighbour is used alone. The language's own tests: the address of a field that
does not start at its aggregate; a slot that a catch block writes.

## 4. Numbers

Measured on a desktop that other work kept busy (load 25 to 50 on 16 threads), old and new one after the other. Natively: user cycles without loading, which the load
disturbs least (600 ticks, Cairnlight 300). In Node 22 on the built modules: the median tick once a game runs (`tools/perf/web_perf.cjs`
with `BACKEND=interp`), for WebAssembly the better of two runs.

| cart | natively, million cycles for 100 ticks | | WebAssembly, ms a tick | | JavaScript, ms a tick | |
|---|---|---|---|---|---|---|
| blaze_maze | 145.7 to 26.0 | 5.6x | 0.808 to 0.096 | 8.4x | 29.3 to 0.202 | 145.2x |
| cairnlight | 1324.3 to 492.0 | 2.7x | 4.42 to 2.85 | 1.5x | 203 to 97.1 | 2.1x |
| cinder_run | 304.5 to 45.5 | 6.7x | 0.894 to 0.149 | 6.0x | 27.2 to 0.489 | 55.6x |
| drift_rock | 148.5 to 45.0 | 3.3x | 0.156 to 0.044 | 3.5x | 4.32 to 0.688 | 6.3x |
| ember_brawl | 96.3 to 15.3 | 6.3x | 0.231 to 0.059 | 3.9x | 5.35 to 0.29 | 18.5x |
| ember_pinball | 156.0 to 31.0 | 5.0x | 0.416 to 0.067 | 6.2x | 11.5 to 0.243 | 47.3x |
| ember_pong | 62.8 to 15.5 | 4.1x | 0.166 to 0.033 | 5.0x | 4.15 to 0.116 | 35.8x |
| glasskey_hall | 58.3 to 23.7 | 2.5x | 0.151 to 0.061 | 2.5x | 3.42 to 0.216 | 15.8x |
| hello | 3.3 to 2.3 | 1.4x | 0.009 to 0.007 | 1.3x | 0.118 to 0.026 | 4.5x |
| homefire | 62.0 to 24.7 | 2.5x | 0.163 to 0.049 | 3.3x | 4.12 to 0.184 | 22.4x |
| iron_crater | 169.5 to 28.2 | 6.0x | 0.539 to 0.099 | 5.4x | 12.7 to 0.383 | 33.2x |
| kiln_stack | 215.3 to 56.7 | 3.8x | 0.462 to 0.136 | 3.4x | 9.49 to 0.653 | 14.5x |
| lantern_cross | 212.0 to 59.7 | 3.6x | 0.396 to 0.105 | 3.8x | 13.4 to 0.499 | 26.8x |
| lantern_wall | 129.8 to 24.3 | 5.3x | 0.577 to 0.076 | 7.6x | 14.9 to 0.263 | 56.8x |
| last_ember | 37.5 to 9.8 | 3.8x | 0.117 to 0.022 | 5.3x | 2.94 to 0.087 | 33.8x |
| launcher | 32.5 to 14.0 | 2.3x | 0.094 to 0.05 | 1.9x | 1.83 to 0.209 | 8.7x |
| mosskeep | 295.5 to 50.0 | 5.9x | 1.09 to 0.119 | 9.2x | 22 to 0.421 | 52.2x |
| prism_break | 149.7 to 45.2 | 3.3x | 0.241 to 0.071 | 3.4x | 7.65 to 0.396 | 19.3x |
| ridge_run | 475.8 to 57.0 | 8.3x | 0.887 to 0.153 | 5.8x | 37 to 0.625 | 59.2x |
| romis_castle | 102.2 to 26.3 | 3.9x | 0.243 to 0.079 | 3.1x | 6.28 to 0.347 | 18.1x |
| room_404 | 449.5 to 103.3 | 4.3x | 0.947 to 0.237 | 4.0x | 47.6 to 1 | 47.5x |
| spire_flight | 92.8 to 23.2 | 4.0x | 0.244 to 0.042 | 5.8x | 7.16 to 0.197 | 36.3x |
| steamworks | 271.3 to 35.3 | 7.7x | 0.656 to 0.098 | 6.7x | 19.6 to 0.463 | 42.4x |
| sunward | 105.7 to 25.7 | 4.1x | 0.349 to 0.054 | 6.5x | 14 to 0.205 | 68.5x |
| tidewatch | 168.3 to 20.8 | 8.1x | 0.438 to 0.043 | 10.2x | 13.8 to 0.181 | 76.3x |
| updraft | 87.3 to 21.8 | 4.0x | 0.225 to 0.038 | 5.9x | 6.57 to 0.162 | 40.5x |
| warmlings | 105.7 to 16.7 | 6.3x | 0.303 to 0.05 | 6.1x | 8.76 to 0.242 | 36.2x |
| wildfire_karts | 543.7 to 86.7 | 6.3x | 1.4 to 0.202 | 6.9x | 38.3 to 0.905 | 42.4x |
| wyrm_grid | 77.7 to 30.0 | 2.6x | 0.094 to 0.055 | 1.7x | 2.03 to 0.281 | 7.2x |
| **mean (geometric)** | | **4.3x** | | **4.4x** | | **26.6x** |

Small kernels natively, one tick: a loop over a global array 21.7 times, `f64` arithmetic 9.5, whole numbers with an `if` 4.9, a call of a small function 3.3 times.

What is left in a game that gained little is not the interpreter: in Cairnlight half of the time is the drawing of its block world, and `hello` runs 37 instructions a call.

What it costs:

| | before | now |
|---|---|---|
| `ember_console.js` (WebAssembly) | 4,871,191 bytes | 4,943,823 bytes |
| `ember_console_js.js` (JavaScript) | 8,589,498 bytes | 8,713,532 bytes |
| the loop in the JavaScript module | 135,449 characters | 21,578 |
| first tick of `ridge_run` in the JavaScript module (its functions are decoded then), once | 74 ms | 171 ms |
| decoding, natively | about 0.5 microseconds for an operation | 1 to 2 |
| V8's stack for the deepest recursion a game may have (256 calls), of 984 KB | 86 KB, in JavaScript 164 | 106 KB, in JavaScript 217 to 241 |

## 5. Open

- Not run with this change before it was joined: the tests of Ember Window (its runtime holds an `InterpEpoch` now; only its syntax was checked), the whole `ctest`, the web gate as a whole, Windows, macOS.
- The editor and the documents estimate 22 ns a unit for the interpreter in a browser (`kBrowserNsPerUnit`). Here the median cart now takes 1.8 ns where it took 8.2. The estimate errs on the
  safe side; it should be measured anew on a phone and a slow computer and then changed in all places together.
- The fallback was measured in Node only, not in an old browser or on a phone.
- Decoding costs two to four times what it did. It happens once for each function; a function of 100,000 operations (the largest the lowering takes is 131,072) takes 0.2 s natively at its first call.
- Loops with `<=`, elements of local arrays and arithmetic with globals have no instructions of their own, because the carts do not need them. `tools/perf/interp_stats.py` says when that changes.

## 6. The counts in full

Before, for each cart (900 ticks):

| cart | instructions | calls | instructions a call | blocks a call | registers a call |
|---|---|---|---|---|---|
| blaze_maze | 20,067,553 | 15,472 | 1297 | 20 | 87 |
| cairnlight | 95,052,419 | 1,466,005 | 65 | 10 | 44 |
| cinder_run | 35,328,315 | 346,931 | 102 | 8 | 49 |
| drift_rock | 14,881,742 | 108,954 | 137 | 19 | 134 |
| ember_brawl | 9,437,304 | 78,157 | 121 | 18 | 67 |
| ember_pinball | 15,936,708 | 71,251 | 224 | 38 | 176 |
| ember_pong | 5,807,903 | 42,013 | 138 | 21 | 80 |
| glasskey_hall | 5,195,940 | 85,974 | 60 | 9 | 36 |
| hello | 84,275 | 902 | 93 | 13 | 82 |
| homefire | 5,315,077 | 145,565 | 37 | 10 | 34 |
| iron_crater | 18,480,151 | 35,307 | 523 | 19 | 78 |
| kiln_stack | 16,179,123 | 130,139 | 124 | 137 | 398 |
| lantern_cross | 25,198,014 | 150,836 | 167 | 12 | 78 |
| lantern_wall | 16,859,262 | 74,619 | 226 | 13 | 48 |
| last_ember | 4,405,141 | 24,796 | 178 | 27 | 111 |
| launcher | 2,722,830 | 22,380 | 122 | 23 | 95 |
| mosskeep | 30,220,506 | 211,421 | 143 | 67 | 253 |
| prism_break | 13,046,059 | 130,555 | 100 | 22 | 66 |
| ridge_run | 49,951,420 | 622,025 | 80 | 24 | 107 |
| romis_castle | 9,411,866 | 99,274 | 95 | 10 | 38 |
| room_404 | 53,639,751 | 445,797 | 120 | 11 | 59 |
| spire_flight | 11,611,634 | 94,054 | 123 | 19 | 80 |
| steamworks | 31,619,817 | 369,388 | 86 | 10 | 42 |
| sunward | 11,528,521 | 102,198 | 113 | 7 | 28 |
| tidewatch | 21,063,177 | 130,060 | 162 | 52 | 168 |
| updraft | 10,002,651 | 60,240 | 166 | 10 | 43 |
| warmlings | 11,751,906 | 209,377 | 56 | 5 | 20 |
| wildfire_karts | 77,072,479 | 1,184,692 | 65 | 8 | 37 |
| wyrm_grid | 4,979,644 | 52,154 | 95 | 28 | 111 |

Before, the most frequent instructions, pairs and threes:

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
| JMP | 3.05 % | 4.2 % (ember_brawl) |
| Add | 2.93 % | 8.7 % (blaze_maze) |
| IndexAddr | 2.37 % | 4.6 % (last_ember) |
| LOAD_GLOBAL_INT | 2.08 % | 5.4 % (glasskey_hall) |
| CMP_BR_RR | 1.94 % | 6.4 % (hello) |
| BOUNDS_CHECK_RI | 1.61 % | 4.6 % (last_ember) |
| BUDGET_JMP | 1.56 % | 3.0 % (blaze_maze) |
| CMP_RR | 1.33 % | 4.7 % (prism_break) |
| CMP_RI | 1.20 % | 3.9 % (romis_castle) |
| BUDGET_CHECK | 0.95 % | 2.7 % (homefire) |
| CallScript | 0.88 % | 2.7 % (homefire) |
| Cast | 0.84 % | 2.7 % (blaze_maze) |
| Mul | 0.84 % | 2.3 % (wildfire_karts) |
| ADD_RR | 0.83 % | 3.8 % (room_404) |

| two in a row | share, mean of the carts | most |
|---|---|---|
| Cmp BR | 4.67 % | 8.4 % (ember_pinball) |
| ConstInt Cmp | 4.66 % | 8.4 % (ember_pinball) |
| DepthCheck CallNative | 3.92 % | 24.6 % (hello) |
| LOAD_FRAME_INT LOAD_FRAME_INT | 3.74 % | 12.9 % (room_404) |
| Cmp ConstInt | 3.73 % | 7.4 % (mosskeep) |
| BR LOAD_FRAME_INT | 3.12 % | 6.1 % (mosskeep) |
| STORE_FRAME_INT LOAD_FRAME_INT | 2.33 % | 5.4 % (ridge_run) |
| IndexAddr LoadFrame | 2.11 % | 4.0 % (ember_pinball) |
| CONST_INT_IMM32 CMP_BR_RR | 1.94 % | 6.4 % (hello) |
| LOAD_FRAME_INT LoadGlobal | 1.82 % | 7.4 % (blaze_maze) |
| Add STORE_FRAME_INT | 1.56 % | 3.5 % (lantern_wall) |
| LOAD_FRAME_INT ConstInt | 1.53 % | 4.2 % (blaze_maze) |
| BOUNDS_CHECK_RI IndexAddr | 1.53 % | 4.6 % (last_ember) |
| BUDGET_JMP LOAD_FRAME_INT | 1.47 % | 3.0 % (blaze_maze) |
| LoadGlobal Cmp | 1.45 % | 5.2 % (blaze_maze) |
| LOAD_FRAME_INT Cmp | 1.41 % | 3.4 % (tidewatch) |
| CONST_INT_IMM32 DepthCheck | 1.31 % | 17.2 % (hello) |
| LOAD_FRAME_INT BOUNDS_CHECK_RI | 1.28 % | 4.6 % (last_ember) |
| ConstInt Add | 1.17 % | 3.0 % (blaze_maze) |
| STORE_FRAME_INT BUDGET_JMP | 1.15 % | 3.0 % (blaze_maze) |
| LoadFrame LOAD_FRAME_INT | 1.12 % | 3.5 % (steamworks) |
| ConstInt JMP | 1.11 % | 2.2 % (ember_pinball) |
| CMP_RI CONST_INT_IMM32 | 1.07 % | 3.7 % (romis_castle) |
| BR ConstInt | 1.01 % | 2.5 % (ember_pinball) |

| three in a row | share, mean of the carts | most |
|---|---|---|
| ConstInt Cmp BR | 4.66 % | 8.4 % (ember_pinball) |
| Cmp ConstInt Cmp | 3.73 % | 7.4 % (mosskeep) |
| Cmp BR LOAD_FRAME_INT | 2.76 % | 5.9 % (mosskeep) |
| LoadGlobal Cmp ConstInt | 1.45 % | 5.2 % (blaze_maze) |
| BOUNDS_CHECK_RI IndexAddr LoadFrame | 1.39 % | 3.9 % (ember_pinball) |
| LOAD_FRAME_INT Cmp ConstInt | 1.39 % | 3.4 % (tidewatch) |
| CONST_INT_IMM32 DepthCheck CallNative | 1.29 % | 17.2 % (hello) |
| LOAD_FRAME_INT BOUNDS_CHECK_RI IndexAddr | 1.28 % | 4.6 % (last_ember) |
| LOAD_FRAME_INT LoadGlobal Cmp | 1.22 % | 5.1 % (blaze_maze) |
| STORE_FRAME_INT BUDGET_JMP LOAD_FRAME_INT | 1.15 % | 3.0 % (blaze_maze) |
| LOAD_FRAME_INT ConstInt Add | 1.15 % | 3.0 % (blaze_maze) |
| ConstInt Add STORE_FRAME_INT | 1.15 % | 3.0 % (blaze_maze) |
| Add STORE_FRAME_INT BUDGET_JMP | 1.13 % | 3.0 % (blaze_maze) |
| DepthCheck CallNative LOAD_FRAME_INT | 0.94 % | 2.9 % (iron_crater) |
| Cmp BR ConstInt | 0.94 % | 2.5 % (ember_pinball) |
| DepthCheck CallNative CONST_INT_IMM32 | 0.86 % | 17.1 % (hello) |
| BR LOAD_FRAME_INT ConstInt | 0.79 % | 2.2 % (spire_flight) |
| BR ConstInt JMP | 0.77 % | 2.2 % (ember_pinball) |
| CONST_INT_IMM32 CMP_RR BR | 0.77 % | 2.9 % (prism_break) |
| LOAD_FRAME_INT LOAD_FRAME_INT LOAD_FRAME_INT | 0.76 % | 4.5 % (room_404) |
| LoadFrame LOAD_FRAME_INT LOAD_FRAME_INT | 0.74 % | 3.0 % (steamworks) |
| DepthCheck CallNative JMP | 0.73 % | 2.4 % (room_404) |
| LOAD_FRAME_INT CMP_RI CONST_INT_IMM32 | 0.72 % | 3.1 % (romis_castle) |
| CMP_RI CONST_INT_IMM32 CMP_BR_RR | 0.70 % | 2.7 % (romis_castle) |

Now:

| cart | instructions | calls | instructions a call | blocks a call | registers a call |
|---|---|---|---|---|---|
| blaze_maze | 5,496,874 | 15,472 | 355 | 20 | 98 |
| cairnlight | 32,174,402 | 1,466,005 | 22 | 10 | 44 |
| cinder_run | 11,673,574 | 346,931 | 34 | 8 | 52 |
| drift_rock | 7,151,183 | 108,954 | 66 | 19 | 136 |
| ember_brawl | 3,044,312 | 78,157 | 39 | 18 | 69 |
| ember_pinball | 4,660,181 | 71,251 | 65 | 38 | 183 |
| ember_pong | 1,954,054 | 42,013 | 47 | 21 | 86 |
| glasskey_hall | 1,815,215 | 85,974 | 21 | 9 | 39 |
| hello | 32,940 | 902 | 37 | 13 | 96 |
| homefire | 1,769,701 | 145,565 | 12 | 10 | 36 |
| iron_crater | 5,420,005 | 35,307 | 154 | 19 | 85 |
| kiln_stack | 5,851,448 | 130,139 | 45 | 137 | 400 |
| lantern_cross | 10,385,450 | 150,836 | 69 | 12 | 82 |
| lantern_wall | 4,473,832 | 74,619 | 60 | 13 | 50 |
| last_ember | 1,443,332 | 24,796 | 58 | 27 | 119 |
| launcher | 895,441 | 22,380 | 40 | 23 | 106 |
| mosskeep | 8,728,954 | 211,421 | 41 | 67 | 273 |
| prism_break | 5,960,917 | 130,555 | 46 | 22 | 68 |
| ridge_run | 17,073,943 | 622,025 | 27 | 24 | 112 |
| romis_castle | 2,949,243 | 99,274 | 30 | 10 | 40 |
| room_404 | 20,751,991 | 445,797 | 47 | 11 | 63 |
| spire_flight | 3,573,306 | 94,054 | 38 | 19 | 84 |
| steamworks | 9,233,463 | 369,388 | 25 | 10 | 44 |
| sunward | 3,156,290 | 102,198 | 31 | 7 | 30 |
| tidewatch | 5,656,750 | 130,060 | 43 | 52 | 184 |
| updraft | 2,518,956 | 60,240 | 42 | 10 | 45 |
| warmlings | 3,949,123 | 209,377 | 19 | 5 | 21 |
| wildfire_karts | 29,150,887 | 1,184,692 | 25 | 8 | 37 |
| wyrm_grid | 2,273,526 | 52,154 | 44 | 28 | 114 |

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
| CALLS | 2.59 % | 8.2 % (homefire) |
| BNE | 2.49 % | 5.8 % (steamworks) |
| BLT | 2.49 % | 6.6 % (ember_pinball) |
| DIV | 2.46 % | 9.0 % (ridge_run) |
| MUL | 2.38 % | 8.3 % (wildfire_karts) |
| MADD | 2.34 % | 6.6 % (sunward) |
| BGEG | 2.07 % | 6.5 % (blaze_maze) |
| BNEG | 1.99 % | 7.6 % (sunward) |
| RET_INT | 1.75 % | 4.9 % (homefire) |
| MOD | 1.43 % | 5.7 % (iron_crater) |
| LDF32 | 1.42 % | 12.3 % (wyrm_grid) |
| FORLT | 1.21 % | 6.2 % (updraft) |
| AND | 1.18 % | 4.2 % (steamworks) |
| ELR | 1.11 % | 10.1 % (updraft) |
| ELRW | 1.10 % | 7.8 % (steamworks) |
| FMUL | 1.03 % | 9.9 % (drift_rock) |
| RET_VOID | 1.01 % | 3.3 % (homefire) |
| FORLTG | 0.95 % | 5.0 % (blaze_maze) |
| ELGW | 0.94 % | 9.8 % (blaze_maze) |
| SAR | 0.63 % | 4.1 % (cairnlight) |

| two in a row | share, mean of the carts | most |
|---|---|---|
| CALLN CALLN | 3.50 % | 35.6 % (hello) |
| ADD BUDGET | 2.67 % | 7.4 % (tidewatch) |
| ADD CALLN | 1.35 % | 4.7 % (sunward) |
| MOV MOV | 1.31 % | 5.1 % (kiln_stack) |
| BUDGET BGEG | 1.30 % | 5.7 % (blaze_maze) |
| CALLN ADD | 1.23 % | 5.0 % (room_404) |
| LDG LDG | 1.17 % | 5.2 % (blaze_maze) |
| LDG ADD | 1.15 % | 3.6 % (warmlings) |
| BGEG JMP | 1.15 % | 5.4 % (blaze_maze) |
| BLE ADD | 1.11 % | 5.3 % (tidewatch) |
| LDG MADD | 1.10 % | 5.6 % (sunward) |
| SUB CALLN | 1.08 % | 4.6 % (iron_crater) |
| LDG MUL | 0.96 % | 6.8 % (cinder_run) |
| BUDGET BLE | 0.96 % | 3.6 % (tidewatch) |
| LDG SUB | 0.91 % | 4.7 % (iron_crater) |
| CALLN BEQ | 0.87 % | 16.4 % (hello) |
| LDG DIV | 0.85 % | 2.8 % (ember_pinball) |
| ADD ADD | 0.84 % | 3.6 % (lantern_cross) |
| CALLN FORLT | 0.82 % | 3.6 % (ember_brawl) |
| DIV ADD | 0.82 % | 4.0 % (ridge_run) |
| BUDGET LDG | 0.74 % | 2.6 % (sunward) |
| JMP ELG | 0.68 % | 3.7 % (ember_pong) |
| BEQ CALLN | 0.65 % | 14.1 % (hello) |
| MUL DIV | 0.65 % | 4.6 % (ridge_run) |
| ELG BLE | 0.64 % | 3.9 % (ember_pong) |
| JMP ADD | 0.58 % | 4.9 % (blaze_maze) |
| LDF32 FMUL | 0.58 % | 5.1 % (drift_rock) |
| BLE JMP | 0.58 % | 3.4 % (updraft) |
| ADD ELRW | 0.54 % | 6.2 % (tidewatch) |
| STF32 LDF32 | 0.53 % | 4.8 % (wyrm_grid) |

| three in a row | share, mean of the carts | most |
|---|---|---|
| CALLN CALLN CALLN | 1.67 % | 24.6 % (hello) |
| ADD BUDGET BGEG | 1.22 % | 5.7 % (blaze_maze) |
| BUDGET BGEG JMP | 1.14 % | 5.4 % (blaze_maze) |
| BLE ADD BUDGET | 0.84 % | 3.0 % (ember_pong) |
| ADD BUDGET BLE | 0.83 % | 3.5 % (updraft) |
| MOV MOV MOV | 0.62 % | 2.7 % (kiln_stack) |
| CALLN BEQ CALLN | 0.58 % | 14.1 % (hello) |
| BGEG JMP ELG | 0.54 % | 3.6 % (ember_pong) |
| LDG LDG MADD | 0.54 % | 5.1 % (blaze_maze) |
| BUDGET BLE JMP | 0.49 % | 3.4 % (updraft) |
| BEQ CALLN BEQ | 0.43 % | 11.3 % (hello) |
| CALLN ADD BUDGET | 0.39 % | 3.2 % (room_404) |
| CALLN LIT CALLN | 0.38 % | 8.2 % (hello) |
| MUL DIV ADD | 0.36 % | 3.7 % (room_404) |
| ADD ADD CALLN | 0.36 % | 1.9 % (sunward) |
| CALLN CALLN LIT | 0.35 % | 8.2 % (hello) |
| ELG BLE ADD | 0.35 % | 3.0 % (ember_pong) |
| ADD CALLN ADD | 0.35 % | 1.9 % (lantern_cross) |
| LIT CALLN CALLN | 0.35 % | 8.2 % (hello) |
| CALLN ADD ADD | 0.34 % | 1.7 % (ember_brawl) |
| LDG SUB CALLN | 0.34 % | 4.5 % (iron_crater) |
| JMP ELG BLE | 0.33 % | 2.9 % (ember_pong) |
| LDG MUL LDG | 0.32 % | 2.0 % (lantern_wall) |
| BEQ ADD BUDGET | 0.30 % | 2.4 % (romis_castle) |
| CALLN CALLN ADD | 0.30 % | 2.0 % (room_404) |
| BGEG JMP ADD | 0.29 % | 4.9 % (blaze_maze) |
| JMP ADD ELRW | 0.28 % | 3.2 % (tidewatch) |
| ADD BUDGET BLT | 0.28 % | 3.8 % (tidewatch) |
| BNE ADD BUDGET | 0.27 % | 4.1 % (steamworks) |
| SUB CALLN CALLN | 0.26 % | 1.9 % (iron_crater) |
