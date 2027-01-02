# Ember Window: games compiled ahead of time

The developer turns the source of a game into a `game.wasm` once, puts it beside the engine on the page and on the server, and hands both modules to the engine. The calls, the logs, the
results, the traps, the work units and the state hash stay what they are. Only the time changes.

- **Status:** planned, proved and running on `feat/ew-compiled` (2026-12-31, from the finished `feat/ember-window`). What is here is more than a sketch: engine, compiler, loader, command,
  types, README and tests are in place and green on one machine. Section 9 says what a builder still has to do, section 10 what is open.
- **Contract:** the part "a game compiled ahead of time" of `window/core/ember_window.hpp` (notes, area, C interface, the one import), `window/web/ember_window.d.ts` (`compiled` in `StartOptions`
  and `ReplayOptions`, the code and the diagnostic kind `compiled`), `window/web/ember_window_compile.d.ts`. Where this plan and the header differ, the header is right.
- **Not touched:** `src/`, `console/`, `extensions/`, `web/`, the root `CMakeLists.txt`. No change there was needed; the console's two input hashes are the committed ones.
- Reasons for the host as a whole: `plan_EMBER_WINDOW.md`. Its section 7 is where this begins.

## 1. What came out

Node 22 and workerd on a Ryzen 7 7700X with little other work, the best of many (`node window/tests/speed/run.mjs`; a report, never a verdict):

| | interpreted | compiled | |
|---|---|---|---|
| 200 movers, a step, Node | 0.163 ms | **0.0009 ms** | 180 times |
| game with 120 enemies and 80 shots, a step, Node | 0.257 ms | **0.0019 ms** | 130 times |
| the same two, workerd | 0.190, 0.283 ms | **0.0018, 0.0032 ms** | 90 to 100 times |
| the sample's played run (3,266 steps, 54 s) checked, Node | 370 ms | **5.6 ms** | 66 times |
| the same, workerd | 394 ms | **6.8 ms** | 58 times |
| the first check in a new process (Node) | 465 ms | **42 ms** | 11 times |

About 2 ms of every check of the sample, and about 35 ms of the first one in a process, are the engine reading the source (lexer to `sema`), which it still does (section 3.2). A room of
30 seconds that cost a second then costs a few milliseconds, or some 40 when the isolate is new.

| Size | before | now |
|---|---|---|
| `ember_window.wasm` | 1,982,610 (611,916 compressed) | 1,986,942 (615,882) |
| `ember_window.mjs` | 24,217 (8,573) | 30,875 (10,414) |
| `game.wasm` of the sample, the two speed games | | 66,011, 7,179, 2,591 |
| `ember_window_compile.wasm`, only for the developer | | 2,275,764 (695,241) |

**Sameness, looked at after every step** (status, units of the step and of the run, state hash, results, messages, trace, sounds, every seventh step the picture, then the log and both ways of playing it
again): the sample's played run from `window/tests/sample_run.txt`, ending in the hash that stands there; both speed games; the two games "made of everything the language has" (`numbers`, `texts`)
with their lambdas, `try` and `throw` replaced by plain lines. In Node 22, Node 20, workerd (each `game.wasm` a static module) and Chromium, with one engine and with two. Further, at nine limits each: 687 programs of `tests/lang`
(584 of them can be compiled; 5,241 plays, 1,598 stopped by a trap inside) and 3,549 random programs of `tools/fuzz/gen.py` (2,842; 25,577; 12,242): **no difference**.

## 2. Where the emitter runs

**In a second module, `ember_window_compile.wasm`, that only the developer needs.**

The frontend, the lowering and the emitter are one library already; the engine leaves the emitter out because nothing calls it. Both ways were built and measured: with the emitter the engine
grows by 275 KB, 74 KB compressed, 12 % more for every player and every isolate, for something neither ever uses. Without it, by 2.2 KB. So:

