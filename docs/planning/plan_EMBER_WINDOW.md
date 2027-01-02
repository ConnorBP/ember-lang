# Ember Window: plan

A second host for games written in Ember, next to Ember Pocket: a canvas of any size, the whole keyboard and the mouse, and rules in
fixed steps, so that a recorded run can be played again on a server without a screen and gives the same result to the last bit. The
first user is a browser game whose runs are checked on a server.

**The rule above all others:** the result of a run depends on the engine build, the game's source, the seed, the params (section 15) and the recorded input of
each step, and on nothing else. Window size, pixel ratio, frame rate and the time of day never reach the core.

- **Status:** built and joined on `feat/ember-window` (2026-12-31, on `6349c6db`): core, module, browser host, sample, tests, CI job. How to use it:
  `window/README.md`. Sections 1, 7 and 11 hold what the joined thing does; the rest is the plan as it was built. The contract files were checked by a
  critic, changed after that (section 12) and not changed again.
- **Contract:** `window/core/ember_window.hpp` (C interface, every number, log, draw list, state hash), `window/web/ember_window_const.mjs`,
  `window/web/ember_window.d.ts` and `ember_window_host.d.ts`, `window/tests/contract/` (a second implementation of the log and the hash
  in JavaScript, a small game, 2 good logs with their pictures, 46 bad ones, 33 hostile sources). Where this plan and the header differ, the header is right.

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
| Hostile sources (`window/tests/contract/hostile_sources.mjs`, 33 kinds) | All refused or started with a message, none stopped the engine. **Time is another matter**, see below: at 64 KiB each took under 1 s in Node, at 1 MiB up to 14 s. |
| May `@on_draw` give a list or map a new value? | Yes, by the rule of 2.3: 8 ways that are allowed and 15 that trap were tried, and the run was the undrawn one after each. |
| How deep may calls go? | Until the JavaScript engine's own stack is full: 1,280 levels in Node, 1,413 in a worker and 2,779 in a page of Chromium, 2,608 in workerd, always with the optimised code. Hence at most 512 (2.2). |
| Is a build repeatable? | Two folders of different depth gave the same file, byte for byte; no path of the build machine is in it. |

**The same questions asked of the finished engine** (`window/tests/`, all with controls):

| Question | Result |
|---|---|
| Same log, same result everywhere? | A run of 3,266 steps, played in the sample's page with real key, mouse and wheel events (`window/tests/sample_run.txt`), gives the same results and state hash natively, in Node 20 and 22, in workerd, in Chromium and in Firefox 128; with the same `.wasm` the same units too. So do both good logs of the contract with their pictures, 46 bad logs and 19 games with every type a global can have. |
| Does the window matter? | 320 x 240, 1920 x 1080 and 3440 x 1440, each at ratio 1, 1.5 and 2, at 30, 60 and 144 Hz (nine cases, each pair once), through the built host: always the hash of the run that was never drawn. |
| Damaged logs | 200,000 through the module, about 20 s: each refused with the reason the second reader gives, or played and written again byte for byte. |
| How large is a log? | 4.8 KB for that run of 54 seconds (3 to 8 KB for others of the sample); 56 KB for three minutes with the mouse moving far at every step, with keys, clicks and wheel. |
| Is a build repeatable? | Yes: two folders and a fresh clone in a third gave the same 1,980,133 bytes (611 KB compressed). |
| How deep may calls go? | 512 levels need 410 KB of stack in Node 22 and **652 KB in Node 20**, whose V8 (11.3) takes 1.2 KB a level instead of 0.8. Both have 984 KB: a factor of 2.4 and 1.5; at the default of 256 it is 4.6 and 2.9. |
| Hostile sources | 33 at 64 KiB: the slowest 0.5 s. Unknown names at 1 MiB: 0.4 s. |

Two faults came up only when everything was together. The music sequencer charged the run for its work, but it works only while sound is attached, so
a page (with sound) and a server (without) counted different units and could have reached a limit at different steps; it charges nothing now, and
a test plays every sound native both ways. And the sample's beetles stood still on slanted ways, because whole numbers cut their small steps to nothing.

**Sources of other people.** Compiling is one call that nothing can interrupt, and the frontend has places whose time grows with the
square of the source. The worst by far, the "did you mean" of unknown names (160 KB: 6 s; one name of 400,000 letters: over 40 s), has a
bound now (2.1). What is left at 1 MiB, in Node: 85,000 parameters 14 s, 50,000 locals 11 to 17 s, 45,000 `case` 7 s, `defer` 4 s. So `start` and
`replay` are for sources the caller trusts. Whoever takes games from others looks at the length first (64 KiB: under 1 s) and compiles in
something it can stop from outside (a Web Worker, a Worker with a CPU limit, a process). A server that only checks runs of its own game is
not touched by this. `window/README.md` says so in its first section on servers; the proper cure is in `src/` and noted in `TODO.md`.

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
- *What unknown names cost.* `window/core/sema_guard.hpp` stands in front of `sema.cpp` in this build (`-include`, written in
  `window/CMakeLists.txt`) and gives `suggest_nearest` a budget: names of more than 64 letters get no hint, and after about 2 million units of
  searching it throws `TooManyUnknownNames`. The core puts a `NameWorkScope` around `sema()`, catches it and says "too many unknown names; it
  stopped at '...'" (`sema`, line 0). Below the budget every message is the language's own (compared), and a run after such a stop is the
  same as before it (tried). An error cap alone would not do: one single long name is enough. Why not in `src/`: the specification wants the
  console's stamp unchanged, and this way it is.
- *The font and the music sequencer* (`console_font.inc`, `console_music.inc`) are included a second time in a file of the window core,
  with the sequencer's `g_dev` defined as "the run's own sound state". Tried: two runs, one with a tune, one silent, no mixing.

### 2.2 What a run owns

`EwRun` owns the globals block, the list store and its quota (and holds, together with other runs of the same source, what was read from it: program and lowered functions, section 15), both random streams, the input, the
results, the log, the diagnostics, the draw list, the sprites and the sound state. A call gets a fresh `context_t`. The window core has
**two** static variables that a run's code can reach: the pointer to the run that is being called, and the budget of `sema_guard.hpp`; both are set and cleared by scope
objects. (With section 15 came the sources that are kept between runs, which no run can write into; with the compiled games the area they lie in.)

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
is not: when the *engine of JavaScript* stops the module (its own stack is full, an `unreachable`), no destructor runs.

