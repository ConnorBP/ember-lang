# The web console faster: what a player waits for (W-RUN-3, 4, 5)

Started 2027-01-02, branch `perf/web-runtime`. The list of 2026-12-22 (`docs/ROADMAP.md`, "Faster Web Runtime") had five steps; the first two, games compiled to WebAssembly in the browser and drawing on the graphics chip, are done. This plan measures what is left and puts it in the order in which a player on a phone feels it.

## 1. How it is measured

`tools/perf/web_load_bench.mjs` opens the **staged** site in headless Chromium, served as Cloudflare serves it (HTTP/2 over TLS, brotli 4, the service worker too). All connections of the browser go through one slowed line, the worker's as well: the browser's own slowed network gives each part a line of its own, and a worker that fetches in the background would then cost nothing. The processor is slowed for the page's main thread only. Three devices:

| | line (kbit/s down, round trip) | processor |
|---|---|---|
| PC | as it is | as it is |
| phone | 9,000, 170 ms (WebPageTest's "4G") | 4 times slower |
| cheap phone | 1,600, 150 ms ("3G Fast") | 6 times slower |

**First** visit: an empty browser. **Second**: the same browser, once the worker has everything (on the public site no visitor had a worker until 2027-01-02: see "On the public site" in 10). The number is the time from the address to the first picture of the game that was asked for, the middle one of three. The machine is shared with other work and is no phone: compare rows of one table, not of two days. No number comes from a real phone or from Safari.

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
- **After an update.** Each half of the program lies under the start of its own SHA-256, not under the stamp of the site, as the games and the examples do. An update that leaves them alone costs a returning player none of them; the worker takes them from the version before. Before, every update made the next visit a first visit.
- **A line that hangs.** The worker asks the network first for the page, as before, but after four seconds without an answer it gives its own.
- **Never two versions in one page.** The first form of that limit held for the list of games as well, each for itself, and so the page of the version before could get the new list, or the new page the old one. Now a page asks for its lists (games, examples) under its own stamp, as for its scripts. The worker gives the list that lies beside its page to that page, without a request, and lets every other page wait for the network's, without a limit, or go without. The stamp is in the address and not in the worker's memory because the browser stops a worker that has nothing to do and starts it anew.
- **Only this version's bytes are kept.** An address with 16 digits names its content. For what is asked for under the stamp of the site (scripts, styles, the two lists, the two other forms of the program) the staging writes the digits into the worker (`SUMS`), and it compares every one. A site that is being updated, or taken back, can give one file of this version and the next one of another, in any order, and the page alone does not show it: with the right page at the start and at the end, the worker kept the list of the version before under the new stamp, and the game did not open without a network. Any other file is refused when it comes as a web page: many hosts send their start page, with 200, for a file they do not have. An install that meets one wrong file leaves no cache, and the version before goes on.
- **The page itself is told by its stamp only.** The public host adds something to it (367 bytes on 2027-01-02); the 52 scripts, 4 styles and both lists come byte for byte. With digits for the page no worker would ever be installed again.
- **Nothing that the public host redirects.** From 2026-12-15 to 2027-01-02 no visitor of the public site got the worker. Its list held `admin/index.html`, that host answers every `NAME/index.html` with a redirect to `NAME/`, and the worker refuses an answer that was redirected. Every check here was green, because our test hosts redirected the first page only. Now `admin/` is out of the list (the worker never answers for it), the staging fails on a file that such a host would redirect, and both test hosts take their answers from one file of rules (`tools/pwa/pages_host.cjs`), compared with the public host address by address. Whether a real visitor gets the worker is asked of the real site after every go-live: `tools/page_check/live_worker_check.mjs`.
- **A worker that is refused costs nothing.** In those weeks every visit to the public site was a first visit. The worker asked for its list with `cache: 'reload'`, which throws away what the browser has kept of a file before the new answer is there; the refusal then cut the requests off. Measured on our host with the worker of that time, 3.0 to 3.1 MB for the page at each return visit; with `no-cache` in the same worker 20 to 50 KB; without any worker nothing. Now only one single file is ever asked for that way, when its bytes are wrong. And what stopped an install is written down: the next visit asks for that file first, and for nothing else while it is not right.
- **Whether the site has the worker is one word in the repository:** `tools/pwa/worker_mode`, `on` or `off` (`EMBER_WORKER` in the environment wins, for trials). With `off` the page registers nothing, and `sw.js` is `tools/pwa/sw_off.js`, which clears the worker's store and unregisters itself; saves stay. The repaired worker goes out in two steps: first the whole change with `off`, which frees the visitors who still have the worker of 2026-12-15 and is the version one can go back to, then the one word.
- **Taking the worker back: publish another `sw.js`, never remove the file.** What to do in a hurry stands at the head of `tools/build_pages_site.sh`. Why it is so:
  - A browser keeps the worker it has until the site gives it a new `sw.js` that it can install. When the file is only taken away, the visitor keeps the old one for good, also when it is broken and no page comes any more.
  - Going back to the version before is enough only when its worker can be installed. None from before the repair can: their list holds `admin/index.html`, which the public host redirects. Tried with a worker that answers the page with an error: back to such a version, the page did not come in six visits; with `off` it was there at the first or second one.
  - A worker that never answers the page at all holds its visitors longer, because the browser does not start the next one while the old one still owes an answer. Not healed after five visits in three minutes, right at the first visit six minutes later. Ours always answers: after four seconds with its own copy, and when it has none with what the network says.
  - The staging stops when the finished site has no `sw.js`, or one of another build than the page (`stage_pwa.py check`, the last step of `stage_console_site.sh` and of `build_pages_site.sh`).
- **Short visits.** The browser looks for a newer worker about two and a half seconds after the page, and not when the page is left before. The page asks itself as soon as the picture is there, when it has a worker from an earlier visit. On a machine that is fully busy the browser puts that work off while a game draws and makes up for it when the page has been left; asking cannot change that. Until then nothing is wrong: the page and its files come from the network, only what is kept for a visit without one is older.
- **The first tick.** The first picture is not yet the game: the player can do something from the first tick on. The page set its clock when the game had been compiled, and the browser gave the next picture the time at which it had been due, before the compile. The difference counted as time still to be waited off, so every game stood for as long again as its compile had taken, seconds on a slow phone. It was so from the first day, and no measurement showed it, because all of them ended with the first picture. The bench now has the first tick and the sixtieth as columns; `pwa_check` (section `clock`) counts the pictures until the first tick.

Measured in turns, median of three, `?cart=ridge_run`: the first visit on the cheap phone 15.0 to 10.4 s, on the phone 6.6 to 4.6, on the PC 1.4 to 0.9.

## 5. B: less to fetch

- **The module** is 2.98 MB instead of 3.80; over the line 965 KB with its script instead of 1,485 as it was sent. What runs once for a game (reading, checking and lowering its text, its shaders' GLSL, the Market) is built with `-Oz`, what runs in every tick (the interpreter, lists, the console's drawing, the block world) with `-O3` as before. Everything at `-Oz` would be 2.40 MB, but the drawing took 10 to 50 % longer and the interpreter 15 to 40 %. Ticks measured on ten games: no difference. The price: the first compile of Cairnlight's 950 KB of text takes 530 ms instead of 445 on the PC (Ridge Run and the small games: no difference). `-Os` would not have it, and weighs 93 KB more over the line: on a slow line that is more than it saves, on a fast one a little less. The fallback in plain JavaScript shrank from 8.98 to 6.92 MB.
- **Scripts and styles** are published without comments and indentation (`tools/pwa/thin_scripts.py`): 414 and 32 KB became 295 and 26. Names, code and line breaks stay. `thin_scripts_test` compares every file with its source, by syntax tree where acorn is at hand and word by word with a second reader.
- **The editor's parts** (assist, go to, find, sprites: 43 KB) after the first picture were built as a trial and measured: no difference that stands out from the noise, and checks that press keys right after the start would have to wait for them. Not done. `EP.Load.group([files], loadScript)` is there for it: a list of files that is loaded in order at its first use, from one place, whatever the page looks like.
- **Left in the module, not worth its risk now:** the stream library behind the lexer's and the parser's messages (about 20 KB over the line), the first 4 KB of 27 games' texts (about 25).

### One file for the page

The staging puts script tags that stand directly one after the other into one file, the last of them (`tools/pwa/join_scripts.py`): `app.js` of the published page holds 44 scripts, `page_sign.js` two. In `web/console/` nothing changes, and every script stays on the site under its own name, because the agent kit fetches some of them; the worker and the kit's `live` no longer do.

- **The reason is not speed.** A browser that has kept a page's scripts in compiled form reads each of them on a thread of its pool. In Chromium on Linux such a thread can wait for the page's own thread, while that one is laying out the page and waits for a font, for which it needs a thread of the same pool. With 46 scripts every thread was taken, and the page stood still for good: no time, no error, no way on but a reload. Seen without the offline worker in 1 of about 160 starts, with it in 1 of 20 to 30. With a test script that makes the layouts long, by turns, 46 files against two: without the worker 1 of 48 against 0 of 47, on four cores (three threads) 6 of 45 against 0 of 45, with the worker 9 of 45 against 0 of 45.
- **One script file on its way while the page has a body to lay out: `app.js`.** The smallest pool has three threads. With two files, `app.js` and the script around the program, one start of about 195 stood still all the same, on four cores with the test script: each of the two had a thread, and V8's second compiler the third. So this is a strong reduction and no promise. What stands in the head has run before there is a body, and the offer to install the app is loaded when the page is there; a dialog the browser offers before that is kept for it.
- **The script around the program comes as text.** `page_start.js` fetches it as early as the program, and when `app.js` asks for it, puts the text into an inline script (not a blob address, which would be a script file again). What that means:
  - It costs no further round trip, and the browser reads those 32 KB on the page's own thread.
  - It works under the rules the page has: the public host sends no content security policy for it. One with `script-src` would have to allow inline scripts, as for the start script itself and the registration of the worker.
  - An embed on another site is the same page with the same rules. In a frame with `sandbox` and without `allow-same-origin` the browser refuses the page's requests to its own host; then it takes `ember_console.js`, as it did before, because the program itself is refused there too. The kit's `live` takes the start script out of the page and has always used `ember_console.js`.
  - An error in it still says its file and its line (`sourceURL`; `pwa_check`, section `halves`). A web page or an error in its place is not run: the page takes `ember_console.js`, and the log says why.
- **First the layout, then `app.js`: tried, left out.** A small inline script forces the first layout and only then adds the tag of `app.js`. The browser then looks up its fonts before any script file is in the pool: about one look-up beside such a job per start instead of 42. It is more than the few lines it looks like. Every agent kit that is out there looks for the tag of `app.js` in the page and lets no inline script run, so its `live` would stop and ask for a newer kit. And the script that registers the worker would run before `app.js` has said what an embed is: in the trial an embed got the worker. It costs time, too: a first visit to Ridge Run on the cheap phone 9.3 to 11.3 s (slower in 3 of 3 pairs), on the phone no clear difference.
- **Joining is only right for files that are closed in themselves.** The step reads every file and stops the staging with its name when it is not one function called at once with its strict mode inside (or one value for `window.NAME`), or asks for its own tag. Each part stands in a `try` of its own, so one that throws does not take the next ones with it, as before, and its error still reaches the console.
- **Why under the name `app.js`:** the agent kits that are out there look for that tag in the page, and the page finds its own folder by it.

## 6. C: no hitch in play

- The other games are fetched ahead as bytes; they are checked and read when somebody opens one, with the browser's own SHA-256 beside the page's thread. A frame fetches none ahead.
- The game's WebAssembly is made in slices: `WasmEmitJob` stops between two functions, while it reads them and while it emits them, and goes on at the next picture. The longest piece for Cairnlight was 60 ms and more on the PC, now it is about 10. Every program of the conformance suite gives the same bytes in pieces as at once. The module carried its trap sites' names a second time, for tools; the console leaves them out (Cairnlight's 2,435 KB became 1,753).
- Opening a game joined its files four times (40 ms each for Cairnlight on the PC); the last few results are kept.

## 7. D: the compiled form of a game is kept

The console on the handheld keeps the checked and lowered form of a game as an **image** (`console/core/cart_image.cpp`, plan_LONG_LAND 5.4b). The web page does so now, too:

- When the game's WebAssembly is done and the game has run ten seconds (600 ticks), the module makes the image in small pieces (`ec_image_step`, Cairnlight 90 ms in all on the PC), each after a picture that left room for it; a game that never leaves any has its turn after two minutes. It was the first thing made at first, and took its share of the first ticks on a slow phone. `EP.Load.made` puts it into a cache of the page's own, `ember-made-<digits of the program>`. Who leaves earlier has it finished when the page goes out of sight.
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

The old site (`09935b0f`) and the new one by turns on the same busy machine (load 20 to 90), seconds, before and now; the middle one of five pairs, each of Ridge Run on the two phones of four. The **first tick** is when the player can play, the **sixtieth** when the game has found its pace (at full speed a second later). The first tick was earlier in 166 of the 174 pairs. The load makes single runs up to three times as slow: good for the direction and the size of a step, not for the last tenth. The second visit is one of somebody who had played for ten seconds (7).

**The rows of the second visit and of the visit after an update are not what a visitor of the public site had,** neither the number before nor the one after: in both the offline worker was installed, and the public host refused it (4). What such a visitor has is in "On the public site" below. The rows of the first visit do not need the worker, but see there for Cairnlight.

| | first picture | first tick | sixtieth tick |
|---|---|---|---|
| **first visit** | | | |
| PC, launcher | 1.2 to 1.3 | 1.5 to 1.3 | 2.6 to 2.5 |
| PC, Ridge Run | 1.5 to 1.4 | 2.0 to 1.5 | 3.1 to 2.5 |
| PC, Homefire | 2.0 to 1.2 | 2.9 to 1.2 | 4.0 to 2.2 |
| PC, Cairnlight | 2.4 to 1.5 | 3.8 to 1.5 | 7.3 to 4.4 |
| phone, launcher | 6.0 to 4.8 | 6.9 to 4.8 | 7.9 to 6.0 |
| phone, Ridge Run | 7.1 to 4.1 | 8.2 to 4.2 | 9.5 to 5.5 |
| phone, Homefire | 8.1 to 5.0 | 10.0 to 5.1 | 11.4 to 6.2 |
| phone, Cairnlight | 9.9 to 7.7 | 13.8 to 7.9 | 17.6 to 12.9 |
| cheap phone, launcher | 13.3 to 9.0 | 14.1 to 9.1 | 15.3 to 10.6 |
| cheap phone, Ridge Run | 14.6 to 10.4 | 16.0 to 10.5 | 18.0 to 12.2 |
| cheap phone, Homefire | 16.8 to 10.6 | 19.6 to 10.6 | 21.4 to 12.0 |
| cheap phone, Cairnlight | 21.7 to 14.0 | 29.7 to 14.3 | 38.0 to 19.1 |
| **second visit, the offline worker installed** | | | |
| PC, launcher | 1.0 to 0.7 | 1.2 to 0.7 | 2.4 to 1.9 |
| PC, Ridge Run | 1.0 to 0.4 | 1.3 to 0.5 | 2.3 to 1.5 |
| PC, Homefire | 2.7 to 0.6 | 4.0 to 0.6 | 5.5 to 1.6 |
| PC, Cairnlight | 1.2 to 1.0 | 1.6 to 1.0 | 5.2 to 4.1 |
| phone, launcher | 2.0 to 1.9 | 2.6 to 2.0 | 3.7 to 3.4 |
| phone, Ridge Run | 2.3 to 2.2 | 3.2 to 2.3 | 4.4 to 3.6 |
| phone, Homefire | 4.1 to 2.9 | 5.4 to 3.0 | 7.6 to 4.1 |
| phone, Cairnlight | 3.3 to 2.4 | 5.0 to 2.5 | 8.9 to 7.6 |
| cheap phone, launcher | 2.9 to 2.1 | 3.8 to 2.2 | 5.4 to 3.4 |
| cheap phone, Ridge Run | 4.1 to 2.3 | 5.7 to 2.4 | 7.8 to 3.8 |
| cheap phone, Homefire | 5.9 to 2.4 | 8.6 to 2.4 | 10.8 to 3.6 |
| cheap phone, Cairnlight | 6.0 to 3.4 | 9.8 to 3.5 | 17.6 to 8.1 |
| **first visit after an update of the site, the offline worker installed** | | | |
| PC, launcher | 1.2 to 0.6 | 1.5 to 0.6 | 2.7 to 1.8 |
| PC, Ridge Run | 0.9 to 0.5 | 1.1 to 0.5 | 2.1 to 1.5 |
| PC, Homefire | 1.4 to 0.4 | 1.9 to 0.4 | 3.0 to 1.4 |
| PC, Cairnlight | 1.1 to 0.9 | 1.4 to 1.0 | 5.3 to 5.6 |
| phone, launcher | 5.0 to 2.3 | 5.5 to 2.3 | 6.6 to 3.5 |
| phone, Ridge Run | 5.7 to 2.2 | 6.7 to 2.2 | 8.1 to 3.8 |
| phone, Homefire | 7.4 to 2.7 | 9.1 to 2.7 | 10.6 to 3.9 |
| phone, Cairnlight | 6.3 to 2.9 | 7.8 to 3.0 | 12.0 to 8.2 |
| cheap phone, launcher | 13.3 to 3.5 | 14.6 to 3.6 | 16.1 to 4.6 |
| cheap phone, Ridge Run | 13.7 to 4.0 | 15.1 to 4.1 | 17.3 to 5.8 |
| cheap phone, Homefire | 18.2 to 4.1 | 22.8 to 4.2 | 24.9 to 5.4 |
| cheap phone, Cairnlight | 19.1 to 4.4 | 25.1 to 4.5 | 34.9 to 8.9 |

Before, the first tick came long after the picture, because the game stood still for as long again as its compile had taken (4). Cairnlight's first sixty ticks still take three to five seconds: its world is being made while its WebAssembly is, and the browser here draws it without a graphics chip (more than half of that time is in the browser itself, not in our code). A larger share of each late picture for the WebAssembly was tried and gave a tenth, within the spread: not taken.

| over the line, KB | before | now |
|---|---|---|
| until the first picture of Ridge Run | 2,080 (and up to 500 of the worker's in between) | 1,440 |
| of it the program | 1,485 | 965 |
| of it scripts and styles | 446 | 321 |
| at the first visit after an update (the offline worker installed) | 1,945 | 336 |

### On the public site

Measured again on 2027-01-02 with the rules of the public host, in turns on the same machine (load 36 to 57), between the page that was online that day (`87ffd2454`) and the next one (`a49c38d28`), whose worker that host still refuses. Seconds until the player can play: the later of the first tick and the moment from which nothing lies over the game any more. In the middle of so many pairs:

| | online that day | the next page, worker refused | the same page with the repaired worker | pairs |
|---|---|---|---|---|
| phone, first visit, Ridge Run | 10.0 | 7.5 | the same | 10 |
| phone, first visit, Cairnlight | 14.7 | 14.7 | the same | 11 |
| phone, return visit, Ridge Run | 7.0 | 1.7 | 2.5 (online page 7.9) | 3 and 3 |
| phone, return visit, Cairnlight | 8.4 | 3.5 | 3.5 (7.4) | 3 and 3 |
| phone, after an update, Ridge Run | 6.5 | 2.5 | 2.3 (7.3) | 3 and 3 |
| phone, after an update, Cairnlight | 8.9 | 5.4 | 4.8 (7.9) | 3 and 3 |
| cheap phone, first visit, Ridge Run | 16.1 | 12.3 | the same | 3 |
| cheap phone, first visit, Cairnlight | 24.9 | 20.5 | the same | 3 |
| cheap phone, return visit, Ridge Run | 14.7 | not measured | 2.3 | 3 |
| cheap phone, return visit, Cairnlight | 17.0 | not measured | 6.7 | 3 |
| cheap phone, after an update, Ridge Run | 17.7 | not measured | 4.3 | 3 |
| cheap phone, after an update, Cairnlight | 19.4 | not measured | 7.2 | 3 |

- **Until that day every visit was nearly a first visit:** about 2 MB over the line before the game could be played, at a return visit as after an update, because the refused worker spoiled the browser's own store (4).
- **The next page is fast at a return visit without the worker, too.** Its worker asks with `no-cache`, so being refused spoils nothing, and the browser has the files itself: 3 KB at a return visit, about 390 KB after an update. What such a visitor does not have is the page without a network.
- **Cairnlight's first visit has hardly become shorter on the phone:** better in 7 of 11 pairs, by about a twentieth, not 13.8 to 7.9 as the table above says for an earlier day and an earlier page. After its compile the page does nothing for about three seconds in most runs, the old page as well: a game with big saves is not ticked before the browser's store (IndexedDB) has answered, and the page waits three seconds for its first answer. That is read from the timeline and not yet proven by a change; the disk of this machine is busy, and how long a phone's store takes is not known. The sign of the coming game also lies over it for one to three seconds after the first tick.

**The first seconds of play,** tasks of the page over 50 ms in 8 to 12 seconds and what they add up to: Ridge Run on the phone 17 (1.8 s) to 2 (0.2 s), on the cheap phone 17 (2.2 s) to 9 (0.7 s); Cairnlight on the phone 12 (1.9 s) to 10 (1.3 s), which is its own world being made.

## 11. What is left

- **To look at once it is published:** that the host sends `ember_console.wasm` compressed. Cloudflare's documentation lists `application/wasm` among the types it compresses, and `_headers` says the type; were it sent as it is, a first visit would be slower than before, not faster. `curl -sI -H 'Accept-Encoding: br' .../ember_console.wasm` has to say `content-encoding: br` (or `zstd`).
- **The browser's store is asked too late.** Opened when the page starts and not after the compile, its first answer would be there when Cairnlight is (10, "On the public site").
- **The offline worker goes out when every line of the list below holds.**
- No number here comes from a real phone or from Safari. What a look at one is for: the second visit, and whether the first key press still stutters (the browser starts its sound then, 70 to 110 ms at a quarter to a sixth of the speed).
- The stamp of the site is one for all scripts: after an update a returning player fetches the 330 KB of scripts and styles again, also when one line changed. Each could lie under digits of its own, like the program.
- A game of the visitor's own is compiled from its text at every start: it is small, and its text is at hand before anything could be read from a cache.
- The bench is run by hand; no gate judges by time. What guards the order of the start is `pwa_site_test`, `page_load_test` and `pwa_check` (sections `halves`, `made`, `clock`, `oneversion`, `missing`, `short`, `update`, `off`, `back`).

### Before the offline worker goes out (`tools/pwa/worker_mode`: `on`)

| What must be true | What checks it |
|---|---|
| A visitor of the public host gets it | the staging stops on a file which that host would redirect (`test_stage_console_site.sh`); `pwa_check` `register`, on a host with the same rules; after the go-live `live_worker_check.mjs` |
| No start stands still | counted by hand, by turns with the page before; with the worker 46 script files stood still in 9 of 45 starts, two in 0 of 45 (5, "One file for the page") |
| A first visit fetches no file twice, and nothing for the worker before the first picture | `pwa_check` `register`; red with a worker that fetches everything anew |
| A return visit fetches the page and nothing else | `pwa_check` `register`; measured with Cairnlight: 3 KB |
| Nobody stays on an old page | `pwa_check` `short` (three short visits after an update), `update`, `oneversion`; by hand with the worker of 2026-12-15: the new page at the first visit, the new worker in charge at the second |
| A page never mixes two versions, and half an update changes nothing | `pwa_check` `oneversion`, `missing` |
| A bad version can be taken back, also a worker that lets no page through | `pwa_check` `short`, `back` (controls: without `sw.js`, and with one the host refuses, the page does not come back) |
| There is something to go back to | the site has been published with `off` before; `live_worker_check.mjs` says PASS for it |
| The worker can be taken out as a whole, and the site without it is a good one | `pwa_check` `back`, `off` (no worker stays, no file twice, no page loaded anew); `pwa_site_test` (a site without `sw.js` stops the build) |
| No save is touched | `pwa_check` `back`; `blobs_check`, `regions_check` and `worlds_check` run on the staged page |
| No worker in an embed, in a frame, in the kit's `live` | `pwa_check` `embed`, `live_check` |

Not checked: Safari and Firefox, and a real phone.
