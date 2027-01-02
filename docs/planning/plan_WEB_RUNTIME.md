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
