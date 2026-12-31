# Ember Window

A host for games written in Ember that draws in a browser window of any size and plays the rules in fixed steps. The result of a run depends on the
engine build, the game's source, the seed and the recorded input, and on nothing else: a page records a run, and a server without a screen
plays it again and gets the same score to the last bit. The first user is a browser game whose runs are checked on a server.

- Writing a game: `docs/EMBER_WINDOW.md`. A whole one: `window/sample/arena.ember`.
- The page: `window/host/README.md`. Every call: `window/web/ember_window.d.ts`, `window/web/ember_window_host.d.ts`.
- Numbers, the log, the draw list: `window/core/ember_window.hpp`. Why it is as it is: `docs/planning/plan_EMBER_WINDOW.md`.

## Building

```sh
source /path/to/emsdk/emsdk_env.sh        # Emscripten 6.0.4; also CMake, Ninja, Node 20 or newer
window/tools/build_web.sh                 # about half a minute; writes build_window_web/dist/
```

`dist` holds six files, and copying them is all it takes; nothing of this repository is needed afterwards.

| File | What |
|---|---|
| `ember_window.wasm` | the engine (2.0 MB, 0.6 MB compressed), no game inside |
| `ember_window.mjs`, `.d.mts` | the loader, for browsers, Node and Workers; it imports nothing and loads nothing |
| `ember_window_host.mjs`, `.d.mts` | the browser host: canvas, WebGL2, keys, mouse, sound, the loop. A server never needs it |
| `build.json` | the engine hash, the compiler, size and SHA-256 of every file |

The **engine hash** is the SHA-256 of `ember_window.wasm` with its own 32 bytes set to `EE`. It stands in the file, in `engine.hash` and in every log. Two
builds of the same source with the same compiler give the same file. A log is only taken by the build that made it, so put the same `ember_window.wasm`
on the page and on the server, and keep the old one for as long as runs of it may still arrive. (The loader and the host are not in the hash: they cannot change what a
log is worth. `build.json` has a sum of each.)

## In a page

```js
import { createEngine } from './ember_window.mjs';
import { mountHost } from './ember_window_host.mjs';

const engine = await createEngine({ module: await WebAssembly.compileStreaming(fetch('./ember_window.wasm')) });
const LIMITS = { steps: 3800, workStep: 1000000 };
const run = engine.start({ source, seed, limits: LIMITS, sound: true });       // throws EmberWindowError with diagnostics
const host = mountHost(canvas, run, {
  images: { 'floor.png': picture },
  onFinish: () => send(id, run.takeLog()),                                     // id and seed come from the server, see below; the seed is not sent back
  onError: (e) => console.warn(e.kind, e.text, e.line),
});
```

`node window/sample/serve.mjs` shows the sample. A page can do without the host: `run.step(input)`, `run.draw(alpha, w, h)`.

## On a server

**For games you trust.** The log may come from anyone: a bad one is refused with a reason and cannot crash or hang the engine. The *source* must be your own.
Compiling is one call that nothing can interrupt, and a source of 1 MiB made for it takes many seconds. For games of other people see the last section.

`window/sample/check_run.mjs` is a whole server's part, 50 lines to copy (Node and Workers); its tests attack it. In use:

```js
import { createEngine } from './ember_window.mjs';
import wasm from './ember_window.wasm';                          // Workers; in Node: await WebAssembly.compile(await readFile('ember_window.wasm'))
import { runChecker } from './check_run.mjs';

const engine = await createEngine({ module: wasm });             // once; any number of runs, one after another
const limits = { steps: 3800, logBytes: 65536, workStep: 1000000, workRun: 400000000 };
const server = runChecker({ engine, source, limits });

// GET /begin                      the page starts its run with this seed and { limits: { steps: 3800, workStep: 1000000 } }
return Response.json(server.begin());                            // { id, seed }
// POST /check?id=...              the body is run.takeLog(); refuse what is longer than limits.logBytes before you read it
const a = server.check(id, new Uint8Array(await request.arrayBuffer()));
if (a.verdict === 'counts') save(a.score);                       // the score the server worked out itself
```

**What `engine.replay` checks for you**, whatever bytes come in: the log is whole and written in the one allowed way, it belongs to this build, this source, this seed and
these limits, every record is one a page can make, and playing it reaches `finish()` exactly at its end without a trap. Only then `ok` is true, and only then
do `results` count. A log cannot lie about steps, seed, limits or build and be `ok`.

