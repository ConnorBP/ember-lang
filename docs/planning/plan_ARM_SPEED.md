# plan_ARM_SPEED: faster Ember Pocket on the ARM handhelds

**Status:** plan, 2026-12-23, changed the same day after its review. Built the same day on `feat/arm-speed` (section 10): steps 1, 3, 4, 5a, 6, the halo of step 2 and 5b without G4. Not merged. Open: the user's yes on the picture pairs (step 2), the battery run (M), G4, and section 4.3 before level 2 becomes the default. In the sections above, every number is from a prototype
or a bench program on the user's handheld unless it says otherwise.

**Since 2027-01-01 step 2 is closed another way:** the halo stays on the chip, in one dispatch on the driver it was measured on, in the seven passes elsewhere until a trial was asked for (`plan_DISPLAY.md`, section 19.2). On this chip the dispatch costs 0.6 to 0.9 ms a picture less than the halo on the processor, which remains as a switch (`EMBER_HALO=cpu`).

**Why:** the user, 2026-12-23: "I bet that the arm chips that these game consoles use have modern instructions for matrix multiplication and other such optimizations we can use", and after the first results: "Shaving off 1ms is HUGE! and a 5% win is not nothing. Are there any tradeoffs? Maybe we can make it an optional compiler flag?"

**Measured on:** Gaminja ANS13, Rockchip RK3326, four Cortex-A35 cores at a fixed 1.296 GHz, Mali-G31, old-glibc cross build with gcc 12.2, `-O3`. The two ArkOS handhelds have the same chip. A frame is 16.7 ms.

## 0. Short answer

- **The chip has no matrix instructions, and our games do no matrix maths.** Section 1.
- **There is still a lot to win.** One program with all the changes below used about half the processor time of today's in the games where the picture moves:

  | Processor time a frame, all threads, ms | Today | After steps 1 and 2 (plain C++) | With steps 1 to 5 | Saved in all |
  |---|---|---|---|---|
  | Ridge Run, in play | 11.4 | 7.3 | 5.8 | 5.6 |
  | Cinder Run | 11.8 | 7.6 | 6.2 | 5.6 |
  | Steamworks | 11.3 | 6.5 | 5.5 | 5.8 |
  | Romi's Castle | 11.7 | 7.1 | 5.5 | 6.2 |
  | The launcher | 9.0 | 4.8 | 4.2 | 4.8 |
  | Homefire | 6.7 | 4.3 | 3.6 | 3.1 |
  | Mosskeep, a still room | 6.1 | 4.2 | 2.8 | 3.3 |
  | Cairnlight, making its world | 5.2 | not run | 3.5 | 1.7 |

- **The largest part needs no NEON.** The glow of the screen look, worked out on the processor instead of in six tiny GPU passes, saves about 4 ms a frame in the moving games with the plain C++ we already have. NEON on top adds about 0.5.
- **Then** better machine code from our own generator (0.1 to 0.8 ms in play, 0.95 while Cairnlight makes its world), and faster sprites and screen checks (0.1 to 1.6 ms).
- **The first step is ten lines:** compare the picture with `memcmp` instead of byte by byte. 0.75 ms a frame in Mosskeep and in Romi's Castle.
- **Hand-written assembly is not what wins.** NEON through the compiler's intrinsics is as good to within 2 %. The wins come from work left out.
- **What it buys.** All games but Cairnlight hold 60 frames already, so this is headroom for heavy moments and less work for a hot chip. Battery and heat themselves were not measured; that comes before the large part of the generator work (section 7).
- **Trade-offs:** section 4.2. The generator gets a switch (`--jit-level`), so today's code stays one word away. It also runs code of strangers, so its safety checks come first (4.2, 4.3).

## 1. What the chip can and cannot do

Details and sources: the "chip" notes (section 9).

**Matrix instructions: no.** `/proc/cpuinfo` says `fp asimd evtstrm aes pmull sha1 sha2 crc32 cpuid` and nothing else.

| Instruction family | First cores with it | Handhelds with it | On ours |
|---|---|---|---|
| 8-bit dot product, half floats | Cortex-A55, A75, A76 | RK3566 (RG353, RG503), T618, T820, Snapdragon 865 | no |
| 8-bit matrix multiply (i8mm), bf16 | Cortex-A510, A710, X3 | Snapdragon 8 Gen 2 | no |
| SVE2, SME | Armv9 | none seen in use | no |

The cores are from gcc's table, the handhelds from web searches; none of those devices was measured. **They would not help our matrices either:** the first two rows work on 8 and 16 bit numbers, and the matrix instructions for ordinary floats round or add in another order than x64, so games would no longer give the same result everywhere.

Sources: the cores in gcc's `aarch64-cores.def` (https://raw.githubusercontent.com/gcc-mirror/gcc/releases/gcc-12/gcc/config/aarch64/aarch64-cores.def); RK3566 https://www.cnx-software.com/2022/04/28/rockchip-rk3566-soc-gets-into-150-anbernic-rg503-gaming-handheld-with-oled-display/ ; Snapdragon and T820 devices https://tech-insider.org/retroid-pocket-6-vs-odin-2-vs-rg556-2026/ ; the fused outer product of SME https://documentation-service.arm.com/documentation/ddi0602/2026-09 .

**What it does have** is 128-bit NEON, at half speed:

- One instruction starts per cycle (this list is measured). None of the pairs tried (361 in one part, 37 in another) started together.
- A 128-bit operation takes 2 cycles, a 64-bit one 1. So NEON is at most 2 times faster on floats, 4 times on 16-bit numbers, 8 times on bytes. Larger factors come from removing branches and table reads.
- Fused multiply-add is *slower* here for four floats (5 cycles against 4). Our rule "no fused arithmetic" costs nothing.
- A read that misses both caches costs about 240 cycles, as much as 120 NEON operations. The instruction cache is 32 KB; Ridge Run's regular code is 227 KB.

**A 4x4 matrix times a point**, cycles a point:

| Plain C++ `-O3` | NEON intrinsics | Scheduled assembly | The least possible |
|---|---|---|---|
| 18.5 to 18.9 | 18.0 | **17.6** | 17 |

Assembly saves 0.7 to 1 µs per 1,000 points. To gain 0.1 ms a frame, a game would have to move over 100,000 points in every frame.

## 2. Where the time goes today

Processor time for each 60 Hz frame in ms, all threads. Taken with `perf record`, shipped flags, sound on (the "where" notes).

| | Ridge Run | Mosskeep | Romi's Castle | Cinder Run | Homefire |
|---|---|---|---|---|---|
| Game code (JIT) | 0.58 | 0.66 | 0.26 | 0.72 | 0.29 |
| Drawing natives | 0.15 | 1.00 | 0.99 | 0.15 | 0.31 |
| "Did the picture change?" (`ScreenModel::draw`) | 0.51 | 0.93 | 0.83 | 0.75 | 0.57 |
| GL driver, main thread | 1.75 | 3.61 | 3.26 | 3.93 | 1.99 |
| GL driver, its own thread | 1.51 | 2.79 | 2.67 | 3.05 | 1.75 |
| Kernel, libc, SDL, rest (main thread) | 1.33 | 1.82 | 1.55 | 1.69 | 1.15 |
| Sound | 0.67 | 1.31 | 1.44 | 0.73 | 1.40 |
| **Together** | **6.5** | **12.1** | **11.0** | **11.0** | **7.5** |

