# Ember Pocket (web page)

A fake 160x144 handheld with a live-coding editor. Carts are written in ember and run in the ThinIR
interpreter compiled to WebAssembly. Spec: `docs/planning/plan_RETRO_CONSOLE.md`.

## Serve

Static files only. From the repo root:

    python3 -m http.server 8765 -d web/console

then open http://127.0.0.1:8765/ . Saves belong to the address: `http://127.0.0.1:8765/` and `http://localhost:8765/` (or two ports) keep separate saves; use the Saves panel to move them. Debug switches (read once at load, so reload after changing the hash):

| hash | effect |
|---|---|
| `#mock` | use `dev/mock_console.js` (a fake module: test card, `ERROR`/`TRAP`/`CRASH` triggers, three placeholder carts including `homefire`, a 64-slot save area) instead of the real one |
| `#mock-bl` | `#mock`, and the mock also sweeps the backlight 100 to 30 and back (light plane on) so the screen looks and the Calm limits can be checked without a cart |
| `#js` | skip the wasm module and load the pure-JS fallback `ember_console_js.js` (`?js=1` does the same, for a page that is opened with a `#share=` fragment: that fragment cannot be combined with a debug hash) |
| `#share=1.<z or p>.<bytes>.<check>.<data>` | a shared cart, read at load and when the hash changes; opens a read-only preview (see Share and My games) |
| `#no-webgl` | force the Canvas2D renderer |
| `#nostore` | behave as if localStorage were unavailable (in-memory only) |

More switches are query parameters (also read once at load; they combine with each other and with the hash switches, e.g. `index.html?even=1&mfirst=1#js`). `even` and `mfirst` are off by default and the page then behaves exactly as before:

| query | effect |
|---|---|
| `?even=1` | even tick timing: the ticks the page runs in one frame start on the 60 Hz grid instead of all at once, so a throttled tab keeps the music's rhythm (`audio.play(records, frame)`); music alone then steals no voice |
| `?console=plus` or `?console=pocket` | the console shell: the Ember Pocket Plus (EP-16+: two analog sticks, X Y, L1 L2 R1 R2, L3 R3) or the classic Pocket. It wins over the Console shell choice in the panel for screen and sound (Auto, Pocket, Plus, stored in the prefs) and over a cart's `// @cart.shell: plus` header; with Auto the Market's `shell` and then the header decide. Also read in embed mode. Held sideways on a phone (app mode, or a frame wider than high) the Plus shell is a wide handheld that fills the safe area, with the game screen as large as the height allows in whole device pixels (`plus_shell.js` `wideLayout`; the classic shell has the same form on a phone, with larger buttons); upright it is as wide as the classic shell, so its game screen is never smaller. `tools/page_check/plus_check.mjs` drives the real page at many sizes, with real two-thumb touch play |
| `?mfirst=1` | music gives up voices first: when the ninth voice starts, the oldest music voice is the one cut, not the oldest voice. Shows a **Music** switch beside the volume (preference `music` in `ember-pocket:v1:prefs`, default on); off drops the music records and keeps the effects. The Music panel's audition always plays and says so |

Browser checks in a background tab (which does not tick): `EP.App.step(bits, n)` runs n ticks with those button bits (A = 16, B = 32, START = 64) through the frame loop's own path.

## Carts of several files