- `ember_window_compile` in `window/CMakeLists.txt` is `window/core/*.cpp` and `window/compile/*.cpp`, the same flags, the same libraries. It has two functions more than the engine: `ew_compile`, `ew_module`.
- What binds the two: `stamp_hash.mjs IN OUT ENGINE` puts the **engine's** hash behind the compiler's mark, not its own. `compileGame` compares it with the engine beside it and refuses two files of
  different builds. The addresses are asked from the real engine (`ew_game_places`), because the two modules are linked differently.
- The same source and build give the same bytes, and two builds in different folders the same two modules (compared; in the CI job too).

Not taken: a tool that needs this repository (the developer has only the built folder); compiling in the page (12 % again, and Workers cannot).

## 3. How it runs beside the engine

### 3.1 Memory

The emitter writes absolute addresses into the code (`WasmEmitOptions::Memory::Imported`). So there is **one area of 2 MiB at a fixed place in the engine's memory** (`g_area`, not in the file), the same in every
instance of a build:

```
area + 0    the trap's number, 64 bytes           (WasmEmitOptions::trap_addr)
     + 64   the shadow stack: local arrays and structures, exactly as much as the game can need
     ...    its texts                              (rodata_base)
     ...    its globals                            (globals_addr)
```

The work counter and the depth limit are not in it: they are the fields of one static `context_t`, so the natives charge the very number that the compiled code compares. The sample uses 24 KB of the
area, `texts` 27 KB.

- **Any number of runs.** One compiled run lies in the area; the others keep their globals in their own `EwRun::store`. `block(run)` in `window_game.cpp` moves a run in when it is called, hashed or drawn, and
  the one that was there out: two copies of a globals block, and nothing at all while the same run goes on. Every place in the core that touches the globals goes through `block()`. A compiled run always sees its globals at the same
  address, also in slices that point into them, so nothing has to be corrected.
- **Lists and maps** lie on the engine's heap as before, one `ListStore` a run. The language finds the store of a list by the *address* of its place (`ListStore::find`), and that is now the same
  for all compiled runs. The core's own wrappers of those natives (they were there for `@on_draw`) ask the run that is playing instead; the operation is the language's. Both ways use them.
- **`game.wasm` holds no data and writes nothing when it is instantiated.** The emitter would put texts into data segments, and starting a second game would then have overwritten the
  first in the middle of its run. `compile_module` takes the data section out and puts the texts into the notes; the core copies them in when it moves a run of another game in.
- **Growth** of the memory changes nothing for the game: it imports the memory itself. Tried with lists that grow inside a step, 16 to 64 MiB.
- **One instance for each pair of engine instance and module**, made at the first use. The engine keeps at most eight that no run uses (a server that compiles `game.wasm` anew for every request must not
  fill the memory). After a crash the new engine instance makes its own.
- A held compiled run takes a third to two thirds of the memory of an interpreted one (the sample: 198 instead of 56 in 96 MiB), because it keeps no lowered code. (Since runs of one source share what was read from it, both are a small part of that: `plan_EMBER_WINDOW.md`, section 15.1.)

Not taken: an engine instance for every run (16 MiB each, and a Worker has 128); a base register instead of addresses (a change of the emitter, and slower code); copying the globals in and out at
every call (the copy would cost more than the step).

### 3.2 What the engine still does with the source

(Since then the engine keeps what it has read between the runs of one source: `plan_EMBER_WINDOW.md`, section 15.1. The sentence on the first time stays true.)

Everything up to and without the lowering: it needs the types of the globals for the hash, their start values, the places of the lists, the signatures, the warnings. That costs 2 ms for the sample's 32 KB,
35 ms the first time in a process. It is also the reason that a compiled game cannot have other rules for its state than an interpreted one: there is one reader of both.

### 3.3 The call

`run_call` branches once: `run_compiled` sets the same context, the same phase, the same scopes, and calls `ew_game_call(number, slot, &trap)`. That is **a seventh import**, `ember_window.game_call`, and it cannot be
avoided: a trap of WebAssembly cannot be caught by WebAssembly, only by JavaScript. The loader (`callGame`):

