# Ember Window: plan

A second host for games written in Ember, next to Ember Pocket: a canvas of any size, the whole keyboard and the mouse, and rules in
fixed steps, so that a recorded run can be played again on a server without a screen and gives the same result to the last bit. The
first user is a browser game whose runs are checked on a server.

**The rule above all others:** the result of a run depends on the engine build, the game's source, the seed and the recorded input of
each step, and on nothing else. Window size, pixel ratio, frame rate and the time of day never reach the core.

- **Status:** planned; the contract files are written and checked. Date and base: 2026-12-31, on `6349c6db`.
- **Contract:** `window/core/ember_window.hpp` (C interface, every number, log, draw list, state hash), `window/web/ember_window_const.mjs`,
  `window/web/ember_window.d.ts` and `ember_window_host.d.ts`, `window/tests/contract/` (a second implementation of the log and the hash
  in JavaScript, a small game, 2 good logs, 46 bad ones). Where this plan and the header differ, the header is right.

## 1. What was tried before this was written

A prototype of the core (lexer to interpreter, natives, typed hash, drawing with restore) was built with the project file that is
now in `window/`, natively and as WebAssembly, and run in Node 22 and in workerd (`wrangler dev`, local mode, no login).

| Question | Result |
|---|---|
| Can it be built without touching `src/`, `console/` or the root `CMakeLists.txt`? | Yes. `window/CMakeLists.txt` is a project of its own that takes the root in with `add_subdirectory`. Full WebAssembly build: 22 s. The two hashes of `console/web_module_inputs.txt` are what they were. |
| Does the module need Emscripten's JavaScript? | No. Linked as a standalone module it asks for 6 functions (memory-growth notice, 2 for the environment, 3 for writing), which a loader written by hand hands in. No `fetch`, `eval`, `window`, `require` anywhere. 1.75 MB, 554 KB compressed. |
| Do C++ exceptions work in workerd? | Yes: the repository's setting (`-fwasm-exceptions`, the older encoding). Compile errors, traps, an endless loop, a thrown value, recursion to the limit: the same answers as in Node. |
| Two equal runs, same hash? | Not with the raw globals block: a growable list keeps an address there. With the typed hash of the contract: yes, in Node, in workerd, and equal to the JavaScript twin, which shares no code with the core. |
| Is restoring the globals block enough after `@on_draw`? | No. `xs[0] = 1` on a growable list survives it. With the lists' memory put back too, the hash is the twin's; without that, it differs (kept as a control). |
| How big is a log? | 3 minutes, mouse always moving: 32 to 53 KB; with keys, clicks and wheel 40 to 61 KB. |
| How long is a step? | Section 7. The target of 0.1 ms is missed on the interpreter: 0.17 to 0.29 ms. |
| Hostile sources (15 kinds: 50,000 brackets, 20,000 nested `if`, a sum of 200,000, ...) | All refused or trapped with a message in Node and workerd, memory at most 74 MB. |
| Is a build repeatable? | Two folders of different depth gave the same file, byte for byte; no path of the build machine is in it. |

## 2. The ten points

### 2.1 The console stays as it is

`tools/console_inputs_hash.sh` covers `src/`, `extensions/`, `console/core/`, `CMakeLists.txt` and two scripts. **None of them is
changed**; the check must pass with the same two lines, and the console's tests with the same goldens. How each thing gets by:

- *Annotations.* `sema` warns about names it does not know. The host takes `@on_step` and `@on_draw` out of the parsed program before
  `sema` and remembers the functions; it checks the signature itself with `host_signature_ok` (`src/lifecycle.hpp`). An annotation close
  to one of its own (`@on_stp`) is an error with a hint (`suggest_nearest`). `@on_tick`, `@on_reload`, `@shader`, `@land`, `@far`, `@wake`
  are refused with a sentence that says what Ember Window has instead.
- *Constants* (`KEY_A`, ...). A second small source of `const` lines is parsed and its declarations are put in front of the game's;
  only names the game's text uses and does not declare itself.