- **The call depth keeps away from it.** Calls inside calls use the JavaScript engine's own stack, about 780 bytes a level in optimised
  code, and nothing in the module can make that stack larger. `-sSTACK_SIZE` and `--stack-first` are about the other stack, the one in the
  module's memory: they make sure that *that* one ends in a clean stop, never in a changed variable. The smallest stack measured held 1,280
  levels, so `kMostLimits.depth` is 512 (factor 2.5) and the default 256 (factor 5). With half of Node's stack (`--stack-size=500
  --no-liftoff`) 634 levels were left: T7 runs the greatest depth with exactly these switches.
- **If it happens all the same**, `ember_window.mjs` marks the instance dead and makes a new one from the same `WebAssembly.Module`. Every
  exception that comes out of a call into the module counts as this, because the core itself throws nothing. `replay` answers `ok: false` with
  reason `ENGINE_STOPPED` (22) and does not throw; `start`, and every call on a run of the dead instance but `destroy()`, throws code `crash`. 22 is no
  verdict on the run.

### 2.3 `@on_draw` cannot change the result

What can a script write that outlives a call? Only the globals block and the memory of growable lists and maps. This was checked
from both ends: the interpreter's addresses come from the frame, the block, a literal's copy (dropped when the call ends) or the list
store; and `sema` keeps views, literals, lambdas and handles of natives out of globals (probed). `new` and `yield` are refused at
load, as on the console.

1. Before `@on_draw` the block is copied, and of every list and map the keys, values and letters (`ListStore::view`); afterwards both are
   written back, also after a trap. The cost follows the size of the state; a game without `@on_draw` pays nothing.
2. The natives behind lists and maps are wrapped, by an allow-list: `EW_HIDDEN_NATIVE_LIST` in the header names each one with what it may do in
   `@on_draw`; a name with `__ember_` that is not there is shut. Reading ones work. The ones that change a length, an order or the letters trap
   before they touch the store. `put` is special, because `sema` makes a `put` of **every** `m[k] = v`: in `@on_draw` it looks the key up, gives the
   place of one that is there, and traps for a new one. So `m[k] = v` on a known key works like `xs[i] = v` and is put back afterwards.
   Left out of the list, `remove_swap` ended a drawn run with "the list 'xs' was changed by the host" (kept as a control).
   For the language side of the documentation: a **local** `T[..]` or map is a hidden global that its `let` empties, so it cannot be used in
   `@on_draw`, nor in a helper called from there; arrays and `T[..N]` can.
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
- Before anything was started the hash is 0 (JavaScript: `''`); after a trap it is that of the state the trap left.
- For the core: a slice global at the top level keeps its first word *relative* to the block, one inside a struct or array an address
  (`src/globals.hpp`, rule K2).

### 2.5 The log

Bytes, reasons and the order of the checks are in the header. In short: a head of 100 bytes (version, steps, body length, seed, the three
limits that can change a result, engine hash, SHA-256 of the source, number of params), the params, then one record a step with only what changed; the mouse as a
difference in one to three bytes each way; equal steps as a count.

- **One way to write a run.** Everything a reader accepts it would write again byte for byte; that is also the strongest test for it.
- **Two passes.** The first reads the whole body and allocates nothing: no number of the file sizes anything. Only then is the game
  compiled. A hostile log costs one walk over at most `limits.logBytes` bytes.
- **The body must fit the head twice:** its length in bytes and the number of steps.
- A replay compares seed and source with the caller's, not only with the head.
- `ok` is true only when `finish()` was reached and the log ends there. A run that was broken off gives its numbers with reason
  `NOT_FINISHED`, so a server that looks at `ok` alone never takes half a run.
- The step that trapped is in the log: a crash can be played again.
- **What a replay may cost.** A log of 100 bytes can ask for all of `limits.steps` (a repeat), so steps and work a step alone bound nothing useful:
  36,000 steps at 1,000,000 units are 3 to 5 minutes. `limits.workRun` bounds `@entry` and all steps together, 3,000,000,000 units by default (6 to
  27 s, ten minutes of a game with 83,000 units a step); after the step that reaches it without a finish the run ends (`WORK_LIMIT`, replay:
  `WORK`). It is **not** in the head: like `steps` and `logBytes` it can end a run early but never change one that finished, so each side has its own.
  A server sets it to a little more than its longest honest run uses (`run.unitsRun()`, `result.units`).

### 2.6 The module and its loader

`window/CMakeLists.txt` has the link line that was tried. Memory starts at 16 MiB and grows to at most 96 (a Worker has 128); the stack
is 4 MiB. The only code is `ember_window.mjs`, written by hand:

- `createEngine({ module })` takes a `WebAssembly.Module` and makes a `WebAssembly.Instance`; no `fetch`, no compiling, no DOM name, nothing
  at import time. The 6 imports are pinned by a test, an unknown one is an error with its name: `env.emscripten_notify_memory_growth`, and of
  `wasi_snapshot_preview1` `environ_sizes_get`, `environ_get`, `fd_close`, `fd_write`, `fd_seek`. Package A may not bring in a seventh (no clock, no
  random numbers of the system, no files). After the instance is made, `_initialize()` is called once.
- A view of memory is made anew when the buffer has changed (growth). Nothing of the engine's memory is given out for longer than the
  types say.
- Many runs in one instance, one after another or side by side; `destroy()` frees them.
- **Build hash:** the file holds a marker (`EW_ENGINE_MARK` in the header) and 32 bytes `0xEE`; the build puts the SHA-256 of the file in their place (tried). So the hash names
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
  be read, an id outside 0 to 255, `result` with a slot outside 0 to 15 or a value below -(2^53 - 1) or above 2^53 - 1, `finish` below 0 or
  above 2^31 - 1.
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

`ember_window.d.ts`. A whole number for the seed, 0 to 2^32 - 1. Results are plain numbers. Who says what:

- `start` throws `EmberWindowError`: `compile` (the source is refused), `trap` (in `@entry`), `memory` (`ew_start` gave null), `use` (a wrong
  argument), `crash`. `ember_window.mjs` checks seed and limits itself, against `LEAST_LIMITS` and `MOST_LIMITS`, and an unknown name in `limits` is
  `use` too; so the core's own check of the limits is never seen from JavaScript. Everything about the source, its length too, is the core's.
- `step` gives the status. What does not belong into a record (an unknown key, a fraction, a number too large for its field, a mouse outside
  the view) is always `BAD_INPUT` and never an exception, whether JavaScript or the core finds it.
- `keys` is a list of key numbers, whatever kind of list it is; 128 bits are given as `keyBits`.
- `replay` throws for a wrong argument (`use`) and for nothing else. Null from `ew_replay` is reason `MEMORY`, a stop by the engine `ENGINE_STOPPED`; both
  give steps 0, 16 zeros, no finish reason and the hash `''`.

```js
import { createEngine, REASON } from './ember_window.mjs';
import wasm from './ember_window.wasm';              // on Workers; elsewhere: await WebAssembly.compile(bytes)
const engine = await createEngine({ module: wasm });
const r = engine.replay({ source, seed, limits, log });
if (r.ok) save(r.results[0]);
else if (r.reason === REASON.ENGINE_STOPPED || r.reason === REASON.MEMORY) again();   // no verdict: not the player's fault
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
  apart: a tap shorter than a step counts for one step, in the first step of a frame. **Every key of the table goes into the record, also while
  Ctrl, Alt or Meta is held** (a game may crouch with Ctrl and walk with W). Events with `repeat` change nothing in the record.