- **The GL driver is over half of it.** The cause is the number of small passes: the driver takes 0.33 to 0.39 ms of processor time for any pass, however small (`plan_DISPLAY.md` 17.1). The glow of the soft look is six passes over pictures of 80x72 and 40x36. Leaving them out took Ridge Run in play from 11.2 to 6.2 ms.
- **These rows are partly quiet screens:** Ridge Run and Cinder Run stood on an idle screen, and Mosskeep's row holds some of the program's start. In play Ridge Run needs 11.4 ms. Section 3 uses new runs.
- **Cairnlight** is limited by the GPU, and its renderer is being replaced on `feat/cairnlight-fast`. Its processor renderer (`vox::draw`, 7.7 ms) is not planned here.
- **No shipped game uses a float.** All 20 are whole-number games. Floats occur in the showcase shader carts, which run on the GPU.

**Where the reports disagreed, and what holds**

| Question | Report A | Report B | Settled |
|---|---|---|---|
| How much faster are NEON sprites? | 8.3 times (half the pixels clear, at random) | 4.8 times (a quarter clear, against the engine's loop) | both are bench loops. In the whole program: 0.65 ms a frame in Mosskeep, 0.75 in the Castle |
| NEON for palette to colours | 4.5 times | 8 times | 8: the slower one was badly written, its author says |
| Fused operations in the shipped sound code | 12 | 21 | 17 in the program we ship (counted again in the binary); the number depends on the compiler run |
| When are the sound tables built (125 ms)? | when music starts | - | when the program starts, before the first tick (`pocket_sdl.cpp`, `AudioSynth`). No hitch in play |
| Can the core start two instructions at once? | "dual issue" (maker's words) | never seen | never seen. The firmware may have switched it off (a guess) |
| Can assembly or NEON help the GL cost? | "only fewer passes can" | - | fewer passes, done by plain C++ on the processor. NEON only makes that cheaper (3.2) |

## 3. Proposals, by kind

Gains are processor time a frame. Rules for all of them are in section 5.

"Work" is the size of the change, counted in the prototypes, without tests. **How the new runs were made.** One console program with every change behind a switch (section 9), shipped flags, sound on, scripted input, six seconds counted from the fourth second on, all threads (`perf stat`). Today's Ridge Run was measured in three separate runs: 11.27, 11.43 and 11.64 ms.
**How far to trust them:** most cells are one run of six seconds. Five repeated cells differ by 0 to 0.05 ms, but today's Ridge Run by 0.37. So a gain of 0.2 ms or less proves nothing (the sprites and checks in Ridge Run, 0.1; the generator in the launcher, 0.06, and in Romi's Castle, 0.14), and one below 0.4 needs more runs.

| Game | Today | + sprites and checks | + better generator | + halo on the processor, with NEON | Tick alone: today, then all |
|---|---|---|---|---|---|
| Ridge Run | 11.4 | 11.2 | 10.5 | **5.8** | 1.42, 0.67 |
| Cinder Run | 11.8 | | 10.6 | **6.2** | 1.22, 0.55 |
| Steamworks | 11.3 | | 10.0 | **5.5** | 0.88, 0.45 |
| Romi's Castle | 11.7 | | 10.0 | **5.5** | 1.28, 0.36 |
| Launcher | 9.0 | | | **4.2** | 0.24, 0.18 |
| Homefire | 6.7 | | 5.7 | **3.6** | 0.71, 0.38 |
| Mosskeep, a still room | 6.1 | 4.5 | 4.0 | **2.8** | 1.84, 0.73 |
| Cairnlight, making its world | 5.2 | | 3.7 | **3.5** | 2.52, 1.54 |

An empty cell was not run. "Tick" is the game's own part (JIT code and natives). The generator in these runs still had G7 (3.3), which is worth about 1 % of a tick. Cairnlight's last two cells also hold the faster block-view copy that section 6 declines (at most about 0.1 ms).

**Steps 1 and 2 alone** (runs after the review; today's generator, today's sprites, no NEON anywhere):

| ms a frame | Today | + `memcmp` (step 1) | + halo in plain C++ (step 2) | Saved by both |
|---|---|---|---|---|
| Ridge Run | 11.27, 11.43, 11.64 | 11.25 | **7.28** | 4.0 to 4.4 |
| Cinder Run | 11.83 | | **7.58** | 4.3 |
| Steamworks | 11.31 | | **6.53** | 4.8 |
| Romi's Castle | 11.66 | 10.89 | **7.06** | 4.6 |
| Launcher | 9.02 | 8.77 | **4.82** | 4.2 |
| Homefire | 6.68 | | **4.32** | 2.4 |
| Mosskeep, a still room | 6.07, 6.12 | 5.32 | **4.18** | 1.9 |

**What NEON adds to the halo.** The same program twice, once with the NEON look-up and once with its plain twin (both with the new blur loops, the faster sprites and checks):

| ms a frame | Plain twin | NEON | NEON saves |
|---|---|---|---|
| Ridge Run | 7.10 | 6.57 | 0.53 |
| Romi's Castle | 6.19 | 5.65 | 0.54 |
| Launcher | 4.85 | 4.27 | 0.58 |
| Cinder Run | 7.34 | 6.90 | 0.44 |
| Mosskeep, a still room | 3.37 | 3.25 | 0.12 |

An earlier pair in Ridge Run, `halo_cpu.hpp` against the new routine with NEON, gave 7.21 and 6.53: 0.68, of which about 0.15 come from the new routine's plain blur loops.
In QEMU, 31 games (21 shipped, 10 examples) gave the same picture hash, units, sound count and save word over 300 ticks with the sprite and generator changes as without. Screen check and halo are not in that test: they only read a game's picture.

### 3.1 Free ones: flags and layout

| | What | Gain | Work | Risk |
|---|---|---|---|---|
| **F1a** | **"Did the picture change?" with `memcmp` and `memcpy`** from the C library. The loop turns 180 to 260 times a second and compares 23,040 bytes (46,080 with a light plane) one by one each time | **0.75 ms a frame in Mosskeep, 0.77 in Romi's Castle**, 0.25 in the launcher; in Ridge Run in play lost in the noise (0 to 0.4). The check itself: 127 to 12 µs a plane (bench loop) | 10 lines in `display_core.cpp` | low |
| **F1b** | **No check at all in loop turns without a tick** | 0.25 ms a frame in Mosskeep (5.32 to 5.07, one run each) | 2 lines in `pocket_sdl.cpp`, 1 in `display_core.hpp` | low, but see below |
| **F2** | **"Does anything glow?" 16 pixels at a time** (`glows()`), only until P1 is in, which does this on the way | up to 0.18 ms a picture when nothing glows | 15 lines | low |
| **F3** | **Sound: no division in the phase wrap.** The phase is always under 1.5 turns, so "subtract one turn if it is over" gives the same number | 9 % of the synthesiser, 0.06 ms a frame in a dense piece of music | 1 line | low: the rendered file is the same byte for byte |
| **F4** | **Calm's flash limiter with a small table** of brightness values, same sum in the same order | **bench loop only:** 1,684 to 342 µs a call. No whole program was run with Calm on, so no gain a frame is claimed yet (rule 5) | 10 lines | low |
| **F5** | **`-ffp-contract=off` for `ember_pocket_native` and `pocket_audio_test`.** Our own rule, missing there: the ARM sound code holds fused operations today | no speed. Samples that differ from x64: 4,288 of 1.37 million become 625, by one last bit at most | 2 lines | low |

**F1b's rule** is "a picture is there, nothing is marked as changed, Calm is off, and no tick ran". In all runs a game was being played. Before it goes in, somebody has to list every place that changes the picture outside a tick (pause menu, change of game, the renderer branch's `mark_dirty`), with a test on a frozen menu.
**F3** holds for every note: `pocket_audio.hpp` keeps all frequencies between 20 and 20,000 Hz when they arrive, so none is negative, and the step is at most half a turn.
F5's rest of 625 is unexplained; the guess is the C library's `powf` and `sinf`. No game can hear its own sound, so scores are safe either way.