- *Eight whole numbers for a native* already work in the interpreter, also in WebAssembly (tried). Version 1 needs at most four.
- *The font and the music sequencer* (`console_font.inc`, `console_music.inc`) are included a second time in a file of the window core,
  with the sequencer's `g_dev` defined as "the run's own sound state". Tried: two runs, one with a tune, one silent, no mixing.

### 2.2 What a run owns

`EwRun` owns the program, the lowered functions, the globals block, the list store and its quota, both random streams, the input, the
results, the log, the diagnostics, the draw list, the sprites and the sound state. A call gets a fresh `context_t`. The window core has
**one** static variable, the pointer to the run that is being called, set and cleared by a scope object.

What is static below it was listed from the symbols of the linked program, not by reading (all in `src/`):

| Where | What | Why it is safe |
|---|---|---|
| `thin_interp.cpp:205` | the interpreter's memory for frames | handed back by destructors, also on a trap; zeroed before use |
| `thin_interp.cpp:346-349` | copies of literals of the running call; place of the last trap | set by the outermost call and cleared by its scope; read right after the call |
| `store_context.hpp:60, 99` | context the list natives charge; a noted failure | a scope object; the core clears the note before every call |
| `list_store.cpp:177-179, 779` | register of all stores by address | entered and left by the store's constructor and destructor |
| `store_context.cpp:40, 64` | quota of the process, total | a run has its own quota (16 MiB); the total is only counted |
| `codegen.cpp:6897` | `g_globals_for_codegen` | set only while compiling, cleared by a scope object |
| `sema.cpp:74, 590`, `typed_containers.hpp:174`, `lifecycle.hpp:108` | depth counters, a switch | balanced by scope objects |
| `thin_ir.cpp:319`, `context.hpp:456`, `trap_detail_intern.hpp:14` | texts of `assert` and traps | grow by one entry for each different text; only compared, never state |
| `sema.cpp:36, 9424`, `lexer.cpp:48, 75`, `types.cpp:139-144`, `codegen.cpp:5876`, `thin_lower.cpp:1714` | tables | constant after the first use |
| `thin_lower.cpp:44-46`, `safety.cpp:74-91, 223, 270`, `load_timing.hpp:36`, `trap_locs.cpp:39-44`, `thin_interp.cpp:378` | test switches, counters, limits of the process, locks | never written by a game |

A trap or a spent budget is a C++ exception that the interpreter's entry catches; every object above is put right on the way. One thing
is not: when the *engine of JavaScript* stops the module (its own stack is full, an `unreachable`), no destructor runs. That must never
be reachable: the call depth is at most 1,024, and 2,123 levels were reached with half the stack. If it happens all the same, the
JavaScript side marks the instance dead, makes a new one from the same `WebAssembly.Module`, and the calls on runs of the old one throw
`crash`. `--stack-first` makes a full stack such a stop, never a silently changed variable.

### 2.3 `@on_draw` cannot change the result

What can a script write that outlives a call? Only the globals block and the memory of growable lists and maps. This was checked
from both ends: the interpreter's addresses come from the frame, the block, a literal's copy (dropped when the call ends) or the list
store; and `sema` keeps views, literals, lambdas and handles of natives out of globals (probed). `new` and `yield` are refused at
load, as on the console.

1. Before `@on_draw` the block is copied, and of every list and map the keys, values and letters (`ListStore::view`); afterwards both are
   written back, also after a trap. The cost follows the size of the state; a game without `@on_draw` pays nothing.
2. The natives that change a list's length, order or index (`push`, `insert`, `pop`, `remove`, `set_len`, `reserve`, map `put`, `remove`,
   `set_text`) are wrapped: in `@on_draw` they trap before they touch the store. Reading ones pass.
3. `rnd` draws from the stream of the phase.
4. Every native looks at the phase **when it runs**. A helper called from both sides, a function handle or a lambda is no way around it.
5. The draw call has its own budget, never written into the log. A trap in it is **not** a trap of the run: the picture is empty, the
   page is told, the run goes on. Otherwise the window's size could end a run that the server finds valid.

`try`/`catch` does not catch traps (probed), so a script cannot swallow them.

### 2.4 The state hash