- **What is kept from the browser** (`preventDefault`), only without Ctrl, Alt and Meta: arrows, Space, Page Up and Down, Home, End, Backspace, `/`
  and `'` (quick search), their repeats too. With one of the three held, nothing is: the shortcut works, and the game sees the keys as
  well. The wheel likewise: always in the record, kept from the browser unless Ctrl or Meta is held (that is the page's zoom). The context
  menu over the canvas is kept away while it has the focus. Tab, F1 to F12 and Meta are the browser's: no key numbers, never kept.
- **Focus lost, tab hidden, pointer cancelled, Meta released** (macOS sends no key-up under Meta): everything is let go, and a key that is still
  down counts again only when it is pressed anew. Without the focus the steps go on, with nothing held and the focus bit 0.
- **Mouse.** The button press gives the focus and captures the pointer, so a drag that leaves the canvas ends properly. The buttons are those of
  `event.buttons`. Outside the view the place is the nearest one on its edge and the bit "inside" is 0. The wheel adds up
  to whole notches (100 pixels, 3 lines or 1 page are one) and goes into the first step of a frame.
- **Loop.** `planFrame(carry, elapsed)`: at most 5 steps a frame, more time than that is dropped (the game slows down, no step is left out);
  a frame within 0.2 ms of one step counts as one, so that 60 Hz screens do not beat. `alpha` is the part of a step left over.
  Hidden: no steps, `onHidden(true)`; back again: the clock starts afresh.
- **Sound.** `web/console/audio.js` unchanged: a build script writes a module that gives the file its own `window` object and exports
  `EP.Audio` (section 9). The records are the console's. Created on the first key or click. Filter lines of a tune need `filterModules`; without it the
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
| R17 | no default actions only while focused; shortcuts left alone | 5; the game sees the keys of a shortcut too |
| R18 | draw commands, WebGL2, no renderer needed | 2.8 |
| R19 | clear, rectangles, line, circles, sprite, text, number, camera, zoom, clip, alpha colours, flip, scale, turn, tint | 3, header |
| R20 | native arguments: keep 4 or raise, say which | the interpreter takes 8 whole numbers today; version 1 keeps to 4 and sets the rest by state calls |
| R21 | sprites from text and pictures by name, up to 256 x 256 | 3; a picture may be given when the host is mounted, because the core never needs it |
| R22 | draw state starts afresh | every picture |
| R23 | sound from the step, no effect on state, dropped in a replay | 3 |
| R24 | 16 slots, `finish`, `step`; a trap is never a finish | statuses in the header |
| R25 | the core owns the log | 2.5 |
| R26 | build, source, seed, steps in the head | and the three limits that matter |
| R27 | every reason of refusal | 22 numbers, the last one no verdict (2.2) |
| R28 | limits by the caller, the same on both sides | the three that can change a result are checked and refused by name; `steps`, `logBytes`, `workRun` only end a run early (2.5) |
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

**The finished engine** (`node window/tests/speed/run.mjs`; best of blocks of 200 steps, workerd from outside as 5,000 steps less 1,000; load 15 to 19 on 16
threads, Ryzen 7 7700X). No drawing, no input.

| | 200 movers (19,510 units) | game (46,870 units) | the sample's real run (21,300 units) |
|---|---|---|---|
| native | 0.097 ms | 0.162 ms | |
| Node 22 | 0.167 ms | 0.255 ms | 0.114 ms |
| Node 20 | 0.176 ms | 0.276 ms | 0.127 ms |
| workerd | 0.177 ms | 0.285 ms | 0.13 ms (436 ms a request) |

Three minutes (10,800 steps) are played again in 1.8 s (movers), 2.8 s (game) and 1.2 s (sample) in Node 22. **The target of 0.1 ms is missed by a factor of 1.1 to
2.8**; only the native core reaches it, for the movers. Loading: 3 ms for the module, 40 to 50 ms for the first game, 4 ms for the next.
The engine starts with 16 MiB, and the sample (32 KB of source) fits into that; each run of it that is kept takes about 1.4 MiB, so some 55 fit into the 96. In
the browser a step of the sample takes 0.2 to 0.3 ms and `@on_draw` 0.1 to 0.2 ms; what the pictures cost a real graphics chip is not measured (section 11).
A builder's report of "WebAssembly is twice as slow as the prototype" was the first second of a run, before the JavaScript engine has optimised the code.

**The prototype**, from before the build; the rows below the first three still say what is worth doing. Best of blocks of 200 steps (Node) or 1,000 (workerd), on a desktop shared with other work (load 9 to 17 on 16 threads), so read the
numbers as upper bounds. No drawing. "200 movers": each moves and turns at the edge. "Game": 120 walkers that turn to the player, 80 shots, hits
through a grid, one shot fired a step.

| | 200 movers (19,510 units) | game (46,977 units) |
|---|---|---|
| interpreter, native | 0.169 ms | 0.264 ms |
| interpreter, Node 22 | 0.171 ms | 0.266 ms |
| interpreter, workerd | 0.186 ms | 0.291 ms |
| with the 12 optimisation passes of `ext_opt` (+370 KB) | 0.167 ms | 0.224 ms |
| with array elements in the interpreter's bytecode (trial, about 60 lines in `src/`; built for good in 2027-01 with much else: `plan_INTERP_SPEED.md`) | 0.143 to 0.166 ms | 0.215 ms |
| other compiler settings for the interpreter | no gain | no gain |
| **the same games compiled to WebAssembly by the console's backend** | **0.0019 ms** | **0.0035 ms** |

Three minutes of the game are about 2.9 s in Node and 3.1 s in workerd, plus 45 ms for the first compile (under 1 ms after that). **The target is missed by a factor of
1.7 to 2.9.** It is the price of an interpreter (the prototype was no faster natively; the finished core is, by 1.6).

- **Not in version 1:** the passes (20 % for a fifth more download and a second place where a fault could sit).
- **Worth doing apart from this, for the console too:** array elements in the bytecode. It changes `src/`, so it goes through the usual
  rebuild of the console's modules.
- **The way to the target** (built since: `plan_EMBER_WINDOW_COMPILED.md`, 0.001 to 0.002 ms a step): a game compiled ahead of time to its own `.wasm`, loaded as a second static module. The emitter is
  in the engine already and can place everything at addresses a host chooses (`WasmEmitOptions`: imported memory, `embed_data`).
  Version 1 keeps the door open and builds nothing: the state hash knows no addresses, units and traps are the same on every backend, the
  module exports its memory and function table, and the log has a bit for it (`kLogFlagCompiled`, refused today).
  Estimate for later: a fixed area in the module for one compiled run per instance, a tool of about 100 lines, a loader of about the size
  of `console_wasm.cpp`, and the tests over again on both backends. Games that recurse stay on the interpreter, as on the console.

A server sets `workStep` and `workRun` for its game: the default of 1,000,000 units allows 5 to 9 ms a step; the game above used 47,000, and 500
million in three minutes. A unit took 2 to 5 ns natively and 5.7 to 8.8 ns as WebAssembly.

## 8. Tests that must exist

Every test has a control: the fault it looks for is put in once and must be found. In package A the faults are switches that exist only with
`EW_TEST_FAULTS` (set for the native build in `window/CMakeLists.txt`). B and C make theirs in JavaScript, around the module: the module
that is given away has no such switch.

| Nr | Test | Where | Control |
|---|---|---|---|
| T1 | same log, same results and hash in Node, workerd and Chromium, same `.wasm`; the vectors too, with their pictures | B, C | one byte of the seed changed: another hash |
| T2 | recorded input through the real host at 320 x 240, 1920 x 1080, 3440 x 1440, ratios 1, 1.5, 2, at 30, 60, 144 Hz, and without drawing | C | a run whose `draw()` also plays a step differs |
| T3 | globals, list elements, `m[k] = v`, `rnd` in `@on_draw`; every native in every wrong phase, called directly, through a helper and a function handle; every name of `EW_HIDDEN_NATIVE_LIST` in `@on_draw` (the 8 ways that work, the 15 that trap, 2.3); every hidden native the language registers is in the list; hash **and units** of the run as without drawing; the picture is not empty where drawing works | A | the phase check off; the list copy off; `remove_swap` let through; `put` shut for known keys (then the vectors' picture is empty) |
| T4 | mouse at corners, middle and border for several sizes, both modes | C | half a pixel moved |
| T5 | tap shorter than a step; focus loss lets go of everything; W while Ctrl is held is in the record and not kept from the browser | C | without the "pressed since" set the tap is lost |
| T6 | the 46 bad logs; random byte changes and random bytes: a reason or a result, no crash, no hang, and what is accepted is written again byte for byte | A, B | a reader without the check for two repeats fails the last part |
| T7 | run after run, after a trap in the step, in `@entry`, in drawing, after a compile error, after `TooManyUnknownNames`, after the memory limit; two runs in turns: all as in a fresh instance. The greatest depth (512) in five kinds of recursion, warmed up, under `node --no-liftoff --stack-size=500` | A, B | a value left in a static variable is found; depth 1,024 stops the engine under the same switches |
| T8 | the console: `console_inputs_hash.sh` for both modes equals the committed lines; its own tests are untouched | B (CI) | a changed byte in a copy |
| T9 | the hash against the JavaScript twin: every type a global can have (values made with `reference.mjs`, kept as a text file in `tests/native`) | A | a field left out |
| T10 | ASan and UBSan over T3, T6, T7, T9 natively (`-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined`, a build folder of its own) | A | none needed |
| T11 | B: `hostileSources(65536)` through the module, each refused or started, one step played, in at most 10 s a source (measured: 1 s). A and B: `unknown_calls` and `long_name` at 1 MiB in at most 15 s (A makes these two in C++, its tests need no Node) | A, B | natively without a `NameWorkScope` `unknown_calls` at 1 MiB passes the limit |
| T12 | the engine stopped from outside (a stand-in module whose step runs into an `unreachable`): `replay` gives 22, `step` throws `crash`, the next `start` works. `workRun`: a log of idle steps ends with `WORK` after the step that reaches it, a finish in that very step wins | B, A | the check for the run total off |
| T13 | two games made of everything the language has (`tests/games`), compared with `tests/steps.txt` after every step, in every place, in five ways | B, A | a notch of the wheel in one step; a static variable |

## 9. The three packages

They share no file. What they need from each other is in the contract; until the others are there, each uses the stand-in named here. The
**frozen files** belong to nobody: `ember_window.hpp`, `sema_guard.hpp`, `window/web/*.d.ts`, `ember_window_const.mjs`, `window/tests/contract/*`,
`.gitattributes`, `.gitignore`. Also not for the builders: `src/`, `console/`, the root `CMakeLists.txt`, `TODO.md`, `docs/ROADMAP.md` and this
plan; whoever joins the packages writes there.

**Tests are started one way:** `node window/tests/<folder>/run.mjs`, exit code 0 or 1, the last line says how many passed. Folders: `wasm`, `workers`,
`speed` (a report, always 0) of B, `host`, `browser` of C; A's run under `ctest`. `EW_DIST` names the folder with the built files; when it is set, the
real engine is used and nothing may be left out. Without it C's tests use the stand-in and say so in the last line. Chromium is the
program in `HS`, as in `tools/page_check`. The CI job sets both, builds, and runs all of them and the two scripts of `window/tests/contract`
(`const_test.mjs`, `make_vectors.mjs --check`).

**The built folder** `build_window_web/dist/` (not in the repository; the CI job keeps it as an artifact) holds exactly: `ember_window.wasm`,
`ember_window.mjs`, `ember_window.d.mts`, `ember_window_host.mjs`, `ember_window_host.d.mts`, `build.json`. Each `.mjs` is complete in itself and imports
nothing.

**The bundler** (B, `window/tools/bundle.mjs ENTRY OUT`) puts an entry and what it imports into one file, each file once and before the ones that import it, and
takes this much and no more, so that both sides know it; anything else is an error with file and line:

- `import { a, b } from './x.mjs';` and `'../web/ember_window_const.mjs'`: relative, by name, without `as`, from the start of a line to the `;`,
  over several lines if need be. An `import(address)` with an address that the page gave (`filterModules`) is no import and stays as it is;
- `export` before `const`, `let`, `function`, `async function`, `class`; in the entry also `export { a, b } from './x.mjs';`;
- a name at the top level is there once in all files of a bundle;
- the finished file exports what the entry exports.

### A. Core

- **Files:** `window/core/*` except the two frozen headers; `window/tests/native/*`; `docs/EMBER_WINDOW.md` (the language side: phases, natives, input,
  what `@on_draw` may do with lists and maps, a first game).
- **Work:** compile and run (`window_runtime`), natives and phases (`window_natives`), draw list and sprites (`window_draw`), sound and music
  (`window_sound`), log and replay (`window_log`), state hash (`window_hash`), SHA-256, the C interface (`window_abi`, with the marker of the engine
  hash). `ew_state_hash` walks types once at the start and keeps a list of places.
- **Tests:** T3, T6 (native part, with `vectors.txt`), T7, T9, T10, T11, T12 (work); every diagnostic of 2.1 and 3.
- **Needs from the others:** nothing. The native build is there (`window/CMakeLists.txt` finds new files by their place).

### B. Module, JavaScript, server

- **Files:** `window/CMakeLists.txt`, `window/web/ember_window.mjs`, `window/tools/*` (`build_web.sh`, `stamp_hash.mjs`, `bundle.mjs`), `window/tests/wasm/*`,
  `window/tests/workers/*`, `window/tests/speed/*`, `window/README.md` (building, embedding, checking a run on a server, sources of other people), the job
  `window` in `.github/workflows/ci.yml`.
- **Work:** the loader of 2.6 with `EmberWindowError` and the new instance after a stop. `ember_window.mjs` imports `./ember_window_const.mjs` and exports
  what the `.d.ts` names. `build_web.sh`: the module; `stamp_hash.mjs` (refuses a file in which the marker is not there exactly once); `node
  window/host/wrap_audio.mjs` (C's, no arguments); the bundler for `window/web/ember_window.mjs` and `window/host/ember_window_host.mjs`; the types under
  their `.d.mts` names; `build.json` (hash, sizes, compiler). While C's files are missing it leaves the host out with a line on stderr, and only then.
  Workers: `wrangler dev` in local mode with a Worker that imports the module and answers with a replay.
- **Tests:** T1 (Node, workerd), T6 (200,000 changed logs through the module), T7, T8, T11, T12; the 6 imports; the exports are the `EW_API` names of the
  header, `memory` and `_initialize` (others are allowed only when Emscripten adds them); no forbidden name in the **built** `ember_window.mjs`
  (`fetch`, `eval`, `new Function`, `window`, `document`, `require`, `process`; comments are not looked at, and the host file is not looked at at all);
  the bundler's refusals; 200 runs without growing memory; two builds, one hash; speed of the two games of section 7 as a report, never as a
  verdict.
- **Stand-in until A is there:** `window/tests/wasm/standin.cpp`, a small core with the C interface and no language in it, built with
  `-DEW_CORE_SOURCES=...`. It stays afterwards for T12.

### C. Browser host and sample

- **Files:** `window/host/*`, `window/sample/*`, `window/tests/host/*` (Node), `window/tests/browser/*` (Chromium through `tools/display/gl/cdp.mjs`, as in
  `tools/page_check`).
- **Work:** section 5. The entry is **`window/host/ember_window_host.mjs`**; it exports the names of `ember_window_host.d.ts` and nothing else, its other files
  lie beside it, all written within the bundler's rules above, and the only import from outside the folder is `../web/ember_window_const.mjs`
  (never `ember_window.mjs`: the host gets its `run` handed in). `window/host/wrap_audio.mjs` reads `web/console/audio.js` and writes
  `window/host/audio_player.gen.mjs` with one export, `AudioPlayer` (the file's `EP.Audio`); the written file is not in the repository
  (`.gitignore`), so it is never out of date: `build_web.sh` and C's `run.mjs` files make it first. `window/host/README.md`: options, keys, the page.
  The sample `arena.ember`: seen from above, WASD, aim with the mouse, click to shoot, three weapons on the wheel, a score, an end after 60
  seconds or without lives, about 200 moving things at its height, sprites from text and one picture by name (`arena.png`), music and sounds; a
  page that plays it, shows the log's size, and replays it at the end.
- **Where the page finds things:** `window/sample/index.html` imports `../dist/ember_window.mjs` and `../dist/ember_window_host.mjs`.
  `window/sample/serve.mjs [PORT]` shows `window/sample/` as `/sample/` and `EW_DIST` (default `build_window_web/dist`) as `/dist/`; the browser tests use it.
- **Tests:** T1 (Chromium), T2, T4, T5; pictures of every command at three scales compared by a few exact pixels; keys kept from and left to the
  browser; a hidden tab; a lost WebGL context.
- **Stand-in until A and B are there:** `window/tests/host/fake_run.mjs`, an object with the `Run` interface that gives draw lists by the header and
  notes the input it gets. The recorded-input test T2 uses the same trick later: a run that steps with the log's records instead of the host's.

### Joining

After the three: build, all tests with `EW_DIST`, T1 with a log played in the sample, the console's two hashes, numbers of section 7 again
with the real core, `TODO.md`, `docs/ROADMAP.md`, sections 1, 7 and 11 here. This is the only step that needs all three.

## 10. Where this differs from the specification, and why

1. **Lists are put back too** after drawing; the globals block alone is not enough (2.3).
2. **A trap in `@on_draw` does not end the run** (2.3). The specification calls every trap an end; a picture that depends on the window must not decide.
3. **`ok` needs a finish** (2.5).
4. **Music functions return nothing, `music_pos` is gone** (3).
5. **Pictures by name are given to the host, not to the core** before `@entry` (3): the server then needs none.
6. **No Emscripten JavaScript**, so nothing has to be kept out of it; the target lives in a project file of its own instead of the root's (2.1).
7. **The log's head also holds three limits** (2.5), and there is a limit more than asked for, `workRun`, on a whole run (2.5).
8. **Speed**: missed on the interpreter, with a measured way to reach it later (7).
9. **"Full keyboard" without Tab, F1 to F12 and Meta**: they stay the browser's (leaving the canvas by keyboard, reload, developer tools, the
   system). Ctrl and Alt are game keys, but a game that uses them runs into the browser's own shortcuts, some of which no page can keep back
   (Ctrl + W closes the tab). The documentation says so and recommends Shift.
10. **Lists and maps cannot grow in `@on_draw`**, and a local growable list cannot be used there (2.3).

## 11. Open

- **No person has played the sample or heard it.** Its runs come from a bot with real browser events, and the machine that built it has no sound. The player of
  the sounds is the console's, unchanged; that the sample's tune can be read and gives notes is tested, how it sounds is not.
- **A real graphics chip.** Chromium was measured with a software renderer: 60 pictures a second at 1280 x 720, fewer at 3440 x 1440. The pictures' cost on a real chip, and
  WebGL2 of other drivers, are not looked at.
- Safari: the module uses nothing special, but it is not tested there. Firefox 128 and 162 were asked (`window/tests/browser/firefox.mjs`, in the CI job `window` since 2027-01-02): the same results, the greatest depth ends in a
  trap, sizes and input are right; its pictures were not seen, because a headless Firefox has no WebGL on this machine.
- The number of units a real game may use a step is for its server to set (section 7).
- **Depth on old engines:** at the most (512) a V8 as old as Node 20's keeps a factor of 1.5 instead of the 2.5 the limit was chosen for (section 1). If it is passed
  all the same, `replay` says `ENGINE_STOPPED` and the engine goes on. A lower limit would be a change of the contract; nobody needs 512 today.
- A source of 1 MiB made of 50,000 functions needs more than the module's 96 MiB and is refused with `memory`. The sample needs nothing beyond the first 16.
- **The host has a font of its own** (`window/host/font.mjs`), because `Run` has no way to ask for `ew_font()`. A test compares it with the console's and the core's; a
  function in the types would be the cure when they change next.
- `-sWASM_LEGACY_EXCEPTIONS=1` is the repository's setting. When browsers or Workers drop the older encoding, the flag changes in one place; the
  build hash changes with it.
- The CI job `window` was tried step by step in a fresh clone, on this machine only; its first run on a runner is still to come.

## 12. What the critic found, and what became of it

| Nr | Point | Answer |
|---|---|---|
| 1 | `put` traps in `@on_draw`, but every `m[k] = v` is a `put`; `remove_swap` was missing from the list | Right. An allow-list in the header, `put` finds known keys (2.3). Tried with the contract game and 23 small cases natively, the contract game and 9 cases as WebAssembly, and with controls; the vectors hold the picture |
| 2 | hostile sources compile for minutes | Right, and one long name alone does it, so an error cap would not be enough. A budget on the hints in this build, `src/` untouched because the console's stamp has to stay; what remains is written down as "for sources you trust" (1, 2.1); T11 |
| 3 | the depth margin is 1.25, and an engine stop has no place in `replay` | Right, measured again in four places. At most 512, reason 22, the sentence about the stack corrected (2.2); T7, T12 |
| 4 | nothing bounds the work of a whole replay | Right: `workRun`, reason 21. Not in the log's head as proposed, because it cannot change a finished run, just as `steps` cannot (2.5) |
| 5 | `window/** text eol=lf` damages pictures | Right, by file type now, `*.png` and `*.wasm` binary; tried in a scratch repository |
| 6 | keys under Ctrl and Alt are lost to the game | Right: always recorded, only `preventDefault` is left out (5, 10) |
| 7 | who bundles what | Settled in 9: entries, bundler rules, the generated audio module, which file the name test reads |
| 8 | `keys` as `Uint32Array`, error codes, the lower bound of `result`, `BUTTON` | `keyBits` for the bits, codes `trap` and `memory`, both bounds in the header, `BUTTON_MASK` (4) |

## 13. What the first review found (safety and sameness), and what became of it

Attacked with scripts of its own, not with the tests that were there. Held: two games made of everything the language has, equal after every step (hash, work and status)
natively, under the sanitizers, in Node 20 and 22, workerd and Chromium, alone, drawn, heard, beside another run, after a trap and in a grown memory; 150 statements in
`@on_draw`, each in three forms, changed no run; 11 million damaged logs (coverage-guided, ASan and UBSan) and 1.1 million random records gave no crash, no hang and no
`ok` that was not played so; 80 more hostile sources of 64 KiB, each under a quarter of a second, and the two games unchanged after every one of them;
30,000 broken tunes; two builds in two folders, one hash.

| Nr | Found | Answer |
|---|---|---|
| 1 | An honest run was refused with `TRAP`, a verdict, when the *engine* had no memory left for one of its lists, because the language says the same words for that and for the game's own 16 MiB | the lists get their memory from a source of the core that notes it: `MEMORY`, no verdict |
| 2 | `run.step(input)` wrote into the engine's memory after code of the caller's (a getter, an iterator) had run, which may have destroyed the run or moved the memory | everything of the caller's is read first; the same for the options of `start` and `replay`, and a buffer that was given away is `use` |
| 3 | A page whose `onFinish` destroyed the host and the run was told that the engine had crashed, and an error in a callback ended the game | after a callback the host looks whether it is still there; what a callback throws is the page's own error |
| 4 | 50 warnings hid the error or the trap that stopped a game; `text(m[k])` warned without reason | an error takes the place of a warning; the natives are marked as only reading |
| 5 | The state hash left out what lies more than 96 structures deep, without a word | 512, and a type deeper than that is refused |
| 6 | The example of a server asked again for ever after `MEMORY`, and the tests' Worker took the seed from the asker | `window/sample/check_run.mjs`, attacked by a test that takes each guard away; the README says what the engine checks and what it cannot |

Seen and left: a unit of work is not a fixed price. Most statements cost 1 to 45 ns a unit, `fmod_f64` of two numbers very far apart 150 (its loop runs over the exponents).
That matters only for games of other people, who are to be stopped from outside anyway.

## 14. What the second review found (the user's side), and what became of it

Done as a stranger: a game, a page in TypeScript and a Worker of its own, with nothing but the six files, the README and `docs/EMBER_WINDOW.md`; then a list of what pages, mice, keyboards and screens do to
a host, in Chromium and Firefox. The core was not touched: the engine hash is that of section 13.

| Nr | Found | Answer |
|---|---|---|
| 1 | The documents sent their reader to files that a project does not get: no list of keys, no colours, nothing on sound, mathematics or the language; the server's example was not at hand | both stand alone now, and `tests/wasm/docs_test.mjs` compiles every game in the guide and compares its tables with the engine |
| 2 | A canvas without a size in CSS doubled with every frame at a pixel ratio of 2, to millions of pixels, because its size came from the buffer that the host sets | its natural size is held (`window/host/place.mjs`) |
| 3 | A border or padding on the canvas moved the mouse by their width and blurred the picture | the content box counts |
| 4 | The back and forward buttons of the mouse, which are buttons of the game, left the page in the middle of a run | kept from the browser while the game has the focus, the middle button too |
| 5 | A notch of the wheel was lost at every zoom but 100 %, and always with Shift held or slowly turned on a Mac | the mouse says itself what a notch is |
| 6 | The pad without NumLock scrolled the page; `/` opened the search on layouts that have it elsewhere | the meaning of a key decides what the browser gets, its place what the game gets |
| 7 | With Escape as the first key a game stayed silent to its end | sound is tried at every key and click until it runs; a page's "Play" button counts |
| 8 | Every game that was over left a context of sound behind, and after sixteen canvases a game that was still being played lost its picture | `destroy()` closes the one and gives the other back |
| 9 | A finished run mounted again was told as an error; a run that was gone was told sixty times a second | each once, as what it is |
| 10 | `limit` for `limits`, `onfinish` for `onFinish` did nothing without a word | refused, with the right name; `createEngine` says what it was given instead of a module |
| 11 | In the sample the four swarms never came, the lamp could hide under the row of weapons, the page's panels covered the game's in a small window | mended, its run played anew |

For the contract, when it changes next: `takeLog(): Uint8Array<ArrayBuffer>` in the types, which TypeScript 5.9 needs to hand it to `fetch`; and the sentence that names no option may be written in other
letters.

## 15. Params (2026-12-31, `feat/ew-params`)

**Why.** The first user's game is a dungeon played room by room. Its server wrote the numbers of a room (enemies, weapon, upgrades, doors, hearts, 21 of them) into the source text, so every room was another
source: read anew for every check, and no `game.wasm` could be used, because that belongs to one source.

**What was asked for:** "An option `params` for start and replay, a list of up to 32 whole numbers, read in the game with something like param(i). Readable in @entry, @on_step and @on_draw, and the same for
the whole run. Each value is a whole number of at most 2^53 - 1 in size. Reading a slot that was not given is a trap. The log records them, like the seed; replay takes the server's own list and refuses a
log with another one, with its own reason (for example PARAMS). They count in the state hash. They work the same interpreted and compiled, and one game.wasm serves every list. Without the option, everything
stays as it is now. Done when: one compiled game plays two different lists with the same results as the interpreter, and a log made with one list is refused with the other." The last sentence is a test of
`tests/compiled/params_test.mjs`, word for word. There is room for 4096 numbers of 64 bits; what goes beyond 2^53 - 1 has to be given as a bigint.

| Decision | Why |
|---|---|
| two natives, `param(i)` and `params()`, in every phase; outside the list a trap that names index and count | no clamp: a server that gives one number too few would otherwise play another game without a word. A game's own function of that name still replaces them |
| the count in the head (100 bytes now), the values behind it, 8 bytes each, then the steps; log version 2 | as asked: the log shows what was played. A run without params has the log it had, 4 bytes longer. Version 1 is refused; its engine is another one anyway |
| the reader compares the count with the caller's before it looks at a value, and the length in 64 bits; the order is ... 9 11 10 **23** | nothing is as large as the log says, and the more basic difference (build, seed, source) is the one that is told |
| reason `PARAMS` = 23, behind `ENGINE_STOPPED` | numbers are only added |
| in the state hash, last, and only when there are any | the hashes of every run without params stay what they were (`vectors.json`, `types.txt`, `steps.txt`, the sample: not one hash changed) |
| two lists that lead to the same globals are two states | the hash finds where page and server part, and a list that differs is the earliest such place |
| `start` and `replay` check every value and name its place; the list is copied before the engine is called, each value read once | whoever changes the array afterwards, or hands in a list whose reading runs code, changes nothing. A list whose buffer was given away has length 0 and would be "none": refused |
| `game.wasm` knows nothing of them | `param` is a native like `rnd`, called through the engine's table. The notes did not change |
| `--check` of the compile command takes params, seed and limits from the log; `--params FILE.json` is for the 600 steps without input | a log that brings its own list needs no second file. Without `--params` a game that needs some stops in `@entry`, and the command says so instead of claiming 600 steps |
| the example server keeps them in the ticket | `begin(params)`, `check(id, log)`; the page is never asked for them |

Least `limits.logBytes` is 100 now (the head), before 96. The interface version is 3.

### 15.1 What a check costs, and where the time goes

Ryzen 7 7700X with other work (load 4 to 11), the middle of 7 processes or 3 isolates; workerd from outside, with the request (one with nothing in it: 2 ms), "later" without it. `node window/tests/speed/run.mjs`.

| | before | now | now, warmed up at the start |
|---|---|---|---|
| a room of 372 steps (6 s), 21 numbers, Node: the first check | 79 ms | 31 ms | **1.1 ms** |
| every later one | 32 ms | **0.24 ms** | 0.25 ms |
| the same in workerd: the first | 155 ms | 53 ms | **3.8 ms** |
| every later one | 35 ms | **0.21 ms** | 0.23 ms |
| the sample's run (3,266 steps), compiled before and now, Node: the first | 43 ms | 43 ms | 11 ms |
| every later one | 5.8 ms | **3.7 ms** | 3.7 ms |
| the same in workerd: the first | 91 ms | 103 ms | 9 ms |
| every later one | 5.8 ms | **3.9 ms** | 3.9 ms |

"Before" for the room is what the first user does today: the numbers in the source, interpreted, another source for every check, on the build of section 12 of the compiled plan. In the sample's first check 7 ms
are the run itself in code that V8 has not yet optimised.

- **Later checks.** A check of a compiled game was the reading of the source (lexer to sema and the globals) and the run. The source no longer changes, so the engine keeps what it read: `Reading` in
  `window_internal.hpp` is everything that comes out of a source and is the same for every run (program, types, places of the globals, their first values, the lowered code when somebody interprets), const for
  the runs, which hold it together. Four sources at most, together 256 KiB of text, a longer one alone. That is 20 MiB at the worst (256 KiB of the densest code, interpreted; a single
  source of a megabyte, kept alone, up to 76), 1.4 MiB for the sample, a third of it when only compiled runs ask. Runs that are held share it: 2,545 interpreted runs of the sample fit into the engine's 96 MiB, before 56 (compiled 2,608, before 198).
- **Why no run can notice.** A source is the same only byte for byte (compared, not hashed). What a run can write is its own: globals are copied from the first values, lists are its own store, a text that is written
  into is a copy (interpreter) or in the area (compiled). The interpreter's own tables beside the code are made once and only read; the language shares them between threads. And the memory is lent: `new`, the
  lists and `ew_alloc` take it back before they say that there is none. Looked at natively and through the module: games that write into all they can, run to their end and into a trap, with another run beside them,
  then the same source again, every step compared with a fresh instance (`test_kept.cpp`, `kept_test.mjs`). Controls: a run that leaves its globals behind, a source that is taken for another, memory that is not given back.
  What is left is a margin: when an instance is filled to its last megabytes, holes from the reading may cost the last of some hundred held runs. That is `MEMORY`, never a verdict, and depended before, too, on what else the instance held.
- **The first check** in a new process or isolate is not work but translation: V8 compiles a function of the module when it is called for the first time, here 498 of them, 1 MB of code, nearly all of it the
  front end. With `--no-wasm-lazy-compilation` the same first check takes 4 ms. No switch of the kind is in a Worker's hands. What is: doing it before the first request, in the global part of the Worker. Three lines in
  the README (one step of the game, recorded and checked) bring the first check from 53 to 3.8 ms in workerd. A function of its own for it (`engine.prepare`) would save one line and was left out.
- **Tried and left:** the front end compiled for size (`-Os`): 6 % less code, 6 to 8 % off the first check, 40 KB less to download; within the noise here, and another set of flags to keep. Types and places of the
  globals in the notes of `game.wasm`, so that a compiled run needs no front end at all: it would take the first check to about 4 ms without a warm-up, but it is a second way of building a run that
  has to be held equal to the first (section 10 of `plan_EMBER_WINDOW_COMPILED.md`); not worth it while three lines do the same.

### 15.2 Tests

| What | Where | Control |
|---|---|---|
| the same numbers in every phase, none to 4096; the trap outside | `test_params.cpp`, `params_test.mjs` (wasm) | `param_anywhere` |
| log, hash and picture against the second implementation, natively, Node, workerd, Chromium: 4 lists, 17 bad logs; a room of `rooms.ember` compared after every step there (`steps.txt`) | `vectors.*`, `proof.mjs`, `test_vectors.cpp` | a changed byte |
| every kind of difference, each bit of each number | `test_params.cpp`, `log_test.mjs` | `params_unseen` |
| damaged heads, counts and numbers: 6,000 natively (also under the sanitizers), 100,000 of the 200,000 through the module, each against the second reader | `test_params.cpp`, `log_test.mjs` | a reader without a rule |
| 23 wrong lists in words; the list changed, moved away, read once; memory given back | `params_test.mjs` (wasm) | six loaders without a guard |
| runs with other lists in turns, interpreted and compiled, in a grown memory; `param()` in `@on_draw` alone | all three | `params_shared` |
| two lists, one hash | `test_params.cpp`, `params_test.mjs` | `hash_no_params` |
| one `game.wasm`, two lists, log of one refused with the other | `compiled/params_test.mjs`; three rooms in the proofs of Node, workerd, Chromium; random games read params | |
| the example server: params of another ticket, changed, missing, too many, in another order, cut out of the log | `server_test.mjs` | five servers without a guard |
| the kept sources | `test_kept.cpp`, `compiled/kept_test.mjs` | `kept_dirty`, `kept_any`, `kept_for_good` |
| pictures, steps and starts with nearly no memory | `compiled/kept_test.mjs` | `draw_half_back` |

### 15.3 A second pair of eyes (2026-12-31)

What was attacked: random sequences of starts, steps, pictures, traps, destroyed runs, replays, sources that do not compile, other limits and compiled runs over 32 sources (near the bounds of number and size; two that
differ in one letter; two whose SHA-256 begins with the same four bytes), each run compared after every step with the same run in a process or an instance that had read nothing: 360,000 operations natively, 120,000 of them
under the sanitizers, and 160,000 through the module; with the memory given back in the middle of anything, and with nearly none. Every single limit of seven small games, 5,186 settings each, the first, second and a
later run. 2 million damaged logs against a reader written for it. 10,000 checks
one after another in one isolate: as fast at the end as at the beginning, 16 MiB all the time. The kept sources stay: nothing was found that one run leaves for the next. What was found lies where the memory ends:

| Fault | How it showed | Repair |
|---|---|---|
| giving a kept source back needs memory itself: its tree is taken apart with a list of the nodes still to go, in a destructor | a source with 20,000 numbers in a constant, then runs until the memory is used up: the instance ends, and all its runs with it. Before sources were kept it was an error | each had room for that list beside it (`Reading::spare`), 4 to 17 KB for a game. Gone since 2027-01: the language takes a tree apart without asking for memory (`ast_detail::DeadList`) |
| a picture that traps when there is no memory for the words of the trap left the globals as `@on_draw` had changed them. **Older than this section** | 120 of 1,200 pictures with nearly no memory changed the run: the server would have called it false | `PutBack` in `draw_run`: also on the way of an exception |
| an exception came out of `ew_step` when there was no memory for the line that says so; also older | 122 of 400 runs ended the instance | caught; and 64 KB are held back (`take_air`) and let go when `new` has to say no |
| 1 of 200 starts with too little memory ended the instance while the half read tree was taken apart; also older | 29 of 12,000 | the same 64 KB: 0 of 12,000 |
| a list of params that gives the source's buffer away while it is read | a `TypeError`, and the source's bytes stayed in the engine's memory | the source is looked at last |
| `check_run.mjs` could not take a `game.wasm` from TypeScript | the type of `compiled` was guessed from its default, `null` | its types stand there |

What the runs of a source share is now const by its type but for one thing, the interpreter's decoded code: made from the function alone when it is first called, and only read afterwards.

**Was left in `src/`, repaired there on 2027-01-01** (`tests/no_memory_test.cpp`)**:** the destructor of an expression (`ast_detail::teardown` in `src/ast.hpp`) is `noexcept` and asked for memory. When that very request is the first that fails, in the
middle of reading a source, the instance ended: `ENGINE_STOPPED`, no verdict. It was seen natively with a limit put on by hand, never in the module. And `ListStore::ensure` lost a block when there is no memory for
the note about the old one.