| What comes out of the game | Answer |
|---|---|
| nothing | 0 |
| `unreachable` behind a number at `trap` | 1: a trap of the game; reason, text, line and column are looked up in the notes |
| a C++ exception of a native (no memory) | thrown on as it is, through JavaScript into the core's own `catch` |
| anything else (the stack of the JavaScript engine is full, a fault of the compiled code) | 2, and the instance is given up as after any crash: `ENGINE_STOPPED`, no verdict |

The natives are taken from the engine's own table of functions (`__indirect_function_table`, `ew_native(name)`), so a call from the game goes straight into the engine without JavaScript between.

## 4. How a `game.wasm` is bound

The custom section `ember_window.game` (layout in the header) holds the engine hash, the SHA-256 of the source, addresses and sizes, the least and the most `limits.depth`, the three functions, and for each place
that can trap its reason, text, line and column. The core reads and checks it (`ew_game`, `ew_game_misfit`), before every start and replay:

| Refused, code `compiled` | Sentence |
|---|---|
| another source, by one byte | "this game.wasm was made from another source; make it again with ember_window_compile.mjs" |
| another build of the engine | "... was made for another build of the engine (ember_window.wasm); ..." |
| a depth it was not made for | "compiled, this game needs limits.depth of at least 9, and 8 was given" |
| cut, damaged, another module, the section taken out by a bundler; the globals or functions are not those of the source | a sentence each |