### 3.2 The halo, and the NEON routines

| | What | Gain | Work | Risk |
|---|---|---|---|---|
| **P1** | **The halo on the processor, in plain C++.** For a picture the processor made (every shipped game except shader worlds), work out cells and halo in memory, send two small textures, draw one pass. The code exists: `halo_cpu.hpp`, from `plan_DISPLAY.md` 17.5 | **4.0 ms in Ridge Run, 3.8 in Romi's Castle, 4.0 in the launcher, 1.1 in a still room of Mosskeep**, each against the same program with step 1. With step 1: 4.3 in Cinder Run, 4.8 in Steamworks, 2.4 in Homefire | medium: 130 lines that exist, the hook-in, and the choice between two ways | medium: a second way to make the same picture |
| **P1n** | **NEON on top of P1:** the colour look-up 16 pixels at a time (0.75 to 0.15 ms a picture in Ridge Run) | **0.44 to 0.58 ms** a frame in the moving games, 0.1 in a still room of Mosskeep | small once step 3 is there: 150 lines | low: compared with its plain twin byte by byte |
| **P1b** | The same in whole numbers, 8 at a time, light-plane look-ups included | 0.5 to 0.8 ms more (**a guess** from the cycle table) | medium: the same lines again | low, once P1 has its tests |
| **P2** | **Sprite rows** (`n_spr`): clear pixels, both flips, palette map, light plane, doubled sprites, and the exact pixel count for the budget | 0.65 ms in Mosskeep, 0.75 in the Castle; about 3 µs a 16x16 sprite | small: 120 lines | low: whole numbers |

