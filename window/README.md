# Ember Window

A host for games written in Ember that draws in a browser window of any size and plays the rules in fixed steps. The result of a run depends on the
engine build, the game's source, the seed and the recorded input, and on nothing else: a page records a run, and a server without a screen
plays it again and gets the same score to the last bit. The first user is a browser game whose runs are checked on a server.

**What a project needs:** the six files of `dist` (below), this page, `docs/EMBER_WINDOW.md` (how to write a game: the language, every function, the keys) and, for the page,
`window/host/README.md` (the browser host). Nothing else of this repository. Names that begin with `window/` or `docs/` are places in it, for whoever works on the engine: a whole game is
`window/sample/arena.ember`, the numbers and the log's bytes are in `window/core/ember_window.hpp`, the reasons in `docs/planning/plan_EMBER_WINDOW.md`.

## Building

```sh
source /path/to/emsdk/emsdk_env.sh        # Emscripten 6.0.4; also CMake, Ninja, Node 20 or newer
window/tools/build_web.sh                 # about half a minute; writes build_window_web/dist/
```

`dist` holds six files for the page and the server, and copying them is all it takes; nothing of this repository is needed afterwards. Three more are for
your own machine, to make a game faster ("Compiled ahead of time", below).

| File | What |
|---|---|
| `ember_window.wasm` | the engine (2.0 MB, 0.6 MB compressed), no game inside |
| `ember_window.mjs`, `.d.mts` | the loader, for browsers, Node and Workers; it imports nothing and loads nothing |
| `ember_window_host.mjs`, `.d.mts` | the browser host: canvas, WebGL2, keys, mouse, sound, the loop. A server never needs it |
| `build.json` | the engine hash, the compiler, size and SHA-256 of every file |
| `ember_window_compile.mjs`, `.d.mts`, `ember_window_compile.wasm` | the command that compiles a game ahead of time; no page and no server ever loads it |

The **engine hash** is the SHA-256 of `ember_window.wasm` with its own 32 bytes set to `EE`. It stands in the file, in `engine.hash` and in every log. Two
builds of the same source with the same compiler give the same file. A log is only taken by the build that made it, so put the same `ember_window.wasm`
on the page and on the server, and keep the old one for as long as runs of it may still arrive. (The loader and the host are not in the hash: they cannot change what a
log is worth. `build.json` has a sum of each.) The same goes for the game: its source is compared **byte for byte**, so give both sides the same file; a line end or a byte order mark that a tool
changed on the way is another game (reason `SOURCE`).

## In a page

```html
<canvas id="game" style="width: 100%; aspect-ratio: 16 / 9; outline: none"></canvas>
```

```js
import { createEngine, EmberWindowError } from './ember_window.mjs';
import { mountHost } from './ember_window_host.mjs';

const engine = await createEngine({ module: await WebAssembly.compileStreaming(fetch('./ember_window.wasm')) });    // once for the page
const source = await (await fetch('./game.ember')).text();
const { id, seed } = await (await fetch('/begin', { method: 'POST' })).json();                                      // from the server, see below
const LIMITS = { steps: 3800, workStep: 1000000 };

let run;
try { run = engine.start({ source, seed, limits: LIMITS, sound: true }); } catch (e) {
  if (e instanceof EmberWindowError) for (const d of e.diagnostics) console.error(`${d.line}:${d.column} ${d.text}`);
  throw e;
}
const host = mountHost(document.getElementById('game'), run, {
  images: { 'floor.png': picture },                                            // what the game asks for with image("floor.png", 1): an <img> that is loaded, at most 256 x 256
  onFinish: async () => {
    const answer = await fetch('/check?id=' + id, { method: 'POST', body: run.takeLog() });
    show(await answer.json());
  },
  onFocus: (yes) => { hint.hidden = yes; },                                    // "click to play"
  onError: (e) => console.warn(e.kind, e.text, e.line),
});
// another game, or the page goes on to something else: host.destroy(); run.destroy();
```