**What you have to do yourself**, because the engine cannot know it:

| Do | Else |
|---|---|
| Use your own source, limits and seed. Read no score, hash, seed or limit that the page sends. | the page chooses its luck, or the price of your check |
| Give out the seed yourself, just before the run, and take one answer to it (take the ticket out before you play the log, so that two at once count once). | one good run is sent a hundred times, by a hundred players |
| Compare the clock: a page plays 60 steps a second at most, so `steps / 60` seconds must have passed since you gave out the seed; and set an end to how long you wait. | a program tries inputs for a day and sends the best |
| Look at `ok`. `steps`, `results` and `stateHash` are filled in for runs that do not count, too. | a run that was broken off, or trapped, counts |
| Treat `MEMORY` and `ENGINE_STOPPED` as "not checked": once more, then put it aside. Every other reason comes out the same each time. | an honest player is called a cheat, or a log keeps you busy for ever |
| Set `logBytes` and `workRun`, and limit how often one address may ask. | a small log asks for hours of work |
| Never pass `anyEngine`. | a log of another build is played by other rules |

**What a replay does not prove:** that a person gave the input. It proves that this input, played by your rules with your seed, gives this score. A program that plays
well is a good player to the engine; the clock and a fresh seed for each run only make it work in real time.

- `workStep`, `workEntry` and `depth` can change a result, so they stand in the log and must be the same on both sides.
- `steps`, `logBytes` and `workRun` can only end a run early. `workRun` is the price of a replay: 100 bytes of log can ask for every step there is. Take a little more
  than the longest honest run uses (`run.unitsRun()`, `result.units`). A unit took 5 to 6 ns in Node and workerd.
- One call at a time in one instance. An engine that the JavaScript engine stops (its stack was full) replaces itself; the runs it held are lost.
- A server needs `replay` alone. Runs of `start` that are held and not destroyed take the memory (96 MiB for all) from the replays, which then say `MEMORY`.
- `depth` at its most (512) leaves a factor of 2.4 to the end of the stack in Node 22 and 1.5 in Node 20; the default (256) about twice that.

Workers: import the `.wasm` as a module (`"rules": [{ "type": "CompiledWasm", "globs": ["**/*.wasm"] }]`); `window/tests/workers/worker.mjs` has the two addresses above in it. The engine
starts with 16 MiB and never takes more than 96.

## Speed

With the real engine, in Node 22 on a desktop with other work: 0.17 ms a step for 200 moving things, 0.26 ms for a game with 120 enemies and 80 shots, 0.12 ms for
the sample; in workerd 0.18 and 0.28 ms. A run of three minutes is played again in about 1 to 3 seconds. The aim was 0.1 ms: this is an interpreter, and the plan
(section 7) says what would reach it. `node window/tests/speed/run.mjs` measures again.

## Tests

```sh
cmake -G Ninja -S window -B build_window && cmake --build build_window && ctest --test-dir build_window -R '^window_' --output-on-failure
export EW_DIST=$PWD/build_window_web/dist
node window/tests/contract/const_test.mjs && node window/tests/contract/make_vectors.mjs --check
node window/tests/wasm/run.mjs          # the module and its loader
node window/tests/host/run.mjs          # the host without a browser
EW_WRANGLER=.../node_modules/wrangler node window/tests/workers/run.mjs       # workerd; needs Node 22 (EW_WRANGLER_NODE)
HS=/usr/bin/chromium node window/tests/browser/run.mjs                        # Chromium
```

`window/tests/sample_run.txt` is a run that was played in the sample's page with real events; the native core, Node, workerd and Chromium all play it again to the same
state hash. When `arena.ember` changes, make it anew: `HS=... node window/tests/browser/play_sample.mjs window/tests/sample_run.txt`.
`window/tests/steps.txt` is stricter: two games made of everything the language has, compared in the same places after every step, alone, drawn and heard beside
another run, after a trap, and in a memory that has grown. When one of them changes: `node window/tests/wasm/make_steps.mjs`.

## Games of other people

`start` and `replay` compile the source, and compiling cannot be stopped from inside. Refuse more than 64 KiB (each of 33 sources made to hurt the compiler then took
under a second), and call the engine in something that can be stopped from outside: a Web Worker, a Worker with a CPU limit, a process. A game cannot reach the page, the network, the
clock or a file; what it can do is use time and memory, up to the limits.