The bytes are written down in the header ("the state hash"); `window/tests/contract/reference.mjs` is the second implementation. By
type, never by memory: no addresses, no bytes between fields or in the unused part of an enum with payload; one pattern for every NaN; lists
and maps by content in their own order. FNV-1a 64, given as `ew1:` and 16 digits. It is there to find differences, not to keep secrets:
the server never believes a hash, it plays the run.

- **NaN.** WebAssembly leaves sign and payload open, and `f64_bits` would let a game see them (natively `0/0` gives `fff8...`). Ember Window
  replaces `f64_bits` and `f32_bits` by versions that give one pattern.
- The last input record is part of the state, because `keyp` compares with it. Music, voice and trace are not: nothing a game can read
  depends on them.
- For the core: a slice global at the top level keeps its first word *relative* to the block, one inside a struct or array an address
  (`src/globals.hpp`, rule K2).

### 2.5 The log

Bytes, reasons and the order of the checks are in the header. In short: a head of 96 bytes (version, steps, body length, seed, the three
limits that can change a result, engine hash, SHA-256 of the source), then one record a step with only what changed; the mouse as a
difference in one to three bytes each way; equal steps as a count.

- **One way to write a run.** Everything a reader accepts it would write again byte for byte; that is also the strongest test for it.
- **Two passes.** The first reads the whole body and allocates nothing: no number of the file sizes anything. Only then is the game
  compiled. A hostile log costs one walk over at most `limits.logBytes` bytes.
- **The body must fit the head twice:** its length in bytes and the number of steps.
- A replay compares seed and source with the caller's, not only with the head.
- `ok` is true only when `finish()` was reached and the log ends there. A run that was broken off gives its numbers with reason
  `NOT_FINISHED`, so a server that looks at `ok` alone never takes half a run.
- The step that trapped is in the log: a crash can be played again.

### 2.6 The module and its loader

`window/CMakeLists.txt` has the link line that was tried. Memory starts at 16 MiB and grows to at most 96 (a Worker has 128); the stack
is 4 MiB. The only code is `ember_window.mjs`, written by hand:

- `createEngine({ module })` takes a `WebAssembly.Module` and makes a `WebAssembly.Instance`; no `fetch`, no compiling, no DOM name, nothing
  at import time. The 6 imports are pinned by a test; an unknown one is an error with its name.
- A view of memory is made anew when the buffer has changed (growth). Nothing of the engine's memory is given out for longer than the
  types say.
- Many runs in one instance, one after another or side by side; `destroy()` frees them.
- **Build hash:** the file holds a marker and 32 bytes `0xEE`; the build puts the SHA-256 of the file in their place (tried). So the hash names
  exactly these bytes, and a log says which build recorded it.

### 2.7 Speed: see section 7.

### 2.8 The draw list

32-bit words, one self-contained command after another; layout in the header. The core works `unit`, `camera` and `zoom` in, so the
renderer keeps no state but the clip. Every setting starts afresh with each picture. At most 1 MiB; what does not fit is dropped and
counted, never a trap. Without `ew_draw` nothing of it runs or allocates: a replay has no pictures. Text is a command with its letters;
the renderer draws the console's 3 x 5 font from 15 bits a letter, sharp at any size.

### 2.9 The browser host: section 5.

### 2.10 Numbers that stay

Keys are the USB HID usage numbers (a published table that names places, not letters), modifiers moved to 112 to 118. Buttons in the order of
`MouseEvent.buttons`. Statuses, reasons, draw operations, limits, 16 result slots: in the header; `const_test.mjs` compares the JavaScript.
Released numbers never change; new ones go to the end.

## 3. What a game can call

The table `EW_NATIVE_LIST` in the header is complete (names, parameters, phases). What it does not say:

- **Refused values trap** when they would otherwise hide a mistake in the rules: `view` outside 16 to 4096 or called twice, a sprite that cannot
  be read, an id outside 0 to 255, `result` with a slot outside 0 to 15 or a value beyond 2^53 - 1, `finish` below 0 or beyond 2^31 - 1.
  The first `finish` of a step counts. An unknown key or button is simply not held. Values for sound and drawing are clamped.