- **The canvas** has the size that CSS gives it, and the picture is as sharp as the screen. Keys go to the game while the canvas has the focus: a click gives it, or `host.focus()`.
- **One engine** is enough for a page, for any number of runs one after another or side by side. Destroy a run that is over: each holds about a megabyte.
- **The server of the page** has to send the `.wasm` as `application/wasm`; else `compileStreaming` refuses it, and `WebAssembly.compile(await (await fetch(url)).arrayBuffer())` takes it. A
  `Content-Security-Policy` needs `'wasm-unsafe-eval'` in `script-src`.
- **Bundlers** take the two `.mjs` files as they are. The `.wasm` is an address to them: `import url from './ember_window.wasm?url'` in Vite, `new URL('./ember_window.wasm', import.meta.url)` in most.
- **TypeScript** finds the `.d.mts` files by itself. Two things to know: since TypeScript 5.9 `fetch` wants `run.takeLog().slice()` as its body (the types say `Uint8Array`, which now may also mean
  shared memory), and an `import` of a `.wasm` needs a line of your own: `declare module '*.wasm' { const module: WebAssembly.Module; export default module; }`.
- A page can do without the host: `run.step(input)`, `run.draw(alpha, width, height)`; so do tests in Node (section 9 of `docs/EMBER_WINDOW.md`).

## On a server

**For games you trust.** The log may come from anyone: a bad one is refused with a reason and cannot crash or hang the engine. The *source* must be your own.
Compiling is one call that nothing can interrupt, and a source of 1 MiB made for it takes many seconds. For games of other people see the last section.

The file `check_run.mjs` below is a whole server's part, to be copied (Node and Workers); its tests attack it. In use:

```js
import { createEngine } from './ember_window.mjs';
import wasm from './ember_window.wasm';                          // Workers; in Node: await WebAssembly.compile(await readFile('ember_window.wasm'))
import { runChecker } from './check_run.mjs';

const engine = await createEngine({ module: wasm });             // once; any number of runs, one after another
const limits = { steps: 3800, logBytes: 65536, workStep: 1000000, workRun: 400000000 };
const server = runChecker({ engine, source, limits });           // and compiled: game, see "Compiled ahead of time"

// POST /begin                     the page starts its run with this seed and { limits: { steps: 3800, workStep: 1000000 } }
return Response.json(server.begin());                            // { id, seed }
// POST /check?id=...              the body is run.takeLog(); refuse what is longer than limits.logBytes before you read it
const a = server.check(id, new Uint8Array(await request.arrayBuffer()));
if (a.verdict === 'counts') save(a.score);                       // the score the server worked out itself
```

<details><summary><code>check_run.mjs</code>, the whole file (in the repository: <code>window/sample/check_run.mjs</code>)</summary>