The notes end in a SHA-256 of themselves, so a changed byte in them is refused too (before the review 41 of 518 changed bytes of a small game's notes gave another game without a word). **A changed byte in the code cannot be
seen**: the engine is handed the finished module, never its bytes. Of 634 changed bytes of code 369 made no module, 91 were refused or stopped the engine, 73 changed nothing and 101 gave another game. What carries files from the
developer to the server has to keep them as they are; the README says so.

- `replay` **throws** here, like for any wrong argument. It must never become a reason: it is the server's mistake and would refuse honest players.
- The other limits need no check. Budgets are set by the host at each call and are not in the code.
- **What a server must trust.** The hashes keep the developer from mixing up files. They are no signature: whoever writes a `game.wasm` by hand can write them too, and code that has the engine's memory can
  write any result into it. So `game.wasm` is trusted like the Worker's own code, comes from the developer's own build and never from a player. It cannot do more than falsify runs: it gets the memory and
  the natives and nothing else, no page, no network. (Workers hand over only the finished module, not its bytes, so the engine could not work out a hash of the code even if it wanted to.)
- What a player does with *his* `game.wasm` in his own browser matters as little as what he does with the interpreter there: the server plays the log again.

## 5. Sameness with the interpreter

Both take the same lowered code (`lower_function`, no optimisation passes on either side), and the emitter follows the interpreter operation by operation (`plan_WASM_BACKEND.md`).

| What | How it is the same | Looked at by |
|---|---|---|
| work units | the same `BudgetCheck` costs from the lowered code, the same charge at a function's entry, natives charge the same counter | every proof, after every step |
| budget of a step, `@entry`, a picture, the run | the counter is compared at the same places | `limits`: 342 limits, 260 of them ending inside a step |
| traps | the emitter's text, line and column in the notes; what a native says comes from the native | `traps`: 18 kinds; the corpora |
| depth | with recursion, or a chain of calls longer than the usual limit of 256: the same check at the same calls, the limit read when the game runs. Without: no checks, and a least `limits.depth` (longest chain + 3), below which it is refused | `limits`: 13 depths; `chains` |
| texts of the source that a function writes into | the interpreter makes a fresh copy each time the line is reached. The emitter leaves it out only where nobody writes, and looks into every type for that (`lit_copy` and `holds_text` in `src/thin_emit_wasm.cpp`) | `texts` |
| the words of a trap | they come from the notes; a function has the name the interpreter gives it, and a text ends at its `\0` as there | `words` |
| function values | a `br_table` over the functions of that shape | `numbers`, `texts`, corpora |
| lists, maps, texts | the same natives; elements by the published address | `texts`, corpora |
| floats | the same WebAssembly operations; `sin`, `pow`, `fmod` and the like are the engine's own functions, also for `%` on floats | `numbers` |
| bits of a NaN | not the same and not to be seen: the hash and `f64_bits` have one pattern for all, structures cannot be compared, a conversion gives 0 | `numbers` makes them in four ways |
| `@on_draw` | the core copies `block()` and the lists' memory before and after, whoever draws | the pictures in every proof |
| natives by phase | the natives ask when they run | `traps` |
| state hash, also after a trap | one function for both; stores happen in the same order | every proof |

**Refused when it is made**, each place with its line, kind `compiled`, exit code 3; the game then runs on the interpreter as it is:

| What | Why |
|---|---|
| `throw`, and in a game that throws also `try`, `catch` and a `defer` in a block that calls a function (the lowering makes a `try` of it, so that the deferred line also runs when the function throws) | the emitter has no code for them. Since 2027-01 a game in which nothing can throw has its `try` and `defer` compiled: no handler is ever used there, only their number counts (256 open ones are the limit, as everywhere) |
| lambdas as values | the same. A named function with `&` works |
| recursion in functions with very many variables | see below; first the allowed depth sinks, and the command says so |
| globals, texts and stack over 2 MiB; a call through a handle that may reach more than 256 functions; an empty structure as a parameter | rare: one of the 687 programs of `tests/lang` with a pointer, one with empty structures |

A refusal without a line names the function.
`yield`, `new` and `delete` are refused by Ember Window anyway.

**The stack of the JavaScript engine** is the one thing that compiled code uses in another way: its baseline compiler gives every variable 8 bytes, where the interpreter needs 0.8 to 1.2 KB a level whatever the function.
`need_of` in `window_compile.cpp` counts it: functions that cannot come back to themselves once along the dearest path, the others for every level. 512 KiB are allowed (Node and Chromium have 984); from that comes the
most `limits.depth`, 512 for ordinary functions, 160 to 200 for one with 40 variables and long sums. Measured with `--liftoff-only`, the worst case: 544 bytes a level where 704 were counted, 788 of 944, 660 of 672, 1,938 of 2,064, always less.
The shadow stack is counted in the same way, since the emitter would take its largest frame for every level.

**One side compiled, the other interpreted?** Yes. The log does not say how it was played and is the same byte for byte; `kLogFlagCompiled` stays reserved and refused. A flag would be a second way to write the same run and
would tempt a server to believe it. A server that wants to be sure of the compiler can play one run in a hundred both ways and compare `stateHash` and `units`.

## 6. JavaScript

One option, `compiled`, a `WebAssembly.Module`, in `start` and `replay`; left out or null is the interpreter. One error code more, `compiled`; one kind of diagnostic more. The interface version is 2, so that an old loader and a new
module (or the other way round) say so. Nothing is compiled at run time.

```sh
node ember_window_compile.mjs game.ember game.wasm --check run.log     # 0 made, 1 the source or a file is wrong, 2 usage, 3 only for the interpreter
```

The command needs `ember_window.wasm` and `ember_window_compile.wasm` beside itself and nothing else (tried in a folder with these three files). Before it writes the file it plays 600 steps both ways and compares after each, then every log of `--check`.
The same as a function, for a build script: `compileGame({ engine, compiler, source })`, `sameBothWays(...)`.

`ember_window.mjs` is made of three files now (`window/web`): `ember_window_module.mjs` (an instance and what lies beside it, shared with the command), `ember_window_engine.mjs`, and the entry.

## 7. Safety

- **A log** is as harmless as before: nothing in its reader changed, and it is read before the game is touched.
- **A source.** The interpreter does not check every address; it checks what the lowered code tells it to: an index against a length (`BoundsCheck`), a divisor, a call target, the budget, the depth. The compiled code has the same checks at the
  same places, and works out addresses in the same way. What the interpreter has on top is for lowered code that is broken (a slot outside its frame), and there the emitter refuses to compile. Two real differences: a fault of the *emitter*
  could write into the engine's memory, as a fault of the interpreter could; and local arrays lie one behind the other in the area instead of in pieces of the heap. Against the first stand the comparisons of section 1.
- **An endless loop** ends at the budget, as before; 1,000,000 units are now 0.05 ms instead of 5. `workRun` keeps its meaning, a server pays less for it.
- **Compiling a hostile source** happens on the developer's machine, with his own source.
- The sandbox is the same: the module gets the memory and the engine's natives. The loader refuses an import that is anything else, by name.

**Found on the way and mended:** when the engine had no memory for something other than a list (a trace, the interpreter's own frames), an *interpreted* run ended with `TRAP`, "budget exceeded: interpret_thin: host exception: std::bad_alloc": a
verdict on an honest player. It is `MEMORY` now, on both ways (`memory` in the tests, with its control).

## 8. Tests

`node window/tests/compiled/run.mjs [part...]`, about three minutes (the last line counts the checks). `ew_faults.wasm` beside `dist` is the engine with the switches of `EW_TEST_FAULTS`: a `game.wasm` runs nowhere but in WebAssembly, so its guards can only be taken away there.

| Part | What | Controls |
|---|---|---|
| `made` | no data, no memory of its own, only allowed imports; the same bytes twice; no path of the machine | |
| `proof` | section 1, five games, one engine and two | a number changed; two calls exchanged; a statement that changes only the work |
| `traps` | 18 kinds, words, line, state | the same trap one line further down |
| `limits` | budgets of a step, `@entry`, the run, a picture; depths | not all and not none of them may stop the run |
| `turns` | 7 runs of four games in turns, drawn, ended and begun anew, in a grown memory; growth inside a step; 300 runs, 400 modules, the memory stands still | the globals are not exchanged; the texts are not put in |
| `wrong` | every refusal of section 4, `replay` throws | the check taken away: another game |
| `memory` | a native without memory is no verdict | the exception taken for a trap |
| `refused` | `try`, `throw`, lambda with their lines; the interpreter still plays them | |
| `stack` | 7 kinds of recursion at the greatest depth, baseline code only and optimised code only, in 700 KB | four times the levels: the engine is stopped, and says so |
| `texts`, `words`, `views`, `chains` | what the first review found (section 12) | a compiler (or engine) without each of the repairs |
| `random` | 150 random games with lists, maps, texts, bounded lists, enums with values, function values, views, natives, `@on_draw` and an input of their own (`gen_games.mjs`; `EW_GAMES=N`, `EW_GAMES_SEED`), six limits each; eight in turns in one engine; every single limit of work for six | the globals are not exchanged (`game_stays`); a compiler that does not see texts in structures |
| `corpus` | `tests/lang`; `EW_FUZZ=N` random programs | at least 500 must have been compared, some must have trapped |
| `command` | exit codes, messages, `--check`, files of different builds | |
| `workers`, `browser` | the proof in workerd and Chromium, and equal to Node's | |

Natively (`ew_core_test`, also under ASan and UBSan): making modules, and 20,000 damaged notes. `.github/workflows/ci.yml`, job `window`, runs all of it.

## 9. Work for the builder

What is here was written in one go by the one who planned it, so the first step is a second pair of eyes. The contract files (`ember_window.hpp`, the `.d.ts`, `ember_window_const.mjs`) stay as they are unless a step finds a fault in them.

1. **Review** `window/core/window_game.cpp`, `window/compile/window_compile.cpp`, the wrappers in `window_natives.cpp`, `callGame`, `game` and `call` in `ember_window_module.mjs`. Questions to bring: is there a place that touches `store` without `block()`? Can a run be
   destroyed, or a game let go, while it lies in the area? Is `need_of` never too small? *Test:* a fault for each answer that is not obvious.
2. **The exception of a native in every place.** `memory` runs in Node only. Let the Worker and the page have `ew_faults.wasm` too and do the same there. *Files:* `tests/compiled/worker.mjs`, `page.html`, `workers_test.mjs`, `browser_test.mjs`. *Control:* `host_exception_traps`.
3. **The host and the sample.** `window/sample/index.html` takes `game.wasm` when the server has one and says which it was; the replay at the end both ways, with the time of each. `build_web.sh` does not make it (dist holds no game); `serve.mjs` may. *Test:* `tests/browser`, the sample's
   played run in the page, compiled, ending in the hash of `sample_run.txt`; the nine windows of T2 once with a compiled game. *Control:* as T2.
4. **The example server.** `tests/wasm/server_test.mjs` once more with `compiled`; a stale `game.wasm` must be an exception of the server and no verdict. *Control:* a server that turns it into `refused`.
5. **The nightly fuzz.** `EW_FUZZ=3000` with the day as the seed in `.github/workflows/fuzz-nightly.yml`. *Control:* `FUZZ_PERTURB`-like: a `game.wasm` with one operation changed must be found.
6. **A generator for what `gen.py` does not write:** lists, maps, texts, natives, `@on_draw`. A page of code around the pieces of `texts.ember`. *Control:* the fault `game_stays`.
7. **Firefox by hand** (`tests/browser/firefox.mjs`): the proof, and the depth: its stack is another.
8. **A person** makes a `game.wasm` with nothing but `dist` and the README, on Windows too (the command is started by its file name).

After each step: `window/tests/wasm/run.mjs`, `compiled/run.mjs`, `host/run.mjs`, `workers/run.mjs`, `browser/run.mjs`, the native tests, `tools/console_inputs_hash.sh`.

## 10. Open

- **The first check in a new isolate** costs about 40 ms (Node), nearly all of it reading the source with cold code. (Since then: a warm-up while the isolate starts takes that away from the first request, `plan_EMBER_WINDOW.md`, section 15.1.) The notes could carry what the core needs from it (types, start values, places). That would make a second way of building a run, which has to be held equal
  to the first; worth it only if somebody measures it as a burden. Until then: one engine for all requests of an isolate, as the README says.
- **`try`, `throw` and lambdas** need code in `src/thin_emit_wasm.cpp`, and with it new web modules of the console. Fifteen per cent of the programs of `tests/lang` and a fifth of the random ones stay on the interpreter for them. The owner decides; the refusal has its line and its reason
  until then.
- **Production Workers.** Looked at in workerd through `wrangler dev`, not on Cloudflare's machines. The one thing to look at there: that the custom section is still in the module after the upload (if not, it is refused in words, and nothing is played wrongly).
- **Bundlers** that run `wasm-opt` or strip custom sections make the same refusal. The README could name the switches once somebody meets one.
- **The same fault in the console's carts** (read in the code, not tried with a cart)**.** What section 12 calls 1 lies in `src/thin_emit_wasm.cpp` (`lit_copy`), which the console uses too: a cart that writes into a text inside a structure changes the text for good. It
  cannot be mended without `src/`; the owner decides. The one line it needs: where the emitter asks whether an argument is a view of bytes, look into structures, enum values and lists of views as `Texts::in` in
  `window_compile.cpp` does.
- The JavaScript engine's stack was measured in V8 of Node 20 and 22. For Firefox and Safari the bound is an assumption (step 7).
- Checking runs is now so cheap that the *requests* cost more than the runs: limits on how often one address may ask matter more than `workRun`.

## 11. Builder's progress (2026-12-31)

(Before the review of section 12.)

Steps 2, 3, 4 and 5 of section 9 are done; `compiled/run.mjs` has 114 checks (parts `server` and `sample` are new). A native without memory runs in Node, workerd and Chromium through `tests/compiled/memory.mjs` (control: `host_exception_traps`). The sample's page takes `sample/game.wasm` (`serve.mjs` makes it) and says whether it played compiled; tested with a right and a stale module. The example server is tested with a game.wasm, and a stale one is an exception of the server (control: a server that turns it into `refused`). `fuzz-nightly.yml` has the job `fuzz-window-compiled` (3000 random programs, the day as the seed); the corpus sweep has a control with one number changed. Still open: steps 1 (second reviewer), 6, 7, 8.

## 12. What the first review found, and what became of it

The one who reviewed had not planned or built it. He wrote his own comparison and his own generator of games before he read the builder's tests, and looked for differences in what the emitter leaves out.

| | Found | Repaired | Test, control |
|---|---|---|---|
| 1 | **A text of the source inside a structure, an enum's value or a list of texts, given to a function that writes into it, was written into the game itself**: the next call, the next step and the next run of the same page found the changed text. A page that had played before would have been told by the server that it lied. | the compiler looks into every type and marks such functions, so that the emitter copies (the first version of this kept half an answer for structures that hold views of each other; found by reading it again). Since 1.2 the emitter itself does it, for the console's compiled games too, and the work-round here is gone | `texts`, `texts_unseen` (the emitter's own switch 23) |
| 2 | **`<` and `>` between two texts (or any comparison of two other views) compare addresses.** Page and server could play two different games, *also without a `game.wasm`*: a fault of Ember Window as a whole. | refused with its line when a source is compiled, by the core. Since 2027-01 the language does it: two texts are compared by their letters with every sign, two other views or lambdas are refused | `views`, `views_compare` |
| 3 | A trap called a function `'@0'` instead of `'setup'`, `'q::g'` instead of `'g'`, and an assert's text with a `\0` came out longer | names and words of the interpreter | `words`, `other_names` |
| 4 | A changed byte of the notes was taken: another text, another line, other globals | the notes end in a sum of themselves | `wrong`, `game_sum_unseen` |
| 5 | `--check` with a log of another source said "the same ... in 1 played run", though nothing had been played | it is an error, and nothing is written | `command` |
| 6 | The command could not make a game whose functions allow fewer than 256 levels: it tried 256 and gave up | it plays with the depth that the game allows | `command` |
| 7 | `game.wasm` was written over the source when both names were the same | refused | `command` |
| 8 | A chain of more than 253 functions made a `game.wasm` that no usual limit could use | it keeps its depth checks | `chains`, `long_chains` |
| 9 | A function with a thousand branches (in Node 20 with 250 loops) stopped the compiler with "Maximum call stack size exceeded" | the command compiles it in a thread with 64 MB of stack (an ordinary thread's 4 MB were not enough in Node 20); `compileGame` says what to do | `command` |
| 10 | `defer` was refused with words about `try`; `resize()` of floats with "overlapping frame slots at offset -56", line 0 | words, line, and the function's name | `words` |
| 11 | The example server had already spent the player's ticket when its own `game.wasm` was stale: the second try was "refused" | the ticket is put back | `server` |

What else was looked at, after the repairs without a difference: 98,000 random games of `gen_games.mjs` (557,000 plays, 4.6 million steps, more than two in five ended by a trap or a limit); the programs of `tests/lang` with a few random changes each (173,000 plays);
60 random players of the sample, step by step; recursion in random graphs of functions with arrays and structures down to the greatest depth (3,455 plays, also with baseline code and a smaller stack); every native in every phase with ordinary and extreme arguments (3,003 plays); every operation and conversion of every type of
number on its edges, every function of mathematics on 31 special numbers and all pairs of them (388 games); every single limit of work from 1,000 up for 134 random games (162,176 plays, 626 places); 160,000 random actions (start, step, draw,
replay, end, a wrong module) on 41 random games in one engine; the engine's memory filled by lists; `try`, `throw` and lambdas put into 279 random games: always refused, with the right line.

Steps 1, 6 and 7 of section 9 are done with this. In Firefox 128 the games give what they give in Node, and seven kinds of recursion end at the greatest depth in a trap of the game, in a page and in a Web Worker (in Chromium and workerd
too). **Step 8, a person, also on Windows, is open.** From the built folder and the README alone a game of rooms with 100 enemies and 100 shots was written, compiled, played in a page in Chromium and checked by a Worker (workerd) and by
Node 20 and 22. It looks at every pair (a million units of work a step), which the interpreter cannot carry: 12.4 ms a step; compiled 0.036, 340 times less; a room of 30 seconds is checked in 65 ms in Node and in 115 ms in workerd, with the request.