- **Input:** `mouse_x()`, `mouse_y()` in 1/8 units from the middle, y down. `keyp`, `mousep`: held now, not on the step before; `keyr`, `mouser`
  the other way round. There is no input in `@entry`: it traps there.
- **Sprites:** `sprite("rows", id)` as on the console (0-f and `.`), up to 256 x 256; `palette_set(i, 0xRRGGBBAA)` in `@entry` changes the
  sixteen colours. `image("name", id)` names a picture of the page. The core never sees its pixels or its size and tells the game nothing
  about it, so a server needs no pictures.
- **Drawing:** colours are `0xRRGGBBAA`. `unit(8)` makes all places and sizes eighths, the mouse's own measure, for smooth movement with
  `alpha()`. `spr(id, x, y, flags)` puts the **middle** of the sprite at x, y, because `turn` (4096 to a full circle) and `scale` (256 is 1) go
  around it. `camera` is the point in the middle of the view; `zoom` 256 is 1. `pen` is the thickness of lines and outlines.
- **Text:** `cursor`, `textsize`, `text`, `num`, `numz` as on the console, the size in units per font pixel (no upper limit of 4); `textw`.
- **Sound** as on the console, but every function returns nothing, and `music_pos` is left out: its answer would be state that a replay
  would have to work out. A tune that cannot be read is a line in the diagnostics, not an answer to the game.
- **Not there:** `seed`, `frame` (it is `step`), `save`, `load`, the block world, shaders, market, scores, the depth buffer.
- **Work:** one unit an instruction; a draw command 4, a text its length / 4 more, a sprite or tune its length / 8, the same whether
  sound and drawing are attached or not.
- A function of the game with the name of a native replaces it, so natives added later break no game. What `@entry` returns is ignored.

## 4. JavaScript

`ember_window.d.ts`. `start` throws `EmberWindowError` with `diagnostics` when the source does not compile or `@entry` traps; `step` never throws
because of the game and gives the status; `replay` never throws because of the log or the game. A whole number for the seed,
0 to 2^32 - 1. Results are plain numbers.

```js
import { createEngine } from './ember_window.mjs';
import wasm from './ember_window.wasm';              // on Workers; elsewhere: await WebAssembly.compile(bytes)
const engine = await createEngine({ module: wasm });
const r = engine.replay({ source, seed, limits, log });
if (r.ok) save(r.results[0]);
```

## 5. The browser host

`mountHost(canvas, run, options)` in `ember_window_host.mjs`. The arithmetic is in functions without a DOM (`viewBox`, `toLogical`, `planFrame`), so
Node can test it.

- **View.** Fit: scale = min(W / w, H / h) in CSS pixels, the rest is border. Expand: the same scale, the view grows to the whole canvas. The
  canvas has W x pixel ratio by H x pixel ratio pixels (`devicePixelContentBox` where there is one). The mouse is worked out in CSS pixels,
  so the pixel ratio cannot change a recorded number.
- **Drawing.** WebGL2, one instanced quad a command. Rectangles, outlines, discs, rings, lines and letters are worked out in the
  fragment shader, sprites come from a texture array with one layer each (at most 256, the least every WebGL2 has). Pixel art: the
  sampling place is moved to the middle of the texel except for one screen pixel at the seam, so it is sharp and even at any scale.
  A lost context is made again from the run's sprites.
- **Keys.** Listeners on the canvas only, so they work only while it has the focus. Held keys and "pressed since the last step" are kept
  apart: a tap shorter than a step counts for one step, in the first step of a frame. A key pressed while Ctrl, Alt or
  Meta is held is neither given to the game nor kept from the browser (letting go always counts); Tab, function keys and Meta never are. Kept from the browser, without modifiers: arrows,
  Space, Page Up and Down, Home, End, Backspace, `/` and `'` (quick search), and the wheel and the context menu over the canvas.
- **Focus lost, tab hidden, pointer cancelled, Meta released** (macOS sends no key-up under Meta): everything is let go.
- **Mouse.** The button press gives the focus and captures the pointer, so a drag that leaves the canvas ends properly. The wheel adds up
  to whole notches (100 pixels, 3 lines or 1 page are one) and goes into the first step of a frame.