```js
// check_run.mjs - what a server does with a run that a page sends: a whole example, to be copied. It works in Node and in Workers and imports nothing; `engine` is what
// createEngine of ember_window.mjs gives. The page gets { id, seed } from begin() before it starts the run, plays with that seed, and sends the id and run.takeLog().
// tests/wasm/server_test.mjs attacks it, and takes each of its guards away once to see that it is missed.
const STEPS_PER_SECOND = 60;

/**
 * source, limits: the server's own, never the page's. limits: workStep, workEntry and depth as the page uses them; steps, logBytes and workRun a little more than the
 * longest honest run needs. compiled: the game.wasm of this source, if you have made one (it only makes the check faster). mostMs: how long after begin() a run may come in: the longest game and a pause, not a day, because until then a program can look for the best
 * input to the seed. tickets: here in memory; with several servers a table that can take an entry out in one step (a Durable Object, DELETE ... RETURNING).
 */
export function runChecker({ engine, source, limits, compiled = null, mostMs = 15 * 60000, now = Date.now, tickets = new Map() }) {
  const refused = (why) => ({ verdict: 'refused', why });
  return {
    /** A new run: the seed comes from here and is good for one answer. Limit how often one player may ask. */
    begin() {
      for (const [id, t] of tickets) { if (now() - t.at <= mostMs) break; tickets.delete(id); }              // (a Map keeps the order: the oldest come first)
      const id = crypto.randomUUID(), seed = crypto.getRandomValues(new Uint32Array(1))[0];
      tickets.set(id, { seed, at: now(), stopped: 0 });
      return { id, seed };
    },
    /** log: a Uint8Array. Do not read more than limits.logBytes from the request in the first place. Gives verdict 'counts' with the score, 'refused', or 'later'. */
    check(id, log) {
      const t = tickets.get(id);
      if (!t) return refused('no such run, or it was answered already');
      tickets.delete(id);                                                       // taken out first: the same run sent twice at once counts once
      const waited = now() - t.at;
      if (waited > mostMs) return refused('too late');
      if (!(log instanceof Uint8Array)) return refused('no log');
      let r;                                                                    // the server's seed: a log of another one is refused as SEED
      try { r = engine.replay({ source, seed: t.seed, limits, log, compiled }); } catch (e) { tickets.set(id, t); throw e; }     // your own mistake (a game.wasm that is not this source's): the run may come again
      if (r.reasonName === 'MEMORY' || r.reasonName === 'ENGINE_STOPPED') {     // no verdict on the player: once more, but not for ever
        if (++t.stopped > 1) return refused('could not be checked');            // (keep such a log and look at it)
        tickets.set(id, t);
        return { verdict: 'later' };
      }
      if (!r.ok) return refused(r.reasonName);
      if (r.steps / STEPS_PER_SECOND > (waited / 1000) * 1.02 + 1) return refused('faster than the clock');      // a page plays 60 steps a second, on some screens 1.2 % more
      return { verdict: 'counts', score: r.results[0], results: r.results, finishReason: r.finishReason, steps: r.steps };
    },
  };
}
```

</details>

**What `engine.replay` checks for you**, whatever bytes come in: the log is whole and written in the one allowed way, it belongs to this build, this source, this seed and
these limits, every record is one a page can make, and playing it reaches `finish()` exactly at its end without a trap. Only then `ok` is true, and only then
do `results` count. A log cannot lie about steps, seed, limits or build and be `ok`.

**What you have to do yourself**, because the engine cannot know it:

| Do | Else |
|---|---|
| Use your own source, limits and seed. Read no score, hash, seed or limit that the page sends. | the page chooses its luck, or the price of your check |
| Give out the seed yourself, just before the run, and take one answer to it (take the ticket out before you play the log, so that two at once count once). | one good run is sent a hundred times, by a hundred players |
| Compare the clock: a page plays 60 steps a second (on some screens up to 1.2 % more, never faster), so about `steps / 60` seconds must have passed since you gave out the seed; and set an end to how long you wait. | a program tries inputs for a day and sends the best |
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

**Workers.** The `.wasm` and the game come in as modules; a `wrangler.jsonc` that does it, with the page's files beside the Worker:

```json
{
  "name": "my-game", "main": "worker.mjs", "compatibility_date": "2026-12-01",
  "assets": { "directory": "./public" },
  "rules": [{ "type": "CompiledWasm", "globs": ["**/*.wasm"] }, { "type": "Text", "globs": ["**/*.ember"] }]
}
```

Then `import source from './public/game.ember'` is the very file the page gets. Two things are different from a server of your own: two requests may
meet two isolates with a memory each, so the tickets of `check_run.mjs` belong into a Durable Object or a D1 table there (`DELETE ... RETURNING` takes one out in one step); and a
replay is work, 0.4 to 3 seconds of CPU time for a run of one to three minutes, so the Worker needs a plan and a `limits.cpu_ms` that allow it. The engine starts with 16 MiB and never takes more than 96. (In the repository: `window/tests/workers/worker.mjs`.)

## Compiled ahead of time

The engine interprets a game. For a server that plays many runs again, or a page with very many moving things, the same game can be compiled once, on your machine, to
a WebAssembly module of its own:

```sh
node dist/ember_window_compile.mjs game.ember game.wasm --check run.log       # --check: runs (takeLog()) to be played both ways before the file is written
```

It plays the game both ways before it writes anything: 600 steps in which nobody touches a key, and every log of `--check`. Give it a real run of yours, made with this very source; a log that
cannot be played (another source, say) is an error, not a proof.

