# Ember Window

A host for games written in Ember that draws in a browser window of any size and plays the rules in fixed steps. The result of a run depends on the
engine build, the game's source, the seed, the params and the recorded input, and on nothing else: a page records a run, and a server without a screen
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
const { id, seed, params } = await (await fetch('/begin', { method: 'POST' })).json();                              // from the server, see below
const LIMITS = { steps: 3800, workStep: 1000000 };

let run;
try { run = engine.start({ source, seed, params, limits: LIMITS, sound: true }); } catch (e) {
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
- **One engine** is enough for a page, for any number of runs one after another or side by side. Destroy a run that is over: the first of a game holds about a megabyte, every other one its own globals and lists (30 KB for the sample).
- **The server of the page** has to send the `.wasm` as `application/wasm`; else `compileStreaming` refuses it, and `WebAssembly.compile(await (await fetch(url)).arrayBuffer())` takes it. A
  `Content-Security-Policy` needs `'wasm-unsafe-eval'` in `script-src`.
- **Bundlers** take the two `.mjs` files as they are. The `.wasm` is an address to them: `import url from './ember_window.wasm?url'` in Vite, `new URL('./ember_window.wasm', import.meta.url)` in most.
- **TypeScript** finds the `.d.mts` files by itself. Two things to know: since TypeScript 5.9 `fetch` wants `run.takeLog().slice()` as its body (the types say `Uint8Array`, which now may also mean
  shared memory), and an `import` of a `.wasm` needs a line of your own: `declare module '*.wasm' { const module: WebAssembly.Module; export default module; }`.
- A page can do without the host: `run.step(input)`, `run.draw(alpha, width, height)`; so do tests in Node (section 9 of `docs/EMBER_WINDOW.md`).

## Params: the numbers of one run

A game played room by room, with daily challenges or with upgrades has numbers that are different each time: which enemies, which doors, how many hearts. They are **params**: a list of whole
numbers that `start` and `replay` take beside the seed, and that the game reads with `param(i)` (the first is 0) and `params()` (how many), in `@entry`, `@on_step` and `@on_draw` alike. They never
change during a run.

```js
const run = engine.start({ source, seed, params: [3, 0, 12] });                  // page
const r = engine.replay({ source, seed, params: [3, 0, 12], log });              // server: its own list
```

- **What they may be.** An array, a `BigInt64Array` or an `Int32Array` of at most 4096 numbers; each a safe integer (up to 2^53 - 1 in size) or, beyond that, a bigint of 64 bits. Anything else is an
  `EmberWindowError` with the code `use` and the place: "params[3] is 1.5: whole numbers only". They are copied at once. Left out means none; then everything is as in a game without params. (JSON has no bigint: send such a number as text and make it one again with `BigInt(text)`.)
- **They are protected like the seed.** The log records them, 8 bytes each. `replay` compares them with the list that *you* give, number by number, before anything is played: one more or less, another
  value or another order is refused with the reason `PARAMS` (23). So a player cannot change them without the log being refused. Never take the list from the page or out of the log.
- **They are not secret.** The page has them, and whoever has the log can read them. What the player is not to know yet does not belong there.
- **`param(i)` outside the list** is a trap with its line: "param(3): the run has 3 params, numbers 0 to 2". A game can ask for the number it needs first: `assert(params() == 21, "a room has 21 numbers");`.
- They count in the state hash, and towards `limits.logBytes`.

A whole example is `window/sample/rooms.ember` with `window/sample/rooms.mjs`: three rooms of a dungeon with 21 numbers each, one `game.wasm`, played and checked
(`EW_DIST=... node window/sample/rooms.mjs`).

### From numbers written into the source to params

Without params a server has to write the numbers of a room into the text of the game. Every room is another source then: it is read and compiled anew for every check, and a `game.wasm`, which belongs to
one source, cannot be used.

```js
// before: another source for every room
const source = game.replace('/*ROOM*/', `const ROOM: i64[3] = [${numbers}];`);        // in the game: ROOM[0]
run = engine.start({ source, seed });                     engine.replay({ source, seed, log });
```

```js
// after: one source, and one game.wasm made from it, for every room
run = engine.start({ source, seed, params: numbers });    engine.replay({ source, seed, params: numbers, log, compiled: game });      // in the game: param(0)
```

What changes in the game: `ROOM[i]` becomes `param(i)`. A `global n: i64 = ROOM[2];` becomes `global n: i64 = 0;` and `n = param(2);` in `@entry`, because a global's first value is worked out when the game is
compiled (the compiler warns where that is forgotten). An array whose length came from the source gets the largest length there is, or is a list. On the server the numbers go into the ticket beside the
seed (`begin(numbers)` of `check_run.mjs`) instead of the finished source. Logs of the version before (interface 2) belong to their own engine and are refused by this one.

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

// POST /begin                     the page starts its run with this seed, these params and { limits: { steps: 3800, workStep: 1000000 } }
return Response.json(server.begin(numbersOfTheRoom));            // { id, seed, params }; begin() for a game without params
// POST /check?id=...              the body is run.takeLog(); refuse what is longer than limits.logBytes before you read it
const a = server.check(id, new Uint8Array(await request.arrayBuffer()));
if (a.verdict === 'counts') save(a.score);                       // the score the server worked out itself
```

<details><summary><code>check_run.mjs</code>, the whole file (in the repository: <code>window/sample/check_run.mjs</code>)</summary>

```js
// check_run.mjs - what a server does with a run that a page sends: a whole example, to be copied. It works in Node and in Workers and imports nothing; `engine` is what
// createEngine of ember_window.mjs gives. The page gets { id, seed, params } from begin() before it starts the run, plays with that seed and those params, and sends the id
// and run.takeLog().
// tests/wasm/server_test.mjs attacks it, and takes each of its guards away once to see that it is missed.
const STEPS_PER_SECOND = 60;

/**
 * source, limits: the server's own, never the page's. limits: workStep, workEntry and depth as the page uses them; steps, logBytes and workRun a little more than the
 * longest honest run needs. compiled: the game.wasm of this source, if you have made one (it only makes the check faster). mostMs: how long after begin() a run may come in: the longest game and a pause, not a day, because until then a program can look for the best
 * input to the seed. tickets: here in memory, so a server that is started again knows none of the runs that are being played; with several servers, or to keep them, a table that
 * can take an entry out in one step (a Durable Object, DELETE ... RETURNING). A ticket is plain data, its params too.
 * @param {{ engine: any, source: string | Uint8Array, limits: object, compiled?: WebAssembly.Module | null, mostMs?: number, now?: () => number, tickets?: Map<string, any> }} options
 */
export function runChecker({ engine, source, limits, compiled = null, mostMs = 15 * 60000, now = Date.now, tickets = new Map() }) {
  const refused = (why) => ({ verdict: 'refused', why });
  return {
    /** A new run: the seed comes from here and is good for one answer. params: what the game reads with param(i), this run's own (which enemies, which doors); none for a
     *  game without. They wait here beside the seed: what the page sends back is never asked for them. Limit how often one player may ask.
     *  @param {Iterable<number | bigint>} params */
    begin(params = []) {
      for (const [id, t] of tickets) { if (now() - t.at <= mostMs) break; tickets.delete(id); }              // (a Map keeps the order: the oldest come first)
      const id = crypto.randomUUID(), seed = crypto.getRandomValues(new Uint32Array(1))[0];
      tickets.set(id, { seed, params: [...params], at: now(), stopped: 0 });
      return { id, seed, params: [...params] };
    },
    /** log: a Uint8Array. Do not read more than limits.logBytes from the request in the first place. Gives verdict 'counts' with the score, 'refused', or 'later'. */
    check(id, log) {
      const t = tickets.get(id);
      if (!t) return refused('no such run, or it was answered already');
      tickets.delete(id);                                                       // taken out first: the same run sent twice at once counts once
      const waited = now() - t.at;
      if (waited > mostMs) return refused('too late');
      if (!(log instanceof Uint8Array)) return refused('no log');
      let r;                                                                    // the server's seed and params: a log of others is refused as SEED or PARAMS
      try { r = engine.replay({ source, seed: t.seed, params: t.params, limits, log, compiled }); } catch (e) { tickets.set(id, t); throw e; }     // your own mistake (a game.wasm that is not this source's): the run may come again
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

**What `engine.replay` checks for you**, whatever bytes come in: the log is whole and written in the one allowed way, it belongs to this build, this source, this seed, these params and
these limits, every record is one a page can make, and playing it reaches `finish()` exactly at its end without a trap. Only then `ok` is true, and only then
do `results` count. A log cannot lie about steps, seed, params, limits or build and be `ok`.

**What you have to do yourself**, because the engine cannot know it:

| Do | Else |
|---|---|
| Use your own source, limits, seed and params. Read no score, hash, seed, param or limit that the page sends, or that stands in the log. | the page chooses its luck, its enemies, or the price of your check |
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

Then `import source from './public/game.ember'` is the very file the page gets. **Warm the engine up while the isolate starts**, outside of `fetch`, where no player waits for it:

```js
const engine = await createEngine({ module: wasm });
const run = engine.start({ source, seed: 0, params: numbersOfAnyRoom, limits, compiled: game }); run.step();      // one step, recorded and checked
engine.replay({ source, seed: 0, params: numbersOfAnyRoom, limits, log: run.takeLog(), compiled: game }); run.destroy();
```

The JavaScript engine translates the code of the compiler when it is used for the first time, and that is nearly all of what the first check in an isolate costs ("Speed", below). The same lines help
any server when it starts. They do the same at every start, so a mistake in them (the `game.wasm` of another source, too few params) stops the deployment and not a player. Cloudflare gives a Worker
one second of CPU time to start; these lines took about a tenth of it here, for games of 7 KB.

Two things are different from a server of your own: two requests may meet two isolates with a memory each, so the tickets of `check_run.mjs` belong into a Durable Object or a D1 table there (`DELETE ... RETURNING` takes one out in one step); and a
replay is work, for a run of one to three minutes 0.4 to 3 seconds of CPU time interpreted and some milliseconds compiled, so the Worker needs a plan and a `limits.cpu_ms` that allow it. The engine starts with 16 MiB and never takes more than 96. (In the repository: `window/tests/workers/worker.mjs`.)

## Compiled ahead of time

The engine interprets a game. For a server that plays many runs again, or a page with very many moving things, the same game can be compiled once, on your machine, to
a WebAssembly module of its own:

```sh
node dist/ember_window_compile.mjs game.ember game.wasm --check run.log       # --check: runs (takeLog()) to be played both ways before the file is written
node dist/ember_window_compile.mjs rooms.ember game.wasm --params room.json --check run.log      # a game with params: a list such as [3, 0, 12] for the steps without input
```

It plays the game both ways before it writes anything: 600 steps in which nobody touches a key, and every log of `--check`. Give it a real run of yours, made with this very source; a log that
cannot be played (another source, say) is an error, not a proof. A log brings its own params; `--params` is for the 600 steps, without it a game that needs some stops at its first `param()`.

```js
import game from './game.wasm';                                                // Workers; elsewhere WebAssembly.compile(bytes) or compileStreaming(fetch(...)), as for the engine
engine.replay({ source, seed, params, limits, log, compiled: game });         // the same for engine.start
```

**One `game.wasm` plays every list of params**: it belongs to the source and the engine, never to the numbers of a run.

**Nothing but the speed changes**: results, traps with their lines, work units, state hash and log are the same to the last bit, on whichever side it is used. The log does not say how a run was
played, so a page may interpret what the server plays compiled, and the other way round. The source is needed as before (the engine reads the globals and their types from it).

- **Make it again whenever the source or the engine changes.** `game.wasm` holds the SHA-256 of its source and the hash of its engine; one that does not fit is refused with the
  code `compiled` and a sentence that says why, by `start` and by `replay`, and never used. That is your mistake and no verdict on a run, so `replay` throws there.
- **It is code.** Those two hashes keep you from mixing up files; they are no signature. Take a `game.wasm` from your own build only, never from a player. A changed byte in its notes (its texts, the
  lines of its traps) is refused as damaged; one in its code cannot be seen, because the engine is given the finished module and never its bytes. If your way to the server changes files, compare their sums.
- **What cannot be compiled** is said with its line, exit code 3, and the game stays on the interpreter as it is: `throw`, and in a game that throws also `try`, `catch`
  and a `defer` in a block that calls a function; lambdas (`fn(x: i64) -> i64 { ... }` written as a value; a named function with `&` works); and, rarely, a function that takes an empty structure,
  or a call through a function value that could reach more than 256 functions.
- **A function that calls itself and has many variables** may allow only a lower `limits.depth` than the usual 256. The command says so with the number: give that number as `limits.depth` to `start` on the
  page and to `replay` on the server, whether they play compiled or not (it stands in the log and has to be the same).
- Workers compile nothing at run time and need not: `game.wasm` is one more static module, like the engine's.

A step of the game with 120 enemies and 80 shots then takes 0.002 ms instead of 0.26, and the sample's run of 54 seconds is checked in 4 ms instead of 370 (in workerd 3 and 390). The first run in a
new process or isolate takes 30 to 50 ms more in both cases; "Workers" above says how to spend them before a player waits.

The sample's page takes a `game.wasm` that lies beside it (`sample/game.wasm`), says whether it played compiled, and times the replay both ways at the end. `node window/sample/serve.mjs` makes that file from `arena.ember` with the built compiler module when you look at the sample on this machine.

## Speed

**A check** (`replay` of a compiled game; Node 22 and workerd on a desktop with other work, the middle of several):

| | the first in a new process or isolate | after the warm-up | every later one |
|---|---|---|---|
| a room of `rooms.ember` (6 s of play), Node | 31 ms | 1.1 ms | 0.24 ms |
| the same in workerd, request and answer for the first two | 53 ms | 3.8 ms | 0.21 ms |
| the sample's run (54 s of play), Node | 43 ms | 11 ms | 3.7 ms |
| the same in workerd | 103 ms | 9 ms | 3.9 ms |
| for comparison: a room whose numbers are written into the source, interpreted, Node | 79 ms | | 32 ms |
| the same in workerd | 155 ms | | 35 ms |

The engine keeps what it read from the last sources (at most four, together 256 KiB of text; the memory is lent and given back when a run needs it), so a server that checks one game reads it once. No run can
notice that: each gets its own globals and lists. What is left of a later check is the run itself; a request with nothing in it takes 2 ms here. `node window/tests/speed/run.mjs` measures again.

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
FIREFOX=/usr/bin/firefox node window/tests/browser/firefox.mjs                # Firefox (the CI job runs it, too): the engine, and the host's sizes and input
```

`window/tests/sample_run.txt` is a run that was played in the sample's page with real events; the native core, Node, workerd and Chromium all play it again to the same
state hash. When `arena.ember` changes, make it anew: `HS=... node window/tests/browser/play_sample.mjs window/tests/sample_run.txt`.
`window/tests/steps.txt` is stricter: two games made of everything the language has, compared in the same places after every step, alone, drawn and heard beside
another run, after a trap, and in a memory that has grown. When one of them changes: `node window/tests/wasm/make_steps.mjs`.

## Games of other people

`start` and `replay` compile the source, and compiling cannot be stopped from inside. Refuse more than 64 KiB (each of 33 sources made to hurt the compiler then took
under a second), and call the engine in something that can be stopped from outside: a Web Worker, a Worker with a CPU limit, a process. A game cannot reach the page, the network, the
clock or a file; what it can do is use time and memory, up to the limits.