- **Loop.** `planFrame(carry, elapsed)`: at most 5 steps a frame, more time than that is dropped (the game slows down, no step is left out);
  a frame within 0.2 ms of one step counts as one, so that 60 Hz screens do not beat. `alpha` is the part of a step left over.
  Hidden: no steps, `onHidden(true)`; back again: the clock starts afresh.
- **Sound.** `web/console/audio.js` unchanged: a build script writes a module that gives the file its own `window` object and exports
  `EP.Audio`. The records are the console's. Created on the first key or click. Filter lines of a tune need `filterModules`; without it the
  lane plays the fallback sound that the player already has.

## 6. The specification, point by point

| Nr | Demand | Answer |
|---|---|---|
| R1 | result depends on build, source, seed, input only | 2.3, 2.4; test T2 |
| R2 | reuse frontend, ThinIR, interpreter; new files; new target | `window/`, a project of its own (2.1) |
| R3 | console unchanged | nothing it is built from is touched (2.1); T8 |
| R4 | left out of the first version | typed text, gamepad, touch gestures, network, 3D, saves, hot reload: left out |
| R5 | `@entry`, `@on_step`, `@on_draw` | 2.1; one of each at most; `@on_step` is required |
| R6 | globals changed in `@on_draw` are restored | the block **and** the lists' memory (2.3) |
| R7 | separate `rnd` stream; input, `finish`, `result` trap in drawing; draw functions trap in the step | phases in `EW_NATIVE_LIST`, asked at run time |
| R8 | `alpha()` 0 to 255 | yes |
| R9 | a replay never draws | `ew_replay` has no way to |
| R10 | `view(w, h, mode)`, `view_w`, `view_h`, middle is (0, 0) | yes; without a call 640 x 360 fit. A server that wants fit only looks at its own game: the source is its own |
| R11 | sharp at any pixel ratio; a resize changes only the picture | 5 |
| R12 | the input record | `EwInput`, 24 bytes, the fields and ranges as asked |
| R13 | window to logical before recording | 5; the core checks the range and refuses the rest |
| R14 | short taps, focus loss | 5; T5 |
| R15 | fixed key table | 2.10 |
| R16 | the eleven input functions | yes |
| R17 | no default actions only while focused; shortcuts left alone | 5 |
| R18 | draw commands, WebGL2, no renderer needed | 2.8 |
| R19 | clear, rectangles, line, circles, sprite, text, number, camera, zoom, clip, alpha colours, flip, scale, turn, tint | 3, header |
| R20 | native arguments: keep 4 or raise, say which | the interpreter takes 8 whole numbers today; version 1 keeps to 4 and sets the rest by state calls |
| R21 | sprites from text and pictures by name, up to 256 x 256 | 3; a picture may be given when the host is mounted, because the core never needs it |
| R22 | draw state starts afresh | every picture |
| R23 | sound from the step, no effect on state, dropped in a replay | 3 |
| R24 | 16 slots, `finish`, `step`; a trap is never a finish | statuses in the header |
| R25 | the core owns the log | 2.5 |
| R26 | build, source, seed, steps in the head | and the three limits that matter |
| R27 | every reason of refusal | 20 numbers |
| R28 | limits by the caller, the same on both sides | checked: other limits are refused by name |
| R29 | state hash after any step | 2.4 |
| R30 | under 256 KB for 3 minutes | 61 KB at most in the trials |
| R31 | no clock, the seed is the only chance | there is no such native |
| R32 | floats: the same file on both sides | and one pattern for NaN |
| R33 | runs do not touch each other; a handle | 2.2 |
| R34 | `.wasm` without games, `.mjs`, host apart, build hash, types | 2.6; `build_window_web/dist/` |
| R35 | the JavaScript surface | 4, with names as suggested |
| R36 | at most 5 steps a frame, slow down, stop when hidden | 5 |
| R37 | 0.1 ms a step, report the real number | missed: section 7 |
| R38 | the sample | package C |
| R39 | tests 1 to 8 | T1 to T8 in section 8 |

## 7. Speed