```js
import game from './game.wasm';                                                // Workers; elsewhere WebAssembly.compile(bytes) or compileStreaming(fetch(...)), as for the engine
engine.replay({ source, seed, limits, log, compiled: game });                 // the same for engine.start
```

**Nothing but the speed changes**: results, traps with their lines, work units, state hash and log are the same to the last bit, on whichever side it is used. The log does not say how a run was
played, so a page may interpret what the server plays compiled, and the other way round. The source is needed as before (the engine reads the globals and their types from it).

- **Make it again whenever the source or the engine changes.** `game.wasm` holds the SHA-256 of its source and the hash of its engine; one that does not fit is refused with the
  code `compiled` and a sentence that says why, by `start` and by `replay`, and never used. That is your mistake and no verdict on a run, so `replay` throws there.
- **It is code.** Those two hashes keep you from mixing up files; they are no signature. Take a `game.wasm` from your own build only, never from a player. A changed byte in its notes (its texts, the
  lines of its traps) is refused as damaged; one in its code cannot be seen, because the engine is given the finished module and never its bytes. If your way to the server changes files, compare their sums.
- **What cannot be compiled** is said with its line, exit code 3, and the game stays on the interpreter as it is: `try`, `catch` and `throw`; lambdas (`fn(x: i64) -> i64 { ... }`
  written as a value; a named function with `&` works); a `defer` in a block that also calls a function; and, rarely, `resize()` of a bounded list of floats, a function that takes an empty structure,
  or a call through a function value that could reach more than 256 functions.
- **A function that calls itself and has many variables** may allow only a lower `limits.depth` than the usual 256. The command says so with the number: give that number as `limits.depth` to `start` on the
  page and to `replay` on the server, whether they play compiled or not (it stands in the log and has to be the same).
- Workers compile nothing at run time and need not: `game.wasm` is one more static module, like the engine's.

A step of the game with 120 enemies and 80 shots then takes 0.002 ms instead of 0.26, and the sample's run of 54 seconds is checked in 6 ms instead of 370 (in workerd 6 and 390). The first run in a
new process or isolate takes about 40 ms more in both cases, for reading the source.

The sample's page takes a `game.wasm` that lies beside it (`sample/game.wasm`), says whether it played compiled, and times the replay both ways at the end. `node window/sample/serve.mjs` makes that file from `arena.ember` with the built compiler module when you look at the sample on this machine.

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
node window/tests/compiled/run.mjs      # games compiled ahead of time against the interpreter; with EW_WRANGLER and HS also in workerd and Chromium
EW_GAMES=5000 node window/tests/compiled/run.mjs random                       # more random games than the usual 150 (EW_GAMES_SEED: the first of them)
EW_WRANGLER=.../node_modules/wrangler node window/tests/workers/run.mjs       # workerd; needs Node 22 (EW_WRANGLER_NODE)
HS=/usr/bin/chromium node window/tests/browser/run.mjs                        # Chromium
FIREFOX=/usr/bin/firefox node window/tests/browser/firefox.mjs                # Firefox, by hand: the engine, and the host's sizes and input
```

`window/tests/sample_run.txt` is a run that was played in the sample's page with real events; the native core, Node, workerd and Chromium all play it again to the same
state hash. When `arena.ember` changes, make it anew: `HS=... node window/tests/browser/play_sample.mjs window/tests/sample_run.txt`.
`window/tests/steps.txt` is stricter: two games made of everything the language has, compared in the same places after every step, alone, drawn and heard beside
another run, after a trap, and in a memory that has grown. When one of them changes: `node window/tests/wasm/make_steps.mjs`.

## Games of other people

`start` and `replay` compile the source, and compiling cannot be stopped from inside. Refuse more than 64 KiB (each of 33 sources made to hurt the compiler then took
under a second), and call the engine in something that can be stopped from outside: a Web Worker, a Worker with a CPU limit, a process. A game cannot reach the page, the network, the
clock or a file; what it can do is use time and memory, up to the limits.