**P1 and P1n together**, against the same program with sprites, checks and the better generator: 4.3 to 4.7 ms in the games whose picture changes every tick, 2.1 in Homefire and 1.2 in a still room of Mosskeep.
**Where the gain comes from:** seven of the eight passes go away, and with them the GL driver's work for each. That needs no NEON, so P1 does not wait for the NEON header.
**The best plain version is a mix:** the look-up of `halo_cpu.hpp` (0.53 to 0.56 ms a picture in Ridge Run, against 0.75 in the new routine's twin) and the new routine's blur loops, which the compiler vectorises (0.75 against 0.89 to 0.92; the file needs `-fno-math-errno`). Together about 1.3 ms a picture instead of 1.4; the mix itself was not run.
**Is the picture right?** On the PC (Mesa) `pocket_display_gl_test` passes, all 108 checks. Six of its seven halo scenes come closer to the reference than with today's GPU passes; **one gets worse:** `home_night_crisp_L100_s5`, mean error of the glowing pixels 0.171 to 0.205 of 255 (the limit is 0.75). The two routines give the same figures in all seven. Against each other, over 900 random pictures in the three looks: the cells are equal, and 40 of 20 million halo bytes differ, by 1. The new routine's NEON version and its own plain twin are equal byte for byte (400 random rounds in QEMU, one look). **Nobody has compared pictures on the handheld yet:** that is a gate for step 2.
The halo is worked out in ordinary floats. No game can see it, so the "same bits" rule does not depend on it; the twin test keeps both versions equal all the same.
The plan of the renderer team found that a halo in three GPU passes saves no GPU time; this one has none.
It cannot serve a picture that only exists on the GPU (Cairnlight's new renderer, shader carts): those keep the passes, so both ways stay in the code.

### 3.3 Better machine code from our own generator

The console's JIT writes the plainest code we have: every value goes through memory, and the code for errors stands in the middle of the fast path. Mean tick over 400 ticks, no screen, one core, ms. The levels are those of section 4; level 2 is without G7:

| Game | Level 0 (today) | Level 1 (options that exist) | Level 2 (all) |
|---|---|---|---|
| Ridge Run | 1.12 | 0.91 | **0.51** |
| Cinder Run | 0.96 | 0.69 | **0.41** |
| Steamworks | 0.70 | 0.54 | **0.35** |
| Ember Pinball | 0.64 | 0.49 | **0.31** |
| Cairnlight, making its world | 2.37 | 1.89 | **1.38** |
| Homefire | 0.57 | 0.51 | **0.43** |
| Mosskeep | 1.54 | 1.39 | **1.18** |
| Romi's Castle | 0.94 | 0.91 | **0.85** |

Results were equal at every level. The slow moments gain most: the 99th percentile of Steamworks falls from 2.06 to 0.82 ms. All 20 games added up, in the "codegen" run: 17.75 to 11.61 ms. Mosskeep and the Castle gain less because most of their tick is C++ (P2).

What each part is worth, as the loss when it alone is left out (Ridge Run / Voxel Island):

| | Change | Loss without it |
|---|---|---|
| **G0** | Switch on the six options the audio filters already use | (level 1 in the table above) |
| **G1** | Error code moved behind the function; shorter budget, depth and native-call checks | 24 % / 8 % |
| **G2** | Use a value where it is instead of storing and loading it; arguments straight into their registers | 17 % / 15 % |
| **G3** | Divide and modulo by a constant without the divide instruction (`x % 1024`: 18 to 7 cycles) | 10 % / 0 |
| **G4** | Constants made where they are used; `const` values as numbers | 7 % / 0 and 4 % / 1 % |
| **G5** | True/false and narrow numbers cleaned up in one instruction or none | 6 % / 5 % |
| **G6** | Array access by base and index | 5 % / 1 % together with G7 |
| **G7** | One register kept for the address of the globals | 1 % (0.506 against 0.510 ms): **left out**, see 6 |
| **G8** | Compare and branch as one; one-access stack slots (both in G0) | 4 % / 4 % and 3 % / 4 % |

Work: large, about 700 lines in the prototype, most of them in one file. Risk: medium to high, it is the part that can crash instead of drawing a wrong pixel.
**State of the proof** (QEMU): the language suite passes with the new emitter code on (1,725 of 1,725, without G7), 12 error cases give the same message, line and column as the interpreter, 11.3 million constant divisions are right. The new depth check differs from today's in one case: with a limit of 0 today's code always stops, the new one never does. The console never sets 0, other hosts may, so limits 0 and 1 join the error cases.
**A safety defect that blocks level 2:** `emit_arm64_test` fails in 2 checks (40c). The generator must refuse a function that reads outside its own stack frame. With G2, a load that makes no code any more skips that test. Today's code passes all of 40c; level 2 has to as well before anybody switches it on (4.2).
**Left after that:** a sine call takes 156 ns against 39 in compiled C, a byte-grid cell 90 against 17. Closing that needs a new register allocator (the one we have adds nothing on ARM) and inlining, which is ROADMAP GA-PERF-02, 03 and 08.

### 3.4 Matrices, batches of points, vector types: later, and only for a user

**M1, "transform these points".** One native that takes a slice of points and a matrix. For each point:

| | In Ember today | In Ember, better generator | Plain C++ native | NEON native |
|---|---|---|---|---|
| Floats, 4x4 | 688 ns | 255 | 81 | 27 |
| Whole numbers 16.16 | not measured | not measured | 61 | 21 |

- **Build it when** a game or the engine moves about 500 points or more in a tick; that is where it starts to save 0.1 ms over Ember code. Nothing does today: Ridge Run and Cinder Run project their roads with a few dozen divisions.
- **Where that would be:** a game with solid or wireframe 3D models drawn by the console instead of a shader (ships, a rotating title, a flight game), a particle system with thousands of sparks in space, or the block world if its creatures became models with corners. The display's own vertices are moved by the GPU.
- **How:** whole numbers first, because all shipped games use them. Intrinsics by default. The scheduled assembly (17.6 against 18.0 cycles) sits behind a build option, `EMBER_ARM_ASM=ON`, off by default: it is worth 2 %, and a second text to keep right. Plain twin always built, one test that compares all three.

**V1, small structs in registers.** `vec3` is a plain struct on the console, and `a + b` is a full call. One round of vector maths takes 342 ns, 224 with the better generator, 70 with structs in registers, 21 with inlining as well; compiled C takes 14. NEON adds nothing for `vec3`. This is the right road for vectors and helps every struct. Not now: no shipped game would gain.

**V2, `vec3` and `mat4` as language types with NEON behind them: no.** It touches the lowering, the serialiser, both generators, the WebAssembly writer, the interpreter and the shader translator, and gains 1.7 to 3 times only for `mat4` and batches, which M1 gives for a fraction of the work.

## 4. The switch for the generator

### 4.1 How it works

| Level | Name | What it writes |
|---|---|---|
| 0 | plain | today's code, byte for byte |
| 1 | tidy | G0: `forward`, `operands`, `cmp_branch`, `index`, `layout`, `frame_sp` |
| 2 | lean | level 1 and G1 to G6 |

- **In the code.** The six options live in `CodeGenCtx::audio` (`src/codegen.hpp`). The new ones join the same struct, one `bool` each, all off by default, so the filters can take them too. A new `set_codegen_level(CodeGenCtx&, int)` fills them. **`inline_samples` is never set by a level:** it trusts the context pointer, which is wrong for a script of somebody else.
- **For one module:** the fields of `CodeGenCtx` for programs that embed Ember, `ec_set_codegen_level(n)` for the console. It holds from the next load on, like `ec_set_backend`.
- **For a whole run:** `EMBER_JIT_LEVEL=0`, `1` or `2`, or a list of option names to hunt a fault, with the words `EMBER_AUDIO_JIT` uses already. On the command line `--jit-level N` in `ember_pocket_native`, `console_run` and `ember_cli`; it beats the variable. The filters keep `EMBER_AUDIO_JIT`.
- **The compiler flag:** the CMake option `EMBER_JIT_LEVEL_DEFAULT` sets what a build does when nobody says anything. It is 0, and 2 in the programs handed out for handhelds since the list in 4.3 is done (section 12).
- **To see it:** the `backend:` line and the `PERF` lines name the level (`jit-arm64 level 2`).
- **When a game crashes:** today a second crash puts a game on the interpreter (`jit_quarantine.txt`). With levels, the first crash means level 0 for that game and the second the interpreter. That costs a player far less.
- **x64** takes the same switch. Level 1 there means `cmp_branch` and `layout`, which is all its generator knows; level 2 adds the shared clean-up of G4.

### 4.2 Trade-offs, honestly

| Trade-off | How bad | What we do |
|---|---|---|
| **Loading takes longer** | 20 to 130 ms more in the first prototype | solved in the second prototype: the time went into hash tables and into moving 232-byte instructions about. With plain arrays the generator takes 10 to 12 % **less** time than today. Ridge Run: 265 ms today, 347 in the first prototype, 236 now; Mosskeep 287, 356, 252; Homefire 487, 578, 439; Cairnlight 587, 726, 524 |
| **More code to look after** | about 700 lines in a file of 4,900, and rules that reach across instructions ("nobody reads this place again") | one change per commit, each behind its own option; the generator refuses a function instead of guessing |
| **Two generators drift apart** | x64 stays as it is, so ARM has tricks x64 lacks | they already differ. What a game sees is pinned by the interpreter: both are compared with it, not with each other. The clean-up of G4 works on the shared form and serves both |
| **Harder to debug** | a value may never reach its place on the stack, and error code stands far from its line | debug at level 0. Line and column of an error stay right (tested) |
| **The depth count around natives** | today each native call counts as one level of depth. The short form leaves that out, which is only right while **no native calls back into the game** | true for every console native, not for every host. So it is an option of its own that only the console sets, with a comment, and a check in `run_slot` that stops the test run if a native ever comes back in |
| **One test after a native instead of two** | right only because raising an error from a native also empties the budget (`src/context.hpp`) | a comment at both places; the lint `pending_trap_writers` already guards who may raise one |
| **Every test twice** | the emulated ARM job is too slow already (86 minutes) | both levels in all parity tests; full length on the real ARM machine (`macos-arm64`), 300 ticks for level 0 in QEMU |

**Safety for strangers' games: level 2 runs them too.** Only games with a community record from the market, or with a record that cannot be read, go to the interpreter (`choose_backend` in `console/native/pocket_backend.cpp`). A file named on the command line, and any game somebody copied into the scripts folder, have no such record and run on the JIT. So:

- Every bounds, budget, depth and divide check stays at every level.
- The skipped stack-place check of G2 (3.3) is a safety defect, not a failing test to tidy up. Level 2 stays out of every build we hand out until it is mended.
- A hostile game is part of the tests (4.3, point 3).
- Sending games without a record to the interpreter would be safer still, but would make everybody's own games slow. That is not planned here.

### 4.3 When level 2 becomes the default

1. All games equal to the interpreter over 1,800 ticks at levels 0, 1 and 2 (`tools/perf/cart_cmp.sh`), in QEMU, on a Mac and on the handheld.
2. The language suite, `emit_arm64_test`, `backend_conf` and `console_headless_jit` green at both levels.
3. **Hostile games at level 2 stop cleanly**, with the same message, line and column as on the interpreter, and the program goes on. New, one small game each: reads and writes one past both ends and at extreme indexes (arrays, slices, fields), endless loops and natives over the budget, recursion without end with small and very large frames, depth limits 0 and 1, functions whose frame is at the size limit. And made-up functions given straight to the generator, with stack places outside the frame, for every instruction that names one: it must refuse all of them (`emit_arm64_test` 40c).
4. The random-program comparison (still open as stage 4 of `plan_CONSOLE_JIT.md`) runs a night at level 2 without a difference.
5. Loading is not slower than today on the handheld, in any game (the prototype is faster).
6. The user has played a week of normal use on it.

**State on 2027-01-02: section 12.**

### 4.4 And on x64?

Measured on this PC (Ryzen 7 7700X, best of 7, a busy machine). A tick takes 0.03 to 0.25 ms there:

| | Ridge Run | Cinder Run | Mosskeep | Steamworks | Cairnlight |
|---|---|---|---|---|---|
| Today, ms | 0.056 | 0.050 | 0.093 | 0.039 | 0.246 |
| Compare and branch, no useless jumps | 0.056 | 0.046 | 0.087 | 0.039 | 0.224 |
| and the shared clean-up (G4) | 0.051 | 0.042 | 0.090 | 0.034 | 0.234 |

- **Take what is free:** level 1 (two options that exist) and G4, which works on the shared form. Code gets 12 to 15 % smaller.
- **Worth it later, for the filters:** error code out of the way (G1) and direct operands (G2), as GA-PERF-02 says. A PC game gains nothing a player could notice.
- **Not worth it:** division by constants, short constants, narrow loads. A large core hides them.

## 5. Rules for every step

1. **Games stay equal, bit for bit, on every platform.** No fused arithmetic, no estimates, no other order of additions in anything a game can see. Budget units come from the shared form and may not move.
2. **Every NEON routine has a plain C++ twin** in the same header, used on every other target, and one test that compares both on random and nasty input: lengths 0 to 40, every alignment, both flips, all-clear and all-solid rows, full-range bytes, guard bytes on both sides. The halo test takes every look and every strength (the prototype's has one look). Routines with floats also get NaN, infinities, denormals and -0. The test runs under QEMU in CI and once on the handheld.
3. **Build every file with NEON with `-ffp-contract=off`.** gcc fuses intrinsics too. The cross-build job checks our own object files of the console core, the display and the sound code: no `fmla`, `fmls`, `fmadd`, `fmsub`. Not the finished program: the C library in it holds some.
4. **Intrinsics, not assembly text,** unless a measurement on the device says more than 5 %.
5. **A step is done when its gain shows in the whole program on the handheld,** in ms a frame, not in a bench loop. Three runs each way; a gain counts when it is larger than the spread of the runs.
6. **No reads or writes outside the row.** Untrusted games choose sizes and positions.
7. **No game may see the bits of a NaN.** Compilers and platforms make different ones (2,893 of 80,000 results in one matrix test). As far as we know nothing shows them today; it has to stay so when M1 or anything else with floats is built.

## 6. Decided against

| Idea | Why |
|---|---|
| Assembly text for the kernels we need now | 2 % better than intrinsics, on work we do not have |
| G7, a register kept for the globals | 1 %, and every way into the code (start, threads, callbacks) must set it; 4 checks fail today for that reason |
| The register allocator we have, on ARM | nothing on top (0.535 against 0.523 ms) and slower loading |
| All optimiser passes for games | 0.85 ms instead of 0.99 at level 1 in Ridge Run, but it loads in 2.35 s instead of 0.27 |
| Faster GL calls by a ring of textures | no change (11.12 against 11.16 ms) |
| NEON for rectangles, circles and `cls` | they are `memset` already |
| NEON with a light plane that changes from pixel to pixel | reads through a table one by one; nothing to gain (259 to 216 µs) |
| NEON for the world's hash and light spreading | each step needs the one before |
| The block-view copy (128 to 10 µs) and the flat picture's palette (181 to 22 µs) | only on paths the handheld no longer uses once `feat/cairnlight-fast` is in; the routines are written if that changes |
| CRC-32 with the chip's instruction (17 times faster) | saves only: at most 0.9 ms once for a 128 KB world, off the game's thread |
| Mixing eight voices with NEON | the time is in reading the wave tables voice by voice, not in the adding |
| Sound tables laid side by side | 4 % alone, nothing on top of F3, and 2.4 MB more memory |
| `-mcpu=cortex-a35` tuning, more cores for copies | within 2 %; four cores copy only 1.4 times what one does |
| Game light or world updates a tick later on another core | a game would see it |

## 7. Build order

In the order in which players get them. The first version of this plan had the generator as step 1. The user asked for it first, and it still **starts on the first day**, with its own person: it shares no file with steps 1 to 4. But it is the largest and riskiest part and its proof takes longest, so nothing else waits for it.

| Step | What | Files | Needs | Size |
|---|---|---|---|---|
| **1** | **The picture check with `memcmp`** (F1a) | `console/display/display_core.cpp` | **nothing, start now.** `feat/cairnlight-fast` does not change this file, and the C library brings the fast code | 10 lines |
| **2** | **The halo on the processor in plain C++** (P1), then F1b and F4 | new `console/display/halo_cpu.hpp` (from `tools/look_proof`), `display_gl.*`, `display_core.*`, `console/native/pocket_sdl.cpp`, `pocket_display*_test.cpp` | `feat/cairnlight-fast` merged: it changes `display_gl.cpp`, `display_core.hpp` and `pocket_sdl.cpp`. **Not** step 3 | medium |
| **3** | The shared header with rows and twins, its test, the "no fused operation" check, F5 | new `console/kern/kern.hpp`, `console/tests/kern_test.cpp`, `CMakeLists.txt`, `.github/workflows/ci.yml` | nothing, start now | small, **do it right at the start**: step 4 includes it |
| **4** | NEON: sprite rows (P2), then the halo's routines (P1n), then P1b if it is still worth it | `console/core/console_device.cpp`; `console/display/halo_cpu.hpp` | 3 and the same merge; P1n also 2 | small |
| **5a** | The generator's switch and level 1 (G0): 0.03 to 0.5 ms a tick at once | `src/codegen.hpp`, `console/core/console_jit.cpp`, `console_runtime.cpp`, `ember_console.hpp` (the renderer branch adds lines there too), `console/tools/console_run.cpp`, `console/native/pocket_host.cpp`, `pocket_backend.*`, `pocket_jit_guard.*`, `pocket_perf.hpp` (prints `backend=`), `examples/ember_cli.cpp` | nothing, start now | medium |
| **M** | **Battery and heat:** two hours of the same game with today's build, two with the prototype, battery level before and after | none: both programs exist (the prototype with our own games only, because of the open check in 4.2) | the user's handheld for an afternoon: ask | no code |
| **5b** | G1, G5, G3, G6, then G2 with its stack-place check, and G4, one commit each | `src/thin_emit_arm64.cpp`, `src/arm64_emitter.hpp`, `console_jit.cpp`, `tests/emit_arm64_test.cpp` | 5a, same person; better after M | large |
| **6** | Sound: F3 | `console/native/pocket_audio.hpp` | nothing, start now | one line |
| **7** | Level 2 becomes the default (4.3), measured again on the handheld and both ArkOS devices | `CMakeLists.txt`, docs | 5b | small, then a week of play |
| **8** | Later, on demand: M1, V1, the new register allocator | - | a game that needs it | - |

- **Why M comes before 5b:** all games but Cairnlight already hold 60 frames, so a longer battery and a cooler chip are the gains a player would notice. If the measurement shows none, the 700 lines of step 5b can wait for a game that needs them.
- **F2** (the glow check with NEON) is built only if the renderer's merge takes long; step 2 makes it useless.
- **`CMakeLists.txt`** is edited by step 3 for everybody (targets, flags, tests); the others only add their own source line.
- **Steps 4 (sprites) and 5 change files the web page is built from:** one person rebuilds both web modules and `console/web_module_inputs.txt` after each merge. The web build uses the plain twins, and its own SIMD step (ROADMAP, "the faster web runtime", step 5) can use the same row functions.
- **After step 4:** a sprite costs far less than before, so the item "Drawing natives charge far less than they cost" (`TODO.md`) has to measure again. No charge changes here.

**The tests of each step, and when it is done**

| Step | Equality | Fallback | Done when |
|---|---|---|---|
| 1 | the pictures drawn, and the turns in which one is drawn, are the same as with the old loop: random frames, one changed byte at the first and last place, light plane on, off and switched | none needed: the same answer | Mosskeep and Romi's Castle need about 0.75 ms less a frame on the handheld |
| 2 | `pocket_display_gl_test` with its limits unchanged (at most 4 of 255), run with the passes and with the processor's halo; F4: the same double; F1b: a frozen menu still redraws after every change | the GPU passes stay for shader pictures, so an option `EMBER_HALO=gpu` costs nothing | Ridge Run, Cinder Run, Steamworks, the Castle and the launcher save about 4 ms a frame on the handheld, **and the look gate below is passed** |
| 3 | the check finds a fused operation put in on purpose | - | all of it runs in CI |
| 4 | twin against NEON; `golden.txt` hashes and units of all games; the look gate again for P1n if any byte changes | the twin (`EMBER_KERN_PLAIN=ON` builds it on ARM as well) | the Castle saves about 0.7 ms a tick, the halo about 0.5 ms a frame in the moving games |
| 5a, 5b | `cart_cmp.sh`, language suite, `emit_arm64_test`, error cases (message, line, column; depth limits 0 and 1), hostile games, all at levels 0 and 2 | `--jit-level 0`; after a crash by itself | 5a: level 0 is byte for byte today's code. 5b: Ridge Run's tick about 0.51 ms, loading not slower, no check of `emit_arm64_test` fails |
| 6 | the rendered probe file byte for byte, `pocket_audio` | none needed: one code path | the synthesiser needs about 9 % less |

**The look gate for step 2.** The PC test cannot stand in for the handheld: Mali works out the passes with its own rounding, and one of seven scenes got worse on the PC. So, on the ANS13:

1. The 102 scenes of `tools/look_proof` and the seven halo scenes of the PC test drawn both ways, `EMBER_HALO=gpu` and the processor, in the looks Crisp, Soft and Warm glow, read back and compared: glowing pixels at most 4 of 255 apart, mean at most 0.75. The PC test allows as much between each way and its reference picture. If Mali's own rounding alone breaks that, compare both ways with the reference instead.
2. The user sees at least six pairs side by side on the handheld itself, the `home_night` Crisp pair and one moving game among them, and says yes.
3. If a scene fails, the passes stay the default until it is mended.

## 8. Open questions

1. **How much battery and heat does it save?** Not measured. The runs were short and cool (45 to 61 °C), and nobody measured an hour of play. That is M in section 7.
2. **The sound thread: about a quarter of what is left.** With everything on it takes 1.53 of Ridge Run's 5.76 ms, and 1.2 to 1.65 in the games with music. Our own sound code is only 0.5 to 0.6 of that. In the launcher, which plays almost nothing, the thread still takes 0.62 ms, and in the profile of Ember Pinball 0.67 with 0.02 of our code. The program opens the sound device with 512 samples, so the thread wakes about 94 times a second. Whether the sound system's conversion layer or the waking costs this is a guess; a `perf` run on that thread would show it.
3. **The rest of the main thread.** With everything on, the launcher's main thread takes 3.07 ms a frame, of which 0.18 are the tick and 1.54 the drawing. Where the other 1.3 go is not known. The loop turns 230 times a second for 60 pictures, so sleeping until the next tick is the first thing to try.
4. **GPU time without the six passes.** On the handheld the halo costs the GPU 1.7 to 3 ms as well (`plan_GPU_SHADERS.md` 7.2, 7.3); the prototype's frame times were not taken apart.
5. **Why does nothing pair on this core?** The switch for it can be read only by the kernel. If the firmware turned it off, turning it on could be worth more than several steps here. Needs a small kernel module; ask first.
6. **The ArkOS devices** have the same chip but another system and driver version. Repeat steps 2 and 5 there.
7. **The 625 sound samples** that still differ between ARM and x64 after F5.

Questions 2 and 3 are cheap to look at and could be worth more than the generator in quiet games. They need a profile, not a plan: whoever builds step 1 takes it on the way.

## 9. Where the numbers come from

On the build machine, outside the repository:

- Notes, in `work_logs/arm/`: `where.md` (profile), `chip.md` (instructions, with the address of every document), `codegen.md`, `cpp_loops.md`.
- Raw data and programs, in `romi_work/arm_speed/`: `where`, `chip`, `codegen` (the first generator patches), `cpp_loops` (`kern.hpp` with ten routines and twins, `test_kern.cpp`) and `plan`.
- `plan/src` is the one program with everything. `EMBER_KERN` adds up: 1 check with `memcmp`, 2 no check without a tick, 4 sprites, 8 glow, 16 block view, 32 halo on the processor, 64 no halo, 128 texture ring, 512 (with 32) the plain halo of `halo_cpu.hpp`. `EMBER_EXP` and `EMBER_XP` are the generator's words. The halo is `console/display/halo_fast.hpp`, the generator with plain arrays `src/thin_emit_arm64.cpp`. Runs: `plan/run1` to `run4`; tables by `python3 tab.py runN/results/01`.
- `plan2` (after the review): `gl_0.txt`, `gl_32.txt`, `gl_544.txt`, the display test on the PC with the passes, the new routine and `halo_cpu.hpp`; `cmp/cmp.cpp`, the two routines against each other. `run5`: the prototype with `EMBER_KERN` 1, 3 and 545 (`memcmp`, no check without a tick, `memcmp` with the plain halo). `run6`: `native_neon` against `native_plain`, one program with the NEON of the halo on and off. Tables as above.
- No public optimisation guide for the Cortex-A35 was found, so every cycle number is our own measurement.

## 10. What was built (2026-12-23, branch `feat/arm-speed`)

Three parts were built side by side from the same commit and joined: kern (steps 1, 3, 4 sprites, 6, questions 2 and 3), halo (step 2, F1b, F4, the halo's NEON routines) and the generator (5a, 5b). Level 0 of the generator is today's machine code byte for byte (golden file, `jit_level_test`). The default level stays 0.

**Measured on the ANS13 with the finished program** (processor time of all threads per frame in ms, perf stat over 6 s from the 3rd second, median of three runs in alternating order; "Before" is `feat/cairnlight-fast`, the tree the three parts started from, "Level 2" one run with `EMBER_JIT_LEVEL=2`; every second of every run held 60 to 61 ticks, `slow=0`; an earlier set of runs on the tree before the last merge had one Ridge Run second with 23 ticks, cause not found):

| Game | Before | After (level 0) | After, level 2 | Tick ms before, level 0, level 2 |
|---|---|---|---|---|
| Ridge Run, in play | 15.00 | 10.21 | 9.69 | 1.46, 1.45, 0.83 |
| Cinder Run | 15.81 | 10.85 | 10.40 | 1.24, 1.22, 0.69 |
| Steamworks | 11.20 | 5.83 | 5.55 | 0.84, 0.84, 0.60 |
| Romi's Castle | 11.74 | 5.52 | 5.43 | 1.36, 0.50, 0.39 |
| Mosskeep | 6.22 | 3.08 | 2.72 | 1.93, 1.15, 0.84 |
| Homefire | 6.74 | 3.68 | 3.59 | 0.78, 0.59, 0.46 |
| Launcher | 8.97 | 4.23 | 4.20 | 0.24, 0.23, 0.20 |
| Cairnlight (making its world) | 15.04 | 14.82 | 13.75 | 2.85, 2.83, 2.01 |
| Prism Break (shader) | 13.71 | 13.36 | 13.17 | 1.12, 1.11, 0.91 |
| Wyrm Grid (shader) | 13.51 | 13.20 | 13.15 | 0.93, 0.93, 0.82 |

- **Ridge Run and Cinder Run cost 4 ms more than in the first set of runs, in the "before" build as well** (11.5 and 11.7 before; 6.3 and 6.7 after, on the tree before the last merge). The sound thread of Ridge Run went from 1.4 to 5.5 ms a frame with master's new Ridge Run music (`console/carts/ridge_run/audio.ember`, the music filters); it is not from these parts, and it is the largest cost left in those two games. To look at: the cost of the filters on the handheld.
- Cairnlight and the two shader carts are not slower. They are limited by the GPU, so the processor time hardly moves; only the tick shortens at level 2.
- Loading is not slower: the time from start to the third second of play is within 2 % in every game (Ridge Run 5694 and 5594 ms, Cairnlight 10299 and 10219 ms, which includes making its world).
- Chip temperature at the end of a run was 42 to 58 degrees in all runs of both builds; that is a spot value, not a heat measurement. Battery and heat were not measured (M, below).
- The tick time at level 0 is the same as before except where the sprite rows help (the Castle, Mosskeep, Homefire); the rest of the saving is the halo, the picture check, the sleep and the idle-frame skip. The "after" numbers rest on the processor halo being the default, which still waits for the user's yes (step 2).
- Per part, measured by its own part: F1a 0.8 (Mosskeep) and 0.5 (Castle) ms; the halo on the processor 4.5 ms in Ridge Run, of which NEON 0.44; sprites 0.76 and 0.82 ms (Mosskeep, Castle); F4 0.38 ms with Calm on; F3 7.9 % of the synthesiser; sleeping to the deadline 0.07 to 0.22 ms.

**Checks that ran on the joined tree** (with `feat/cairnlight-fast` and master merged in): the whole ctest of a native x64 build with the console on, except the two scripts that need a real device (542 of 544 pass: `pocket_shader_e2e` fails on its `vox_smoke` scene, the same on `feat/cairnlight-fast` without these parts, and `fp_host`, a timing test, failed once under load and passes alone). The web gate in its four parts (part 3 was killed twice by something outside it and passes on its own run). Under QEMU (Cortex-A35): `emit_arm64_test`, the language suite (1745 of 1745) and `cart_cmp` (all 26 carts MATCH, 300 ticks, none falls back) at levels 0, 1 and 2; `jit_level_test`; `kern_test` (46266 checks); `halo_cpu_test`; `pocket_shell_test`; and the console headless test's JIT run, whose only failure is the wall-clock check "6000-global type-change swap" that `test_qemu_oldglibc.sh` pins as a known limit of emulation. `test_qemu_oldglibc.sh` itself passes (steps 1 to 5). `tools/check_no_fma.sh` finds 0 fused instructions in 29 own objects of the handheld build. `backend_conf` has the three new generator test programs on its wasm allowlists, and `jit_level_test`'s golden file was recorded again for the carts master added (Cairnlight's machine code is unchanged by its new source). `pocket_jit_guard_test` has 3 failures under QEMU (the running-owner marker checks); the generator part found the same 3 on the build before the parts, and it was not run on the handheld.

**Not done:** G4 (constants at their use; const globals as numbers); level 2 on x64 beyond level 1; skipping the depth count around natives (it would change the result at depth limit 0); P1b; the user's yes on the pairs; M (battery and heat: both programs and a start script are ready, outside the repository); the ArkOS devices; section 4.3 items 1 (1,800 ticks on a Mac and the handheld), 4, 5 on every game, 6. The look gate's part 2 (the pairs) is built and waits for the user. Level 2 is therefore not the default.

## 11. Round two (2026-12-24, branches `feat/arm2-generator` and `feat/arm2-console`, joined)

Two parts, built side by side and joined without conflicts on `feat/arm2-generator`: the generator (five new words of level 2) and the console (`shade_compact`, music voice blocks, the joined pass for a rectangle, the automatic overlap of tick and picture). Level 0 is still today's machine code byte for byte. The default level stays 0.

**The five new words of level 2** (ARM64 only; x64 and wasm unchanged; each has its own test in `emit_arm64_test`): `nodepth` (no depth count where the call graph shows nothing reaches the limit), `regs` (a value used only inside its block lives in a spare register, its slot is not written but still checked), `consts` (a constant is made where it is used, no slot), `boolbr` (a compare that only the block's branch tests becomes cmp + b.cond, NaN rules kept), `mathops` (`sqrt`, `abs`, `floor`, `min`, `max` of ext_math as one or two instructions).

**Checked on the join** (arm64 under QEMU unless noted): all 27 carts equal to the interpreter, 300 ticks, at level 2 and level 0, none falls back; the fixed hostile set (21 programs, modes i, 0, 2) 0 differences; 400 new hostile programs with 40 extra locals per function 0 differences; the same with frames at the 32 KB limit (287 valid) 0 differences; three directed programs (named bools, float constants as arguments, narrow types, 8 arguments) 0 differences, also on x64; a 26,000-function call chain loads and traps the same at interpreter, level 0 and level 2; `emit_arm64_test` and `pocket_audio_test` pass; host ctest 530 of 530. Review of the emitter found no wrong code. One thing to do: the float-constant filter of `consts` looks at readers only, not at call arguments; every marshalling path was checked and none holds x9 across the load, so it is safe today.

**Measured on the ANS13, one run** (Cairnlight in dense reeds, 12 s warm-up, 5 s counted, chip at 76 to 77 degrees):

| Program | Turns a second | Tick, ms |
|---|---|---|
| Before both branches, old level 2 | 54.2 | 2.13 |
| Joined, old level 2 words, overlap off | 55.0, 55.8 | 1.73, 1.74 |
| Joined, new level 2 words, overlap off | 56.0, 57.0 | 1.49, 1.46 |
| Joined, new words, automatic overlap | 60.0 | 1.57 |

- The overlap is what a player feels: the reeds go from about 55 to 60 turns a second; the switch fired by itself.
- The new generator words are real but small: 0.27 ms off the tick, about one turn a second. `shade_compact` is confirmed: 2.13 to 1.73 ms.
- The generator agent's per-item table of the handheld does not hold as a table: it spans three runs and the same build differs by 0.035 ms between them. Games that already hold 60 frames gain headroom, not something felt.
- Not measured by the review: the joined rectangle pass and the music blocks (one handheld run each by the console agent), filters on the handheld.

**Loading got slower** (one run, whole process, median of 4 to 5 starts, ms):

| Game | Level 0 | Old level 2 words | New level 2 |
|---|---|---|---|
| Ridge Run | 1228 | 1224 | 1260 |
| Cinder Run | 880 | 893 | 936 |
| Mosskeep | 1556 | 1620 | 1642 |
| Homefire | 1996 | 2036 | 2118 |
| Steamworks | 1984 | 2031 | 2114 |
| Cairnlight reeds | 4230 | 4279 | 4570 |

Which of the five words costs it is not measured (a guess: the hash tables of `regs` and `consts` built for every block).

**Level 2 is not the default.** Section 4.3 point 5 is not met (30 to 340 ms slower loading). With the new words none of these has run: the language suite under QEMU, 1,800 ticks of every game, a night of random programs, a Mac, all 26 games on the handheld; the owner's week of play has only seen the old words. The overlap switch (trips under 59.3 turns a second, never switches off within a game) was never measured on the two ArkOS handhelds; a panel slower than 59.3 Hz would switch it on for every game.

## 12. Level 2 becomes the default on handhelds (2027-01-02, branch `feat/level-two`)

The list of 4.3, point by point. "Handheld" is the ANS13 (Cortex-A35), in eleven bench visits (two of them measured nothing through a mistake in the script and were repeated); "QEMU" is `qemu-aarch64 -cpu cortex-a35`.

| Point | Result |
|---|---|
| 1. Games, 1,800 ticks | **Holds.** All 29 bundled games and the three market games equal to the interpreter at levels 0, 1 and 2 on x64 and under QEMU; the 29 at levels 0 and 2 on the handheld and on a real Mac (CI run 53238318163, step "Games"). 191 other programs (the console's and the editor's examples, the music and shader test programs) equal at all levels under QEMU with fewer ticks. |
| 2. The suites at both levels | **Holds.** The language suite at level 2 on arm64: 1,632 of 1,632; at levels 0, 1 and 2 on x64 the same. `emit_arm64_test` at 0, 1 and 2; the console's large test (`console_headless`, 21,905 checks), the indirect calls, the stack limit and the loading tests at level 2 on arm64. |
| 3. Hostile games | **Holds.** In the real program on the handheld: eight games that trap, at level 2, with the interpreter's message, line and column; the program stays open and ends cleanly. 3,300 random nasty programs on the handheld, no difference. Made-up functions with places outside the frame: refused at every level, for every operation (`emit_places`). |
| 4. A night of random programs | **Holds.** `run_night.sh` had run its eight hours on 2026-12-25 and 26 (1,422,600 programs natively, 124,800 on arm64). Again on today's state, on arm64 under QEMU, in pieces of 17 minutes (about six hours of machine time): 102,000 programs of `gen_hostile.py` at levels 0 and 2, and 1,206 of `tools/fuzz` at 0, 1 and 2, among them 282 with large structs; and every bundled game but the menu on seven random input scripts (2,400 to 6,000 ticks) at level 2. No difference |
| 5. Loading | **Holds.** On the handheld, every game loaded eight times at each level in turn, middle values: all 29 together 9,417 ms at level 0 and 9,144 at level 2. The largest plus of a single game is 2.6 % (5 ms), and its fastest load is the same at both. The generator itself takes the same time. |
| 6. A week of play | **Holds.** The owner's ANS13 has run at level 2 since 2026-12-23, without a fault. |

**What the work found.**
- **The skipped stack-place check of G2** (4.2) was mended on 2026-12-23 (18d69a26) and is held by `emit_arm64_test` 40c2 to 40c5. The rest of point 3, made-up functions for EVERY instruction that names a place, is
  `tests/emit_places_test.cpp` now: a table of every operation, every field of it that names a place, and every way its result is used that a level treats in its own way, for the ARM64 and the x64 generator; and a reader of the ARM64
  machine code that knows nothing of the table. Each of the checks left out on purpose is found. A new operation does not compile until somebody has said which places it names.
- **Where no random program had been.** None ever made a struct above about 200 bytes. Now the fuzzers make large ones, with fields on both sides of every limit of an instruction's offset (`tools/fuzz/gen_far.py` on every back end,
  `gen_hostile.py --only far` with the console's lists and maps), and four fixed programs go beyond the other limits of a short form: far globals, more than 4,095 functions, large frames, long branches
  (`tests/hostile/gen_limits.py`). What they showed is repaired. They run on every push and for longer every night.

**What a player can do, what the program does by itself:** `docs/LINUX_HANDHELD.md`, "The machine code of the games".

**Speed on the handheld** (`console_run`, mean ms a tick over 1,800 ticks of scripted play, level 0 and level 2): Ridge Run 1.28, 0.57; Cinder Run 1.04, 0.46; Wildfire Karts 1.35, 0.60; Steamworks 0.78, 0.39; Mosskeep 0.92, 0.57; Room 404
1.75, 1.09; Cairnlight 12.9, 11.6 (it gains least; why was not looked at). None is slower. Heat: 61 to 63 degrees after two minutes of Ridge Run at either level, no difference to be seen.

**Not done:** x64 and the other builds keep level 0 (4.4: a PC game gains nothing a player could notice). The two ArkOS handhelds have the same chip but were not measured.