Best of blocks of 200 steps (Node) or 1,000 (workerd), on a desktop shared with other work (load 9 to 17 on 16 threads), so read the
numbers as upper bounds. No drawing. "200 movers": each moves and turns at the edge. "Game": 120 walkers that turn to the player, 80 shots, hits
through a grid, one shot fired a step.

| | 200 movers (19,510 units) | game (46,977 units) |
|---|---|---|
| interpreter, native | 0.169 ms | 0.264 ms |
| interpreter, Node 22 | 0.171 ms | 0.266 ms |
| interpreter, workerd | 0.186 ms | 0.291 ms |
| with the 12 optimisation passes of `ext_opt` (+370 KB) | 0.167 ms | 0.224 ms |
| with array elements in the interpreter's bytecode (trial, about 60 lines in `src/`) | 0.143 to 0.166 ms | 0.215 ms |
| other compiler settings for the interpreter | no gain | no gain |
| **the same games compiled to WebAssembly by the console's backend** | **0.0019 ms** | **0.0035 ms** |

Three minutes of the game are about 2.9 s in Node and 3.1 s in workerd, plus 45 ms for the first compile (under 1 ms after that). **The target is missed by a factor of
1.7 to 2.9.** WebAssembly is not the reason (native is no faster); it is the price of an interpreter.

- **Not in version 1:** the passes (20 % for a fifth more download and a second place where a fault could sit).
- **Worth doing apart from this, for the console too:** array elements in the bytecode. It changes `src/`, so it goes through the usual
  rebuild of the console's modules.
- **The way to the target:** a game compiled ahead of time to its own `.wasm`, loaded as a second static module. The emitter is
  in the engine already and can place everything at addresses a host chooses (`WasmEmitOptions`: imported memory, `embed_data`).
  Version 1 keeps the door open and builds nothing: the state hash knows no addresses, units and traps are the same on every backend, the
  module exports its memory and function table, and the log has a bit for it (`kLogFlagCompiled`, refused today).
  Estimate for later: a fixed area in the module for one compiled run per instance, a tool of about 100 lines, a loader of about the size
  of `console_wasm.cpp`, and the tests over again on both backends. Games that recurse stay on the interpreter, as on the console.

A server should set `workStep` for its game: the default of 1,000,000 units allows 5 to 9 ms a step; the game above used 47,000.

## 8. Tests that must exist

Every test has a control: the fault it looks for is put in once and must be found.

| Nr | Test | Where | Control |
|---|---|---|---|
| T1 | same log, same results and hash in Node, workerd and Chromium, same `.wasm`; the vectors too | B, C | one byte of the seed changed: another hash |
| T2 | recorded input through the real host at 320 x 240, 1920 x 1080, 3440 x 1440, ratios 1, 1.5, 2, at 30, 60, 144 Hz, and without drawing | C | a run whose draw puts nothing back (a test switch) differs |
| T3 | globals, list elements, `rnd` in `@on_draw`; every native in every wrong phase, called directly, through a helper and a function handle | A | the phase check off; the list copy off |
| T4 | mouse at corners, middle and border for several sizes, both modes | C | half a pixel moved |
| T5 | tap shorter than a step; focus loss lets go of everything | C | without the "pressed since" set the tap is lost |
| T6 | the 46 bad logs; random byte changes and random bytes: a reason or a result, no crash, no hang, and what is accepted is written again byte for byte | A, B | a reader without the check for two repeats fails the last part |
| T7 | run after run, after a trap in the step, in `@entry`, in drawing, after a compile error, after the memory limit; two runs in turns: all as in a fresh instance | A, B | a value left in a static variable is found |
| T8 | the console: `console_inputs_hash.sh` for both modes equals the committed lines; its own tests are untouched | B (CI) | a changed byte in a copy |
| T9 | the hash against the JavaScript twin: every type a global can have | A | a field left out |
| T10 | ASan and UBSan over T3, T6, T7, T9 natively | A | none needed |

## 9. The three packages

They share no file. What they need from each other is in the contract; until the others are there, each uses the stand-in named here.

### A. Core