A cart can have several files (tabs above the editor, a Files list, which a phone opens from the Files button on the editor's top bar between Find and More; imports are resolved on the page by `cart_bundle.js`). The editor's tools
look at every file: Go to lists the symbols of all files (the file name sits beside the line), go to definition (F12, Ctrl/Cmd+click) opens the
file a name is defined in and the status line's Back link returns to the file you came from, F12 or Ctrl/Cmd+click on an `import "util.ember";`
line opens that file, completion, signature help, the hover card and the did-you-mean hint use names from every file, the Sprite tool keeps
sprite ids and the 1 MiB budget over the whole cart, and the Music panel lists the tunes of every file (Open shows the file the tune is in).
**Share > Copy the code** copies the whole game as one source with import markers (a file that nothing imports is left out, as it is for the compiler); for a game of several files **Copy one file** copies the one on screen.
The pieces are `ide_sym.js` (`EP.Sym.setCartSource`, the index of every file), `ide_nav.js`, `ide_assist.js`, `ide_sprite.js`, `ide_music.js` and
`music_kit.js`; the tests are `console/tests/ide_cart_files_test.cjs` (in `tools/check_console_web.sh`) and `tools/page_check/crossfile_check.mjs`.

**The shipped carts.** HOMEFIRE, LAST EMBER and WARMLINGS are kept as directories, `console/carts/<id>/main.ember` and its parts (flat names, each imported by `main.ember`),
and they open as a project of several files. `node tools/bundle_carts.cjs` joins each directory into the single `console/carts/<id>.ember` that the console module
embeds, with the bundler of the page (`cart_bundle.js`); `--check` exits 1 when a bundle is stale (`tools/check_console_web.sh` runs it). The page splits the embedded text
back into its files, so an unedited shipped cart is still the stock cart (a short `?cart=` link, one `prev:` copy only for a project that differs), and only the files you
change are stored. HELLO is still one file. After editing a part: run the tool, then `node tools/build_web_carts.cjs`.
CAIRNLIGHT is joined without its `//` comments (`// @cart.bundle: bare` in its `main.ember`): the text is a quarter smaller and every line stays where it is, so an error on the page names the line of the
file in `console/carts/cairnlight/`. Whoever opens the game in the editor reads the files without their comments; the files with them are in the repository.

**Slim bundles.** The bundles of the shipped games are *slim*: the spaces their lines of code begin with are left out (a tenth of the text; what starts inside a string or a comment is not touched), and
the last line says so: `// --- indentation left out (1:CHECK:LIST) ---`. `CartBundle.split` and `unslim` put them back byte for byte: a rule says how far a line goes in by the brackets that are open, and
LIST says where a file goes its own way (the last lines of all 29 games together are 1,732 bytes). So the editor, Copy the code, the downloads, a link, a remix and an import show the files as their authors wrote them.
- *Whose text is slim.* What `tools/bundle_carts.cjs` writes, and any joined text that would be over the console's limit otherwise (`CartBundle.bundle` decides that by itself; `slim: false` forbids it).
  A visitor's cart under the limit is joined, stored, copied, shared and published as he wrote it.
- *Messages.* The line map knows the spaces each line lost (`map.lost`, `lookup().shift`), so a message names the file, the line and the column of the file. On the handheld `console/native/cart_lines.hpp` does the same.
- *Signatures.* A Market release is signed over the bytes that are delivered. A slim one is stored and exported as those bytes and shown as its files; releases that are not slim are not touched.
- *The rule is fixed.* Texts with this line are out in the world: rule 1 never changes (`console/tests/slim_bundle_test.cjs` holds a sample). Another rule would be a number 2 beside it, here and in `cart_lines.hpp`.
- A test or a tool that looks for several lines of a game, or changes them, reads the text through `console/tests/cart_text.cjs` (`readCart`), which gives it with its indentation.

**Where the games live.** The web module holds the whole text of the launcher only. Every other game is a file the page fetches when the game is opened
(`carts/<id>.ember`, a copy of `console/carts/<id>.ember`), and quietly after the first picture, so that an open page plays without a network. `carts/index.json`
lists them with the length and the SHA-256 of each; they are fetched ahead as bytes, and read when one is opened; the page uses a text only when both match (`cart_fetch.js`, `console/tests/cart_fetch_test.cjs`), so a half-updated
site can never mix versions, and a game that fails the check leaves the player in the launcher with a notice on the page and a line in the log. `node tools/build_web_carts.cjs` writes the folder
(committed; `--check` exits 1 when it is stale and `tools/check_console_web.sh` runs it). The module still holds each game's name, icon and the first 4096 bytes of its text
(the `@cart.*` header), so a changed game needs a new module only when its header or icon changed (`tools/console_inputs_hash.sh`). A module that still holds every text
(an older one) runs as before. The staged site's worker precaches every game under the address
the page asks for (`carts/<id>.ember?v=<start of its SHA-256>`) and checks the bytes when it installs; the list has no stamp in its address, so the worker asks the network
for it first (a newer page never gets an older list) and answers from its cache offline. While a game is on its way the screen says LOADING; a game that cannot be had is
said in a notice on the page, and a launcher that runs is left as it was.

## The page: where things are

- **The row over the editor** (`#toolbar`) holds the name of the game, Pause, Restart, Share and the menu of the three dots, and never wraps. The name opens the **Open** panel (`ui_open.js`): New game, a file,
  a link or a text, one's own games with the time of their last change and a small menu (rename, copy, delete), the games that come with the page, examples, the start menu.
- **The tabs** (`ui_workspace.js`) are Code, Sprites, Map, Palette, Music, Saves, Docs and Log, one shown at a time; the panels are the same nodes that a phone shows as sheets (`phone_shell.js`).
  The last change of the game is taken back from every tab (Ctrl+Z, or the buttons at the end of the row; on a phone in the head of the sheet); the pixels, a map and a tune have steps of their own besides.
  The Sprites tab is a wall of all sprites (`ui_sprites.js`); a tool with nothing in it says what it is for and has one button.
- **The device's own settings** (the look of the screen, sound, volume, which handheld) are behind a button on the handheld.
- **One kit** (`ui_kit.js`, `ui_kit.css`): three weights of buttons, the icons, and one dialog for everything. A dialog stands beside the handheld when there is room, so the game goes on; on a phone it is a sheet.
- **Back** (Android's button, a swipe, Alt+Left) closes what is on top: while a dialog or a list is open the history has one entry more (`EP.Ui.back`), a phone's sheets have one each (`phone_shell.js`). The page writes its address with `EP.Ui.address(path)` and in no other way, or going back would bring the older one again.
  Esc and a press beside it close it, the focus goes in and comes back. `EP.Ui.ask` asks a question; nothing on the page draws a window of its own.
- **Publishing** is one page (`ui_publish.js`): a title, a sentence, a picture, the kind. Everything else is worked out. What was typed is kept for each game until it is out. Every answer of the server has its own
  sentence there (`words`); `console/tests/publish_words_test.cjs` reads the answers out of the servers and fails when a new one has none.
- **Which games are mine** (`my_published.js`): the Open panel lists the games of this browser at once and then what one has in the Market (`askMine()` in `auth_publish_ui.js`), each once. `publish:ID` keeps of a published game its address (`live`) and since when the two are the same (`out`: the Market's version and SHA-256, and the SHA-256 of the game here); `judge()` says from that which one is newer. Opening one from there makes it a My cart with its real files; nothing that was changed here is overwritten without a copy. `my_published_test`, `ui_check` section `mine` (two browsers, one account).
- **Publish on a game one has in the Market is its update** (`ui_publish.js`): known by `live` or by the address in its own head lines (not in a remix: those are the other game's), asked about when only the title is the same (`which()`); the last press asks and says what would be lost (`sure()`). `typed` says whether the person wrote anything since the last time; if not, title, sentence, kind and picture come from the Market.
- **Links out of the page** open beside it, files are saved, and every page one can land on begins with a link back: the installed app has no address bar. `links_out_test` keeps the list.
- **Opening a game on purpose** (from the Market, the Open panel, a file, a pasted link) ends with `arrive()` in `app.js`: every window, list and sheet over the handheld goes, and the game is in sight; a new game or a copy to change ends at its code.
- **An address that leads nowhere** (`?cart=` with a name nobody knows, a path that is not there) says so over the start menu, with a button to the Market (`sayMissing()` in `app.js`), and goes from the address bar.
- **The first seconds.** `page_first.js`, in the head of `index.html`, sets `ph-soon` by the rule of `appMode` (`phone_shell.js`; `phone_shell_test` holds them together), so a phone never shows the page of a desktop.
- **A game that is coming** (`page_sign.js`, in the head too): the console's own screen shows its picture, its title, who made it and one bar for everything that has to come, drawn in the console's letters where the game's picture will be (`page_sign_test`, `ui_check` section `coming`). A link (`?market_cart=`, `?cart=`) asks for the Market's list, the picture and the game while the program is still on its way; `linkedGame()` in `app.js` opens the game before anything else, so nobody sees the start menu first. Play in the Market shows the same sign, the game under it stands still. What goes wrong is said on the same screen, with Try again and Look in the Market. The sign goes with the game's first picture (`signTurn()`).
- **The Market's list** is ready before its pictures (`cart_market.js`: `listed()`, `iconOf()`), which come six at a time: nobody waits for them.
- **Words:** to a person the page says "game"; "cart" is the file format (`page_words_test`).
- **A link to a game in the Market** (`?market_cart=`) plays it at once; a line over the tools says whose it is. After Play in the Market the same address stands in the address bar. A Market of another host (`?market=`) is asked about first and named in the Market window, at the sign-in and on the publish page.
- The pictures of the games in the Open panel are `game_faces.js`, made by `node tools/build_game_faces.cjs` (`--check` in the web gate).
- `tools/page_check/ui_check.mjs` checks the whole: nothing wraps or is cut off from 1920 down to 320 px, every control has a name and is reached with the keyboard, a game is in the Market after at most five presses.

## Share and My games

**Share** opens one dialog with two choices, **Copy link** and **Publish**, and under **More ways** the downloads, the zip for a handheld, the code for a page of one's own, and the code to copy. The size of a game is spoken of only when it matters.
- **Link.** The whole cart is in the `#` fragment, which a browser never sends to a server; nothing is uploaded. Up to 2,000 characters fits anywhere,
  up to 32,000 is a long link (some chat apps cut past 2,000), past that Copy link is disabled, no embed code is offered, and Publish leads. A shipped cart you
  have not edited shares as a short `?cart=` link (whoever opens it sees their own copy). Links are meant to open on every browser the page runs on, Safari 16.2 included
  (the page has its own decompressor; checked in Chromium without `DecompressionStream`, not yet on a real Safari 16.2); Safari before 16.4 cannot make a compressed link, so it makes a plain one about 3.6 times longer.
- **Opening a link** shows a read-only preview with a banner: its code is not kept in this browser until **Save as my game** (its small saves are, under the check value of the link, for the last 30 such games; Clear in Saves takes away those of the game on screen and nothing else), which asks for a name, never
  overwrites a cart of yours without a copy or Replace choice, keeps the project it replaces and a copy of its saves. **Close** leaves it. A link that hung the console
  last time waits for "Run it anyway". A link that cannot be read (cut short by a chat app, say) opens a "Cannot open this link" dialog and your own cart keeps running.
  A file name in a link is at most 64 characters; a cart that holds a longer one (an older stored cart) gets no link, embed code or project download, and the menu says which file to rename.
  A link or imported file whose JSON nests deeper than 8 levels or holds far more items than a cart can is refused as not a cart before it is parsed. Delete's Download project is left out for a cart that holds a file name over 64 characters, and Put back opens the cart it restored.
- **Embed code** is an iframe for your own page: Game or Game and code, Sound on (checked: it writes nothing; unchecked writes `&muted=1`), Whole console (unchecked; checked writes `&shell=1` and makes the frame 1280 x 720, the size the Embedding section recommends for the handheld, in either view) and Open link (unchecked writes `&link=0`). Without Whole console the frame is 480 x 432 (Game) or 1000 x 600 (Game and code). The title is escaped for an attribute; the snippet has no `sandbox` or `tabindex`.
- **Files.** Download .ember (one source; a file nothing imports is left out), Download project (`.cart.json`, every file, tabs and name), and Send the file
  where the browser offers a share sheet for files.
- **My games** are games of your own beside the shipped ones, first in the Open panel: New game (from HELLO's code or a copy of the game on screen),
  Import file or Paste (a link, a project file or source; a copy or Replace when the name is taken), Rename and Delete (the last deleted cart
  can be put back from the Log or the status line). Their saves are in the Saves panel and the save file. They live in this browser at this address; embed mode shows none.
- **The same cart in two windows.** What you type in one is shown in the other. If you typed in both at once, one text stays and the other is kept: a line over the page
  brings it back (`two_windows.js`; `console/tests/two_windows_test.cjs`, `tools/page_check/windows_check.mjs`; plan 4.B.17b).
- The pieces are `cart_share.js`, `my_carts.js` and `share_ui.js`; the tests are `console/tests/cart_share_test.cjs`, `console/tests/my_carts_test.cjs`
  and `tools/page_check/share_check.mjs` (node 20 or later; node 20 runs it again with `--experimental-websocket`). The claude.ai artifact frame may block downloads, file inputs and the share sheet: Copy the code is the text route there.

## What is loaded when

`docs/planning/plan_WEB_RUNTIME.md` has the measurements and the reasons; `web/console/page_load.js` (`EP.Load`) is the code. The parts of it that staging makes (`tools/stage_console_site.sh`) are on the
published site only: the page in this folder loads `ember_console.js`, one file with everything in it, and works the same.

- **The program** is published in two halves, `ember_console.wasm` and the script around it, `ember_console_page.js` (`tools/pwa/stage_program.py`). A small script in the page's head (`tools/pwa/page_start.js`)
  asks for them, for the list of games and for the game in the address before any other script runs. Both halves carry the digits of their build and lie under them; when the two differ or one does not come, the page takes `ember_console.js`.
- **Scripts and styles** are published without comments and indentation (`tools/pwa/thin_scripts.py`, checked by `console/tests/thin_scripts_test.cjs`). The sources are these files.
- **After the first picture** (the page says `ember-shown` on `document`): the worker is registered, and the other games are fetched ahead, as bytes. A frame fetches none ahead.
- **When opened:** the docs, the Music tool, the sprite, map and palette panels. `EP.Load.group(['a.js', 'b.js'], loadScript)` gives a function that loads a list of files in order at its first use, for whatever else need not be there at the start.
- **Kept from one visit to the next:** the checked and lowered form of shipped games and of the launcher (`EP.Load.made`, Cache Storage, `ember-made-<digits of the program>`). It is offered to the console just before the same text is loaded
  again, and used only when it fits to the byte. Clearing the site's data removes it; nothing else depends on it.

`tools/perf/web_load_bench.mjs` measures the first visit, the second and the one after an update on a slowed line and processor.

## Carts and saves

The page ships four carts: LAST EMBER, the HOMEFIRE life-sim, the WARMLINGS swap-and-merge puzzle and a small hello cart. Each cart has 64 save slots
(int32, `save(slot, v)` / `load(slot)`), stored per cart in localStorage under `ember-pocket:v1:saves:<cart>`.
A module built before the 64-slot change (no `ec_save_count` export) keeps 8 slots; the page then writes only those
and never shrinks a longer stored array.

The Saves tab exports every cart's slots to `ember-pocket-saves-<date>-<time>.json` and imports
such a file. You tick which carts it replaces. It asks before replacing saves or restarting the running cart.
**Put back previous saves** swaps back the last import, clear or put-back. **Clear (cart) saves** empties the
running cart. **Copy or paste save text** is the same file as text. **Ask the browser to keep saves** calls
`navigator.storage.persist()`. Keys: `saves:<cart>`, `saves-prev` and `saves-stamp:<cart>` (the stale-tab guard).
Format and rules: plan 4.B.14. Logic: `saves.js`, tested by `console/tests/saves_logic_test.cjs` (run by
`tools/check_console_web.sh`).

**On a phone** (below 600 px wide, or a landscape phone below 500 px tall) the page is one screen that does not scroll
(`phone_shell.js`). The console fills it, the code editor slides over it, and Saves, Log, Docs, Music and the menu open as
sheets; Back or Esc closes the top one. The editor's top bar holds Close, the open file's name, Find, Files and the overflow menu (a "Go to error" pill joins
them while the key strip shows, and shrinks to a "!" below 420 px; an error in another file puts a small count on Files). A phone tall enough gets a bottom bar
(Play, Code, Saves, Docs, More); a shorter one gets no bars, a round Code button, and the menu inside the editor's overflow menu. Held sideways the handheld fills the screen, the picture in the middle and the buttons at the two hands
(`plus_shell.js` `wideLayout`, the classic one with `plain`): what leaves the game stands over the thumbs, nothing but START under A and B. The editor then comes only with the Code button. The rule is `EP.Phone.layout`, tested
by `console/tests/phone_shell_test.cjs`; `tools/page_check/phone_check.mjs` drives the real page on emulated phones.

**iOS Safari** needs iOS 16.2 or later (`color-mix`; `@container` and `overflow-x: clip` 16.0, `inert` 15.5, `:has` and `dvh`
15.4). The page keeps controls out of the notch, the Dynamic Island and the home indicator (`viewport-fit=cover` and the safe-area
insets), sizes itself from the visual viewport when Safari's toolbar makes `innerHeight` disagree with it, keeps text fields at
16 px so focusing one does not zoom the page, and turns off double-tap zoom and overscroll. It is tested in Chromium with
emulated insets and an iPhone user agent, not in WebKit.

**Saves seem gone?** They are most likely still at the address where you played. Open that address (the same host
name and port) and export from there. If it serves an older page without the Saves panel, open the browser's
developer console there, run the line below (the guide has it too: Docs panel, section 8, "Saves seem gone?"),
and paste the result into **Import pasted text** at the new address. Do not press anything in HOMEFIRE at the old
address first: if it cannot read the save, A on the title starts a new home and overwrites it.

```
copy(JSON.stringify({ format: 'ember-pocket-saves', version: 1, carts: ['last_ember', 'hello', 'homefire', 'warmlings'].map(function (id) { return { id: id, slots: JSON.parse(localStorage.getItem('ember-pocket:v1:saves:' + id) || '[]') }; }).filter(function (c) { return c.slots.some(function (v) { return v !== 0; }); }) }))
```

## Rebuild the modules

`ember_console.js` and `ember_console_js.js` are generated, never edited by hand:

    tools/build_console_web.sh              # wasm (native wasm exceptions) -> ember_console.js
    tools/build_console_web.sh --fallback   # wasm2js -> ember_console_js.js
    tools/build_console_web.sh --no-test    # copy the module without running the console tests

Each build records a hash of its inputs (console/core, the src/ and extensions/ sources, the carts, CMakeLists.txt, and the two tools/ scripts that build and hash)
in `console/web_module_inputs.txt`; `tools/check_console_web.sh` fails when that stamp no longer matches the tree,
so a module that is stale against the core or the language sources cannot pass CI or be deployed (the stamp also records each module's own blob id, so committing a stamp without the rebuilt .js fails too). Hashing needs a git checkout (git's eol rules normalise CRLF), and untracked inputs must be `git add`ed before the check can match CI.

## Deploy

Everything is static and every URL is relative, so the page works from a subpath. The generated modules are
committed: no host compiles anything (Cloudflare's build only checks and stages the files).

- **GitHub Pages**: in the repo settings set Pages > Source to "GitHub Actions", then run the `pages` workflow
  (Actions tab > pages > Run workflow). It runs `tools/check_console_web.sh` (the node ABI test on both committed
  modules; CI runs the same script in the `console-web-modules` job on every push to or pull request against
  master or main, with the Docs Insert fuzz test left to its own job, `console-docs-insert-fuzz`), stages the site by rule (everything in `web/console/` except `dev/`, this README and dotfiles;
  today that is `index.html`, `page_first.js`, `page_sign.js`, `console.css`, `ui_kit.css`, `page_load.js`, `ui_kit.js`, `ui_workspace.js`, `keys_card.js`, `my_published.js`, `ui_open.js`, `ui_sprites.js`, `ui_publish.js`, `game_faces.js`, `display_presets.js`, `display.js`, `render.js`, `audio.js`, `ide_lex.js`, `ide_history.js`, `editor.js`, `ide_sym.js`, `ide_assist.js`, `ide_nav.js`, `ide_find.js`, `ide_sprite.js`, `saves.js`, `cart_bundle.js`, `cart_files.js`, `cart_store.js`, `cart_share.js`, `my_carts.js`, `files_ui.js`, `share_ui.js`, `phone_shell.js`, `plus_shell.js`, `app.js`,
  the lazy `ide_md.js`, `ide_sprite_ui.js`, `ide_docs_data.js`, `ide_docs_ui.js`, `ide_docs.css`, `music_kit.js`, `music_find.js` and `ide_music.js`, `ember_console.js` and `ember_console_js.js`), fails if `index.html` references a file that was not staged, and
  adds the Progressive Web App parts (`manifest.webmanifest`, `icons/`, `sw.js`: see that section), publishes the site at
  `https://<owner>.github.io/<repo>/`. The workflow can be run once `.github/workflows/pages.yml` is on master; the github-pages
  environment only accepts deploys from the default branch unless its deployment-branch rule is changed.
- **Cloudflare Pages (`https://ember.segfault.site`)**: the Pages project `ember-lang` builds from this repository
  through Cloudflare's Git integration. Its build settings (Workers & Pages > ember-lang > Settings > Build):
  framework preset None, build command `bash tools/build_pages_site.sh _site`, build output directory `_site`, root
  directory blank, production branch `master`, environment variable `NODE_VERSION=20`. `tools/build_pages_site.sh`
  runs the same `tools/check_console_web.sh` gate without the Docs Insert fuzz test (a Pages build may run 20 minutes; the `console-docs-insert-fuzz` CI job gates every push), stages the site with `tools/stage_console_site.sh` (which stamps every
  script and stylesheet URL with `?v=<content hash>`, so a browser cache TTL longer than `_headers` asks cannot pair a new page with old scripts) and adds a
  `_headers` file (nosniff, referrer and permissions policy, always-revalidate for html/js/css); it compiles nothing.
  Pushes to master deploy to production; other pushed branches get previews at `<branch>.ember-lang.pages.dev`. A
  failed build leaves the live site as it was. To deploy a local build by hand: `bash tools/build_pages_site.sh
  <out-dir>`, then `npx wrangler pages deploy <out-dir> --project-name=ember-lang --branch=<name>` (wrangler 4 needs
  Node 22; `--branch=master` is production). Never set the output directory to `web/console` itself: that would also
  serve `dev/` and this README.
- **Any other static host**: copy the files selected by the staging rule (`tools/stage_console_site.sh <repo> <out-dir>`: everything except `dev/`, this README and dotfiles; it also stamps the script and stylesheet URLs with `?v=<content hash>`). No special headers are needed: there are no threads,
  so no COOP/COEP, and the modules are self-contained JS (the wasm is embedded), so no `application/wasm`
  MIME type is needed (the published site also has the program as `ember_console.wasm`; served under any other type it works, too, only the browser begins to compile it a little later). The staged `sw.js` needs no header either (a browser's update check fetches it past the HTTP cache), and a browser reads `manifest.webmanifest` whatever its type.

## Progressive Web App

The deployed site (and only it) installs as an app and runs offline. `tools/stage_console_site.sh` adds the parts, from `tools/pwa/`, to the
staged copy: `manifest.webmanifest` and `icons/` (drawn by `node tools/pwa/make_icons.cjs`, which `--check` compares with the committed PNGs),
the manifest, theme-colour and Apple home-screen tags in `index.html`, one inline script that registers `sw.js` (https or localhost only,
never in a frame or with `embed=1`), and `sw.js` itself, generated from `tools/pwa/sw_template.js` with the staged files' content hash as its
version and every staged file except the program's two single-file forms (`ember_console.js`, which is there in two halves, and the wasm2js fallback) as its precache list. It is registered after the first picture and fetches four files at a time. `web/console/` has none of this: a dev server, the page
checks and the artifact mirror never meet a worker. The worker takes over only when the app is next opened (no skipWaiting, no clients.claim), so
an open game keeps its files; navigations go to the network first and fall back to the cached page (also after four seconds without an answer), scripts and styles come from the cache. What lies under digits of its own content, the program and the games, is taken from the version before when an update left it as it was.
`console/tests/pwa_site_test.cjs` (run by `tools/check_console_web.sh`) checks the staged parts; `tools/page_check/pwa_check.mjs` runs the
worker in a browser, offline included (see its header for how). Update the icons by editing `make_icons.cjs` and running it; commit the PNGs.

## Embedding

Put the page in an iframe and add `embed=1`. Without `embed` the other parameters here are ignored, except that a plain `?cart=<name>` opens that cart on the normal page.

| Parameter | Values | Default |
|---|---|---|
| `embed` | `1`, `true`, `yes`, `on` or a bare `embed` turns the mode on; any other value leaves it off | off |
| `cart` | a cart name, looked up in the cart list the module reports: `hello`, `LAST-EMBER` and `last ember` all work | the first cart |
| `view` | `game` (the screen only) or `code` (the screen and the editor, also `full` or `both`) | `game` |
| `shell` | `1` (or `full`, `true`, `yes`, `on`) shows the whole handheld: the shell, the stripe with the wordmark, d-pad, A, B, START and SELECT. `0`, or absent, keeps the bare screen | bare screen |
| `border` | `full` is the same as `shell=1`. `handheld` is reserved and shows the bare screen for now. A recognised `border` wins over `shell`; any other value is ignored | (falls back to `shell`) |
| `muted` | `1` (or `true`, `yes`, `on`) starts with sound off. Sound is otherwise on, as on the normal page: a browser starts it with the first click, tap or key press inside the frame. `muted=0` still works and means sound on | sound on |
| `console` | `plus` or `pocket`: the console shell for `shell=1` (see the query table above) | the cart's own, else pocket |
| `link` | `0` (or `false`, `no`, `off`) hides the "Open in Ember Pocket" link | shown |
| `#share=...` (the fragment, after the query) | a shared cart: it runs instead of `cart`, in memory only, and the open link carries the fragment to the full page | none |
| `frame` | `WxH` (64 to 8192): lay the page out at that size when it is not in an iframe, for previewing a frame size; an iframe always uses its own size | the window |

Sound does not depend on the embed mode: `embed=1` alone has sound on, and `muted=1` is the only way to start it off. Until the first
click, tap or key press inside the frame a browser allows no sound at all, so the Sound button reads "Sound" while the page is still
silent; no `allow="autoplay"` is needed, and it works in a sandboxed iframe on another site. The in-frame Sound button toggles it, and the
choice is not stored.

An unknown `cart` shows the default cart with a note over the screen (click it to dismiss). The page fills the iframe's own size and
never scrolls. The screen is scaled to whole device pixels per cell, so the smallest frame that shows all of it is 160 by 144 CSS
pixels (80 by 72 at a pixel ratio of 2); smaller frames crop it. The `code` view needs room for the screen and an editor of about
320 by 120: from about 480 by 250 when wide (editor beside the screen), about 320 wide by 400 tall when narrow (editor below it);
a smaller frame shows the game only. A frame under 360 by 240 hides the sound button and the link, which otherwise show over the
screen on hover (in the code view the link sits in the status bar). The link opens the cart on the full page in a new tab; a
sandboxed iframe without `allow-popups` cannot open it, so use `link=0` there.

With `shell=1` the handheld is centred in the frame on the page's own background. It is a compact handheld, a little under 1.33 times as
tall as it is wide: the Ember Pocket wordmark sits in the bezel stripe above the screen, the Sound button and the link (reading "Full page"
here) in a row above the d-pad, and START and SELECT between the d-pad and A and B. It is scaled to the largest size that fits
with its screen at whole device pixels per cell, so it steps in size rather than growing smoothly. The frame heights at which it
steps, in a frame wide enough for it (at a pixel ratio of 1; the screen is 160 by 144 CSS pixels per step of one):

| Frame height | Handheld | Screen |
|---|---|---|
| 296 to 563 | 204 by 270 | 160 by 144 (1 pixel per cell) |
| 564 to 832 | 406 by 537 | 320 by 288 (2 pixels per cell) |
| 833 to 1101 | 608 by 804 | 480 by 432 (3 pixels per cell) |
| 1102 to 1369 | 810 by 1071 | 640 by 576 (4 pixels per cell) |

A frame needs 24 pixels of margin around the handheld, which the heights above include. At a pixel ratio of 2 the steps are finer,
because a device pixel is half a CSS pixel: 296 (204 wide, screen 160 by 144), 430 (305, 240 by 216), 564 (406, 320 by 288),
699 (507, 400 by 360), 833 (608, 480 by 432), and so on about every 134 pixels. The code view has the same heights, and the handheld
takes at most half the frame's width beside the editor: the 2x handheld needs a frame 860 wide, the 3x 1264. The portfolio's
frame, 65vh tall with a 420 minimum, is 585 in a 900 pixel tall window and 617 in a 950 pixel one: both hold the 2x handheld,
and any frame under 564 tall gets the 1x one.

The buttons work with mouse and touch. The grille stays; the "?" keys button does not, because its card does not fit a frame.
The under-360-by-240 rule above applies to the bare screen only. With `view=code` the handheld is beside the editor when the
frame is wide, above it when tall, and the Sound button and the link sit in the editor's toolbar and status bar as without the
shell. The smallest frame that holds the handheld is 228 by 296 at a pixel ratio of 1 or 2. At a fractional pixel ratio (Windows
display scaling of 125, 150 or 175 percent, or browser zoom) whole device pixels per cell need more room, up to about 350 by
460, so a 640 by 360 frame shows the bare screen at 125, 150 or 225 percent and a handheld 233 or 244 wide at 175 or 250 percent
(204 wide at 100, 200 and 300); 1280 by 720 keeps a handheld at every ratio. Below the minimum, or in a code view with no room
for the handheld and an editor of about 320 by 120, the page shows the bare screen as without `shell`, so a card thumbnail that
asks for `shell=1` still gets its screen.

Embed mode reads and writes nothing in browser storage, neither localStorage nor IndexedDB (the page keeps its own prefs, drafts and saves apart; a game's big save is answered
NOT KEPT, as in a browser without a store), skips the phone shell, and does not take focus from the page around the frame; click the screen to give it the keys.

A bare game, a project page with the full console and sound, a silent thumbnail for a card, and the code view with the handheld:

```html
<iframe src="https://ember.segfault.site/?embed=1&cart=homefire" width="640" height="360" allow="clipboard-write; fullscreen"></iframe>
<iframe src="https://ember.segfault.site/?embed=1&cart=homefire&shell=1&link=0" width="1280" height="720" sandbox="allow-scripts allow-same-origin" allow="clipboard-write; fullscreen"></iframe>
<iframe src="https://ember.segfault.site/?embed=1&cart=homefire&link=0&muted=1" width="1280" height="720" sandbox="allow-scripts allow-same-origin" tabindex="-1"></iframe>
<iframe src="https://ember.segfault.site/?embed=1&cart=hello&view=code&shell=1" width="1280" height="720"></iframe>
```

In order: a bare game embed with sound; the project page (full console, sound on after a click); the card thumbnail (bare screen,
muted, out of the tab order); the handheld beside the editor.

`console/tests/embed_test.cjs` covers the parsing and layout rules; `tools/page_check/embed_check.mjs` loads the page in
iframes with the portfolio's attributes, at the card's real sizes too.

## Controls

| Console | Keyboard |
|---|---|
| D-pad | arrow keys or W A S D |
| A | Z, J or Space |
| B | X or K |
| X, Y | C or U, V or I |
| L1 R1, L2 R2, L3 R3 | Q E, R F, G H |
| START | Enter |
| SELECT | Shift |

Two whole hands that each lie together: W A S D with J K and U I above them, or the arrows with Z X C V. The card behind the **?** (`keys_card.js`) draws them as little keys: only what the
game in hand reads (`usesOf()` goes through its code), the buttons of a gamepad instead when one is connected, always inside the window and never over the picture (`place()`).
Keys work while the console (or the page body) has focus; Esc in the editor returns focus to the console.
Touch and mouse work on the on-screen buttons, several fingers at once.

Editor: edits recompile 450 ms after you stop typing and hot-swap without a reload. Ctrl/Cmd+Enter compiles
now, Ctrl/Cmd+S too, Ctrl/Cmd+Shift+Enter is Restart, Ctrl/Cmd+/ toggles a `//` comment.

Sprite editor: put the caret in a `sprite(r"""...""", id)` call and press the **Edit pixels** chip or Alt+P, or press its picture in the Sprites tab.
The pixel editor (`ide_sprite.js` is the text engine, `ide_sprite_ui.js` the lazy panel) rewrites only that block's rows, one undo step per
stroke. New adds a whole `sprite(...)` call. Keys are in the Docs panel under Keys, and the guide has a part on it.

## Browser floor

Needs a browser from 2023 on: CSS `color-mix()` (Chrome 111, Safari 16.2, Firefox 113). The wasm module needs
native wasm exceptions (Chrome 95, Firefox 100, Safari 15.2); without them, or when WebAssembly is blocked, the
page loads the pure-JS fallback and says so in the status line. WebGL1 gives the lit display (the screen looks, the backlight and the light plane, and the halos); without it a Canvas2D
renderer reads the same colour table and draws the cell grid and vignette as a CSS overlay (no halos). Sound needs a first tap or key press (browser autoplay rules).

## Compiled carts (WebAssembly)

A cart starts on the interpreter. After it has run 30 ticks the module turns it into a WebAssembly module (`ec_wasm_step`, one slice
a frame, called by `app.js` after the frame is drawn), the browser compiles it in the background, and the page switches to it at
a tick boundary: typically 0.06 to 0.2 ms a tick instead of 2 to 7 ms. The meter beside the status names the back end
(`interpreter`, `interpreter, compiling`, `WebAssembly`) and the log has one `backend:` line, with the reason when a cart stays on the
interpreter. Only code we trust is compiled: the bundled carts, official Market carts, and the visitor's own carts made with New (or with a copy of a cart that is itself compiled; a copy of a shared or community cart, and any cart
replaced by an import, is marked as foreign). A shared link, an imported file, a remix and a community Market cart stay on the interpreter until the differential fuzzer has
run clean. The pure-JS fallback never compiles. To turn it off: **Run on the interpreter** in the menu of the three dots (kept in the browser), or
`?backend=interp` in the address.

Embedding sites that send a Content-Security-Policy need `'wasm-unsafe-eval'` in `script-src` for the console itself to start; with
it, compiled carts need nothing more (tested in Chromium 135 and Firefox 128; Safari is untested, and where the browser refuses the
module the cart simply stays on the interpreter and the log says why). `console/tests/cart_wasm_test.cjs` (every cart against the
interpreter, tick by tick) is part of the gate; `console/tests/cart_wasm_browser.cjs` runs the page in Chromium and Firefox.

## Files

`index.html`, `page_first.js`, `page_sign.js`, `console.css`, `ui_kit.css`, `page_load.js`, `ui_kit.js`, `ui_workspace.js`, `keys_card.js`, `my_published.js`, `ui_open.js`, `ui_sprites.js`, `ui_publish.js`, `game_faces.js`, `display_presets.js`, `display.js`, `render.js`, `audio.js`, `ide_lex.js`, `ide_history.js`, `editor.js`, `ide_sym.js`, `ide_assist.js`, `ide_nav.js`, `ide_find.js`, `ide_sprite.js`, `saves.js`, `cart_bundle.js`, `cart_files.js`, `cart_store.js`, `cart_share.js`, `my_carts.js`, `files_ui.js`, `share_ui.js`, `phone_shell.js`, `plus_shell.js`, `app.js`,
plus the lazy `ide_md.js`, `ide_sprite_ui.js`, `ide_docs_data.js`, `ide_docs_ui.js`, `ide_docs.css`, `music_kit.js`, `music_find.js`, `music_ear.js` and `ide_music.js` (classic scripts, no external code;
no external requests: the fonts are `fonts.css` and `fonts/*.woff2` (Archivo and JetBrains Mono, Latin and Latin Extended, OFL licences alongside), with system font fallbacks).
**Music panel.** The Music tab loads `music_kit.js`, `music_find.js`, `music_ear.js` and then `ide_music.js` the first time it is opened, and not before.
What one hears there is the console itself (`music_ear.js`): a second one, the one that checks the examples of the Docs, runs a small game that plays the tune, and its sounds go through `drainAudio` and `audio.js` like the game's.
It begins with every tune of the game: the blocks it wrote itself (`// @tune`) and every text `r"""tune NAME ..."""` in a function of the author's own, in any file (`EP.MusicFind`). Each can be heard, changed in place and found in the code.
A change is made in the text as it stands (`EP.Music.rewrite`): only the words that changed are written, and what the tool has no knob for (`pad`, `reverb`, `send`, `glue`, `duck`) is read, named and kept. `console/tests/music_rewrite_test.cjs` does it with every tune of every shipped game, and takes the list of words out of the engine's own reader.
It generates a tune, shows it as a piano roll and as text, auditions it through the page's own synth (the console is paused while it plays), and
inserts it into the cart as a `// @tune` block and, when "Start it when the game starts" is ticked and the cart has no music of its own, the calls that start it. Nothing in it writes a cart's frames.
**Docs panel guide.** `ide_docs_data.js` is generated from every page under `docs/guide/` by
`node tools/embed_console_docs.cjs` (run it from the repo root). Run it again after editing any guide page and
include the regenerated file in the same change: `tools/check_console_web.sh` runs
`node tools/embed_console_docs.cjs --check`, which fails with
`ide_docs_data.js is stale: run node tools/embed_console_docs.cjs` until you do. If the tool stops with exit code
2, it names the page or the limit. Either a page or heading that one of its tables names has changed or gone
(re-read that page and update the table at the top of `tools/embed_console_docs.cjs`), or a guide line would fail
a static gate of `tools/check_console_web.sh` (reword that line), or the output is over its size budget.

**Docs panel interface.** The panel is built by the lazy `ide_docs_ui.js` from `ide_docs_data.js` (and `ide_md.js`) the first
time it opens: Start, Reference, Guide and Keys tabs, search (`/`), coloured code, cards on terms (hover, or tap on touch),
Insert and Copy on examples, and F12 in the editor opens the entry for the word at the caret. Its pure parts are tested by
`console/tests/docs_ui_test.cjs` and the panel itself by `tools/page_check/docs_check.mjs` (see the top of that file for how
to run it). Its styles are the lazy `ide_docs.css` (loaded with it, so the first page load does not carry them); the look is its `.dx[data-look=handbook]` block. Guide pages are listed in sections in the table
at the top of `tools/embed_console_docs.cjs`; a page not named there stops the tool.

`dev/mock_console.js` is for development only; the GitHub Pages workflow does not publish it.
