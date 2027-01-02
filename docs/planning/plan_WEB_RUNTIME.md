# The web console faster: what a player waits for (W-RUN-3, 4, 5)

Started 2027-01-02, branch `perf/web-runtime`. The list of 2026-12-22 (`docs/ROADMAP.md`, "Faster Web Runtime") had five steps; the first two, games compiled to WebAssembly in the browser and drawing on the graphics chip, are done. This plan measures what is left and puts it in the order in which a player on a phone feels it.

## 1. How it is measured

`tools/perf/web_load_bench.mjs` opens the **staged** site in headless Chromium, served as Cloudflare serves it (HTTP/2 over TLS, brotli 4, the service worker too). All connections of the browser go through one slowed line, the worker's as well: the browser's own slowed network gives each part a line of its own, and a worker that fetches in the background would then cost nothing. The processor is slowed for the page's main thread only. Three devices:

| | line (kbit/s down, round trip) | processor |
|---|---|---|
| PC | as it is | as it is |
| phone | 9,000, 170 ms (WebPageTest's "4G") | 4 times slower |
| cheap phone | 1,600, 150 ms ("3G Fast") | 6 times slower |

**First** visit: an empty browser. **Second**: the same browser, once the worker has everything. The number is the time from the address to the first picture of the game that was asked for, the middle one of three. The machine is shared with other work and is no phone: compare rows of one table, not of two days. No number comes from a real phone or from Safari.

## 2. Before (`09935b0f`)

First picture in seconds:

| | PC first | PC second | phone first | phone second | cheap phone first | cheap phone second |
|---|---|---|---|---|---|---|
| the plain page (launcher) | 1.2 | 0.9 | 5.8 | 2.7 | 15.3 | 3.1 |
| `?cart=ridge_run` | 1.7 | 1.4 | 7.1 | 2.1 | 14.8 | 4.7 |
| `?cart=cairnlight` | 3.1 | 1.2 | 9.4 | 4.4 | 21.0 | 6.9 |

**What is loaded before that picture,** KB as sent: the program 1,485 (the WebAssembly as base64 text in a script), the page's 35 scripts 414, fonts 80, styles 32, the page 8, the game 46 (Ridge Run) or 244 (Cairnlight). The docs, the Music tool, the map, sprite and palette panels were already loaded only when opened.

**Where the time goes** (cheap phone, Ridge Run, first visit, 14.8 s): page shown at 1.5; scripts there at 3.9; only then is the program asked for, until 11.6; then the list of games and the game, one after the other, until 12.7; the game is compiled in 1.4; picture at 14.8.

What nobody had looked at:

1. **The worker fetched its 4 MB while the player waited.** It is registered at the page's `load` event, and that comes before the program has even arrived. It also fetched a second time what the page had just fetched (`cache: 'reload'`).
2. **Compiling a game is mostly the browser compiling us.** V8 compiles each function of our module when it is called first, on the page's own thread: 310 of 370 ms for Ridge Run on the PC. The same game takes 13 ms when everything has run before. So less code on that path counts more than faster code. V8's own store of compiled modules did not help on the second visit.
3. **Ticks are no longer a cost.** With compiled games a tick of Ridge Run takes 0.05 ms at the median (7.1 on 2026-12-22), every game but Cairnlight under 0.1, Cairnlight 1.1. This was the reason for a worker (W-RUN-3) and for SIMD (W-RUN-5).
4. **What hitches the page in the first seconds of play** (6 times slowed): the other 27 games, fetched quietly one after the other, were hashed and read on the page's thread, 100 to 490 ms each; the game's own WebAssembly was made in one piece, 180 to 200 ms (Cairnlight more than a second); the first key press starts the sound, 110 ms.

## 3. The order

The list of 22 December had the worker next (3), then loading (4), then SIMD (5). Measured, that is no longer the right order: **loading comes first, and by far.** What a phone's player feels, largest first:

| | step | why |
|---|---|---|
| A | the start in the right order: the program as a file of its own, asked for at once and compiled while it arrives; the game at once; the worker after the first picture | seconds of every first visit |
| B | less to fetch: the front end built small, the scripts without their comments | the line is the limit of a first visit |
| C | no hitch in play: games fetched ahead are not read, the game's WebAssembly is made in slices | the first seconds of play |
| D | the compiled form of a game, made when the site is built, so that the browser need not read, check and lower its text | the processor is the limit of a second visit |
| E | the editor's parts after the first picture | a little of everything |
| F | the worker, as a prototype behind `?worker=1` | only if it gives a player something |
| G | SIMD | section 9 |

## 4. A: the start in the right order

- **The program in two halves.** `web/console/ember_console.js` holds the program as base64 text in a script: one file for every host and tool, but a third larger over the line, and the browser can only compile it when all of it is there and decoded. Staging (`tools/pwa/stage_program.py`) writes beside it `ember_console.wasm` and `ember_console_page.js`, the script around it. Nothing has to be built for it, and `ember_console.js` stays on the site: the agent kit takes it, and the page when anything is wrong with the halves.
- **Asked for at once.** A small script in the page's head (`tools/pwa/page_start.js`, before the first stylesheet, which it would have to wait for) asks for the program, the list of games and the game in the address while the page's scripts are still on their way; the browser compiles the program while it arrives. `EP.Load` (`web/console/page_load.js`) hands the answers to whoever asks for the same address first.
- **One version.** Both halves carry 16 digits of their common SHA-256, the program in a section of its own. Two that differ are never put together. The games are checked against the list as before.
- **The worker comes after the first picture** (`app.js` says `ember-shown`), takes four files at a time, and asks the server only whether what the browser has is still right (`cache: 'no-cache'`), so the program is not fetched twice.
- **After an update.** The program lies under its own digits, not under the stamp of the site, as the games do. An update that leaves them alone costs a returning player none of them; the worker takes them from the version before. Before, every update made the next visit a first visit.
- **A line that hangs.** The worker asks the network first for the page and the list of games, as before, but after four seconds without an answer it gives its own, all of one version.

Measured in turns, median of three, `?cart=ridge_run`: the first visit on the cheap phone 15.0 to 10.4 s, on the phone 6.6 to 4.6, on the PC 1.4 to 0.9.

## 5. B: less to fetch

- **The module** is 2.98 MB instead of 3.80; over the line 965 KB with its script instead of 1,485 as it was sent. What runs once for a game (reading, checking and lowering its text, its shaders' GLSL, the Market) is built with `-Oz`, what runs in every tick (the interpreter, lists, the console's drawing, the block world) with `-O3` as before. Everything at `-Oz` would be 2.40 MB, but the drawing took 10 to 50 % longer and the interpreter 15 to 40 %. Ticks measured on ten games: no difference. The price: the first compile of Cairnlight's 950 KB of text takes 530 ms instead of 445 on the PC (Ridge Run and the small games: no difference). `-Os` would not have it, and weighs 93 KB more over the line: on a slow line that is more than it saves, on a fast one a little less. The fallback in plain JavaScript shrank from 8.98 to 6.92 MB.
- **Scripts and styles** are published without comments and indentation (`tools/pwa/thin_scripts.py`): 414 and 32 KB became 295 and 26. Names, code and line breaks stay. `thin_scripts_test` compares every file with its source, by syntax tree where acorn is at hand and word by word with a second reader.
- **The editor's parts** (assist, go to, find, sprites: 43 KB) after the first picture were built as a trial and measured: no difference that stands out from the noise, and checks that press keys right after the start would have to wait for them. Not done. `EP.Load.group([files], loadScript)` is there for it: a list of files that is loaded in order at its first use, from one place, whatever the page looks like.
- **Left in the module, not worth its risk now:** the stream library behind the lexer's and the parser's messages (about 20 KB over the line), the first 4 KB of 27 games' texts (about 25).

## 6. C: no hitch in play

- The other games are fetched ahead as bytes; they are checked and read when somebody opens one, with the browser's own SHA-256 beside the page's thread. A frame fetches none ahead.
- The game's WebAssembly is made in slices: `WasmEmitJob` stops between two functions, while it reads them and while it emits them, and goes on at the next picture. The longest piece for Cairnlight was 60 ms and more on the PC, now it is about 10. Every program of the conformance suite gives the same bytes in pieces as at once. The module carried its trap sites' names a second time, for tools; the console leaves them out (Cairnlight's 2,435 KB became 1,753).
- Opening a game joined its files four times (40 ms each for Cairnlight on the PC); the last few results are kept.

## 7. D: the compiled form of a game is kept

The console on the handheld keeps the checked and lowered form of a game as an **image** (`console/core/cart_image.cpp`, plan_LONG_LAND 5.4b). The web page does so now, too:

- After the first picture the module makes the image in small pieces (`ec_image_step`, Cairnlight 90 ms in all on the PC), before it begins with the game's WebAssembly, which takes many times as long: who leaves after a few seconds has it the next time. `EP.Load.made` puts it into a cache of the page's own, `ember-made-<digits of the program>`. Who leaves even earlier has it finished when the page goes out of sight.
- The next time the page offers it just before it loads the game (`ec_image_buffer`). It is used only when the switches, a mark of the text and a mark of every byte fit; otherwise the text is compiled as before. Images of other builds go when a build keeps its first.
- Shipped games and the launcher only. Nothing in a frame, without storage, or when the disk is full.
- **Made by the page, not sent by the site.** An image is two to three times as heavy over the line as its text (Ridge Run 99 KB and 44, Cairnlight 924 and 242): on a slow line it would cost a first visit more than it saves.
- **No address is in it.** The handheld looks for addresses among the bytes of the globals; here addresses are small numbers and two games looked as if they had some. The web module asks the types of the globals instead, and the test makes every image twice, with everything elsewhere in memory: the same to the byte.

Loading from it, node, a fresh program: Ridge Run 31 to 4 ms, Cairnlight 417 to 37. In the browser at a sixth of the speed: 740 to 180 ms.

## 8. F: the console in a worker (W-RUN-3): tried, and not built

`index.html?worker=1&cart=NAME` in `web/console/` (`dev/worker_try.js`, `dev/worker_run.js`, not published) runs the console, the game and our own drawing code in a worker on the page's screen. `tools/perf/web_worker_try.mjs` measures it against the page; the processor is not slowed there, because the browser slows only the page's own thread and that would flatter the worker. Median of three:

| | first picture | picture to picture, p50 / p99 | press to picture, p50 |
|---|---|---|---|
| Ridge Run, page | 1.69 s | 16.7 / 50 ms | 10.7 ms |
| Ridge Run, worker | 1.63 s | 16.7 / 50 ms | 18.5 ms |
| Mosskeep, page | 2.13 s | 16.7 / 50 ms | 11.8 ms |
| Mosskeep, worker | 1.32 s | 16.7 / 33 ms | 13.2 ms |
| Ridge Run, page busy 150 ms twice a second | | 16.7 / 167 ms | 14.7 ms |
| the same, worker | | 16.7 / 33 ms | 16.4 ms |

The worker does what it promises when the page is busy, and only then. A player's page is not: a tick takes 0.05 ms, and what did keep it busy (hashing, making the WebAssembly) is gone (6). He would pay with 1 to 8 ms between a press and its picture. Somebody who edits a large game while it runs would gain: a hot swap of Cairnlight stops the picture for as long as it compiles.

**What a whole version would have to carry across,** read from the 206 places where the page touches the module:

| | |
|---|---|
| the game's text, its image, and what the compile says | asynchronous, where the editor, the docs' Insert, the marker of a compile that hangs and the restart expect the answer at once |
| buttons, sticks, mouse look | only the page sees them: a message before each tick |
| sound | each tick's records go to the page's synth: one message later |
| small saves | written after the tick that changed them, into `localStorage`, which a worker does not have |
| big saves and the regions of a world | `IndexedDB` works in a worker, but what is written when the page is left must be there before the page is gone, and a worker cannot be waited for then. This is the real risk: lost saves |
| the picture | the screen can be given to a worker once and not taken back: the picture for a share link and for Publish, the 2D drawing for browsers without WebGL, the grid and the vignette stay on the page |
| the run time limit of the shaders | its record is in `localStorage` |
| meter, log, faults, the editor's look at variables (`ec_watch`) | asked for in every picture |
| launcher, Market, scoreboards | the module asks, the page fetches, the module checks |
| the agent kit's live page | records every call into the module, in order |
| browsers without WebGL in a worker (Safari before 17) | today's way stays: two ways to keep and to test |

**Decision:** not built. It becomes worth it if the editor is to stay smooth beside a large game; then a smaller step comes first: compile in a worker (the program's `WebAssembly.Module` can be handed over, and the image of section 7 is the form in which the result comes back) and keep the running game on the page.

## 9. G: SIMD (W-RUN-5): not needed

A whole tick, drawing included, takes 0.02 to 0.1 ms at the median in every game but Cairnlight (1.1, most of it the block world's own work). On a phone six times slower that is half a millisecond of 16.7. There is nothing for SIMD to win that a player sees.

## 10. After

The old site (`09935b0f`) and the new one by turns on the same busy machine (load 35 to 55), first picture in seconds, before and now. The middle one of one to seven pairs (Cairnlight on the phone seven, Ridge Run on the phones three, most others one or two): good for the direction and the size of a step, not for the last tenth.

| | first visit | second visit | first visit after an update of the site |
|---|---|---|---|
| PC, launcher | 1.6 to 1.5 | 1.4 to 0.7 | 1.3 to 0.9 |
| PC, Ridge Run | 2.6 to 1.7 | 1.6 to 0.9 | 2.2 to 0.8 |
| PC, Cairnlight | 2.8 to 1.9 | 1.6 to 0.8 | 1.9 to 0.6 |
| phone, launcher | 7.8 to 4.4 | 2.8 to 1.6 | 5.8 to 2.7 |
| phone, Ridge Run | 7.8 to 4.8 | 3.8 to 2.0 | 7.2 to 2.4 |
| phone, Cairnlight | 9.2 to 7.6 | 3.7 to 2.7 | 7.1 to 3.4 |
| cheap phone, launcher | 14.6 to 9.3 | 4.4 to 3.2 | 13.3 to 4.3 |
| cheap phone, Ridge Run | 15.8 to 9.5 | 4.5 to 3.1 | 13.9 to 4.2 |
| cheap phone, Cairnlight | 20.3 to 14.3 | 6.7 to 3.5 | 16.0 to 5.7 |

| over the line, KB | before | now |
|---|---|---|
| until the first picture of Ridge Run | 2,080 (and up to 500 of the worker's in between) | 1,440 |
| of it the program | 1,485 | 965 |
| of it scripts and styles | 446 | 321 |
| at the first visit after an update | 1,945 | 336 |

**The first seconds of play,** tasks of the page over 50 ms in 8 to 12 seconds and what they add up to: Ridge Run on the phone 17 (1.8 s) to 2 (0.2 s), on the cheap phone 17 (2.2 s) to 9 (0.7 s); Cairnlight on the phone 12 (1.9 s) to 10 (1.3 s), which is its own world being made.

## 11. What is left

- **To look at once it is published:** that the host sends `ember_console.wasm` compressed. Cloudflare's documentation lists `application/wasm` among the types it compresses, and `_headers` says the type; were it sent as it is, a first visit would be slower than before, not faster. `curl -sI -H 'Accept-Encoding: br' .../ember_console.wasm` has to say `content-encoding: br` (or `zstd`).
- No number here comes from a real phone or from Safari. What a look at one is for: the second visit, and whether the first key press still stutters (the browser starts its sound then, 70 to 110 ms at a quarter to a sixth of the speed).
- The stamp of the site is one for all scripts: after an update a returning player fetches the 330 KB of scripts and styles again, also when one line changed. Each could lie under digits of its own, like the program.
- A game of the visitor's own is compiled from its text at every start: it is small, and its text is at hand before anything could be read from a cache.
- The bench is run by hand; no gate judges by time. What guards the order of the start is `pwa_site_test`, `page_load_test` and `pwa_check` (sections `halves`, `made`, `update`).