- **Files:** `window/core/*` except `ember_window.hpp`; `window/tests/native/*`; `docs/EMBER_WINDOW.md` (the language side: phases, natives, input, a
  first game).
- **Work:** compile and run (`window_runtime`), natives and phases (`window_natives`), draw list and sprites (`window_draw`), sound and music
  (`window_sound`), log and replay (`window_log`), state hash (`window_hash`), SHA-256, the C interface (`window_abi`). `ew_state_hash`
  walks types once at the start and keeps a list of places.
- **Tests:** T3, T6 (native part, with `vectors.txt`), T7, T9, T10; every diagnostic of 2.1 and 3.
- **Needs from the others:** nothing.

### B. Module, JavaScript, server

- **Files:** `window/CMakeLists.txt`, `window/web/ember_window.mjs`, `window/tools/*` (`build_web.sh`, the hash stamp, the bundler),
  `window/tests/wasm/*`, `window/tests/workers/*`, `window/tests/speed/*`, `window/README.md` (building, embedding, checking a run on a server),
  the job `window` in `.github/workflows/ci.yml`.
- **Work:** the loader of 2.6 with `EmberWindowError` and the new instance after a crash; `build_web.sh` writes `build_window_web/dist/`:
  `ember_window.wasm`, `ember_window.mjs`, `ember_window_host.mjs` (constants, player and host in one file), both `.d.mts`, `build.json` (hash, sizes,
  compiler). Workers: `wrangler dev` in local mode with a Worker that imports the module and answers with a replay.
- **Tests:** T1 (Node, workerd), T6 (200,000 changed logs through the module), T7, T8; the 6 imports; no forbidden name in the `.mjs`
  (`fetch`, `eval`, `new Function`, `window`, `document`, `require`, `process`); 200 runs without growing memory; two builds, one hash; speed of the two games
  of section 7 as a report, never as a verdict.
- **Stand-in until A is there:** `window/tests/wasm/standin.cpp`, a small core with the C interface and no language in it, built with
  `-DEW_CORE_SOURCES=...`.

### C. Browser host and sample

- **Files:** `window/host/*` (`ember_window_host.mjs` and its parts, the script that wraps `web/console/audio.js`), `window/sample/*`,
  `window/tests/host/*` (Node), `window/tests/browser/*` (Chromium through `tools/display/gl/cdp.mjs`, as in `tools/page_check`).
- **Work:** section 5; the sample `arena.ember`: seen from above, WASD, aim with the mouse, click to shoot, three weapons on the wheel, a score, an end
  after 60 seconds or without lives, about 200 moving things at its height, sprites from text and one picture by name, music and sounds; a page that
  plays it, shows the log's size, and replays it at the end.
- **Tests:** T1 (Chromium), T2, T4, T5; pictures of every command at three scales compared by a few exact pixels; keys kept from and left to the
  browser; a hidden tab; a lost WebGL context.
- **Stand-in until A and B are there:** `window/tests/host/fake_run.mjs`, an object with the `Run` interface that gives draw lists by the header and
  notes the input it gets. The recorded-input test T2 uses the same trick later: a run that steps with the log's records instead of the host's.

## 10. Where this differs from the specification, and why

1. **Lists are put back too** after drawing; the globals block alone is not enough (2.3).
2. **A trap in `@on_draw` does not end the run** (2.3). The specification calls every trap an end; a picture that depends on the window must not decide.
3. **`ok` needs a finish** (2.5).
4. **Music functions return nothing, `music_pos` is gone** (3).
5. **Pictures by name are given to the host, not to the core** before `@entry` (3): the server then needs none.
6. **No Emscripten JavaScript**, so nothing has to be kept out of it; the target lives in a project file of its own instead of the root's (2.1).
7. **The log's head also holds three limits** (2.5).
8. **Speed**: missed on the interpreter, with a measured way to reach it later (7).

## 11. Open

- The number of units a real game may use a step is for its server to set (section 7).
- Safari and Firefox: the module uses nothing special, but only Chromium, Node and workerd are tested here.
- `-sWASM_LEGACY_EXCEPTIONS=1` is the repository's setting. When browsers or Workers drop the older encoding, the flag changes in one place; the
  build hash changes with it.
